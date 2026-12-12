"""Epic cloud saves (src/epic_cloud.c): listing, download through signed readLinks, packaging + upload through
signed writeLinks, CloudSaveFolder expansion in a Wine prefix, conflict inputs, limits. The C runs in an
ASan/UBSan harness against a local fake datastorage + signed-URL storage over TLS (throwaway CA + leaf for the
pinned names, injected as test-only trust; connections are redirected to 127.0.0.1 while SNI and hostname
verification keep the names). Save manifests and chunks are produced and checked by an independent Python
implementation of the Legendary formats (manifest v18, chunk header v1-v3, 1 MiB windows, zlib)."""
import hashlib
import hmac
import json
import os
from pathlib import Path
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.parse
import uuid
import zlib

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

SOURCES = ['epic_cloud.c', 'steam_transport.c', 'steam_wire.c', 'steam_inflate.c', 'memory_budget.c', 'net_platform.c',
           'tls_platform.c', 'contract_json.c', 'app_paths.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
HOST = 'datastorage-public-service-liveegs.live.use1a.on.epicgames.com'
LINK_HOST = 'epic-saves.s3.test'
ACCT = '0123456789abcdef0123456789abcdef'
OTHER = 'fedcba9876543210fedcba9876543210'
APP = 'Sugar'
TOKEN = 'eg1~SECRET.token-value'
MiB = 1024 * 1024
(OK, E_ARGUMENT, E_TRANSPORT, E_CERTIFICATE, E_AUTH, E_REFUSED, E_SERVER, E_THROTTLED, E_RESPONSE, E_LINK, E_LINK_REFUSED,
 E_NOT_FOUND, E_DAMAGED, E_INCOMPLETE, E_TOO_LARGE, E_LOCAL_IO, E_LOCAL_CHANGED, E_PATH, E_EMPTY, E_CANCELLED, E_MEMORY,
 E_UNSUPPORTED) = range(22)
SYNC_NONE, SYNC_UP_TO_DATE, SYNC_DOWNLOAD, SYNC_UPLOAD, SYNC_CONFLICT = range(5)
AGE_NONE, AGE_SAME, AGE_LOCAL, AGE_REMOTE = range(4)


# ---------------------------------------------------------------- independent Legendary-format implementation
def _table():
    t = []
    for i in range(256):
        for _ in range(8):
            i = (i >> 1) ^ 0xC96C5795D7870F42 if i & 1 else i >> 1
        t.append(i)
    return t


TABLE = _table()


def rolling(data):
    h = 0
    for b in data:
        h = (((h << 1) | (h >> 63)) & 0xffffffffffffffff) ^ TABLE[b]
    return h


def fstring(s):
    if not s:
        return struct.pack('<i', 0)
    try:
        return struct.pack('<i', len(s) + 1) + s.encode('ascii') + b'\0'
    except UnicodeEncodeError:
        b = s.encode('utf-16le')
        return struct.pack('<i', -(len(b) // 2 + 1)) + b + b'\0\0'


def read_fstring(b, at):
    n = struct.unpack_from('<i', b, at)[0]
    at += 4
    if n == 0:
        return '', at
    if n > 0:
        assert b[at + n - 1] == 0
        return b[at:at + n - 1].decode('ascii'), at + n
    n = -n * 2
    return b[at:at + n - 2].decode('utf-16le'), at + n


def section(body):
    return struct.pack('<I', len(body) + 4) + body


def chunk_file(guid, data, version=3, compress=True, hash_type=3, window=MiB, tamper=None):
    raw = data + b'\0' * (window - len(data))
    sha = hashlib.sha1(raw).digest()
    h = rolling(raw) if hash_type & 1 else 0
    payload = zlib.compress(raw) if compress else raw
    if tamper == 'payload':
        payload = payload[:-8] + bytes([payload[-8] ^ 1]) + payload[-7:]
    head = struct.pack('<IIIIIIIIQB', 0xB1FE3AA2, version, 0, len(payload), *guid, h, 1 if compress else 0)
    if version >= 2:
        head += (bytes(20) if tamper == 'sha' else sha) + bytes([hash_type])
    if version >= 3:
        head += struct.pack('<I', window)
    head = head[:8] + struct.pack('<I', len(head)) + head[12:]
    return head + payload, sha, h


def group(guid):
    return zlib.crc32(struct.pack('<IIII', *guid)) % 100


def chunk_path(guid, h, version=18):
    d = 'ChunksV4' if version >= 15 else 'ChunksV3'
    return '%s/%02d/%016X_%s.chunk' % (d, group(guid), h, ''.join('%08X' % g for g in guid))


def build_save(files, build='2024.01.02-03.04.05', version=18, compress=True, chunk_version=3, chunk_compress=True,
               hash_type=3, app=APP + ACCT, folder='{AppData}/Sugar', unsafe=None, symlink=None, bad_section=0, zero_sha=False):
    """files: list of (name, bytes). Returns (manifest bytes, {rel: chunk bytes}, [(guid,...)])."""
    chunks, cur, parts = [], b'', []
    for name, data in files:
        fparts, pos = [], 0
        while pos < len(data):
            if not chunks or len(cur) == MiB:
                if chunks:
                    chunks[-1]['data'] = cur
                chunks.append({'guid': struct.unpack('>IIII', uuid.uuid4().bytes)})
                cur = b''
            take = min(len(data) - pos, MiB - len(cur))
            fparts.append((chunks[-1]['guid'], len(cur), take))
            cur += data[pos:pos + take]
            pos += take
        parts.append(fparts)
    if chunks:
        chunks[-1]['data'] = cur
    blobs = {}
    for c in chunks:
        c['file'], c['sha'], c['hash'] = chunk_file(c['guid'], c['data'], chunk_version, chunk_compress, hash_type)
        if hash_type == 2:
            c['hash'] = rolling(c['data'] + b'\0' * (MiB - len(c['data'])))  # manifest keeps the rolling hash
        blobs[chunk_path(c['guid'], c['hash'], version)] = c['file']
    meta = bytes([0]) + struct.pack('<I', version) + b'\0' + struct.pack('<I', 0) + fstring(app) + fstring(build) + fstring('') + \
        fstring('') + struct.pack('<I', 0) + fstring('') * 3
    cdl = b'\0' + struct.pack('<I', len(chunks)) + b''.join(struct.pack('<IIII', *c['guid']) for c in chunks) + \
        b''.join(struct.pack('<Q', c['hash']) for c in chunks) + b''.join(bytes(20) if zero_sha else c['sha'] for c in chunks) + \
        bytes(group(c['guid']) for c in chunks) + b''.join(struct.pack('<I', MiB) for c in chunks) + \
        b''.join(struct.pack('<q', len(c['file'])) for c in chunks)
    names = [unsafe if unsafe and i == 0 else n for i, (n, _) in enumerate(files)]
    fml = b'\0' + struct.pack('<I', len(files)) + b''.join(fstring(n) for n in names)
    fml += b''.join(fstring(symlink if symlink and i == 0 else '') for i in range(len(files)))
    fml += b''.join(hashlib.sha1(d).digest() for _, d in files) + bytes(len(files)) + struct.pack('<I', 0) * len(files)
    for fp in parts:
        fml += struct.pack('<I', len(fp)) + b''.join(struct.pack('<IIIIIII', 28, *g, off, size) for g, off, size in fp)
    cf = b'\0' + struct.pack('<I', 1) + fstring('CloudSaveFolder') + fstring(folder)
    cdl_section = section(cdl)
    if bad_section:
        cdl_section = struct.pack('<I', len(cdl) + 4 + bad_section) + cdl
    body = section(meta) + cdl_section + section(fml) + section(cf)
    data = zlib.compress(body) if compress else body
    head = struct.pack('<IIII', 0x44BEC00C, 41, len(body), len(data)) + hashlib.sha1(body).digest() + \
        bytes([1 if compress else 0]) + struct.pack('<I', version)
    return head + data, blobs


def parse_manifest(blob):
    magic, hs, usz, csz = struct.unpack_from('<IIII', blob)
    sha, stored, version = blob[16:36], blob[36], struct.unpack_from('<I', blob, 37)[0]
    assert (magic, hs, version) == (0x44BEC00C, 41, 18)
    body = zlib.decompress(blob[hs:]) if stored & 1 else blob[hs:]
    assert len(body) == usz and hashlib.sha1(body).digest() == sha and csz == len(blob) - hs
    at = 0
    size = struct.unpack_from('<I', body, at)[0]
    m = {'data_version': body[at + 4], 'feature': struct.unpack_from('<I', body, at + 5)[0]}
    p = at + 14
    m['app'], p = read_fstring(body, p)
    m['build'], p = read_fstring(body, p)
    m['exe'], p = read_fstring(body, p)
    at += size
    size, n = struct.unpack_from('<I', body, at)[0], struct.unpack_from('<I', body, at + 5)[0]
    p = at + 9
    guids = [struct.unpack_from('<IIII', body, p + 16 * i) for i in range(n)]
    p += 16 * n
    hashes = [struct.unpack_from('<Q', body, p + 8 * i)[0] for i in range(n)]
    p += 8 * n
    shas = [body[p + 20 * i:p + 20 * i + 20] for i in range(n)]
    p += 20 * n
    groups = list(body[p:p + n])
    p += n
    windows = [struct.unpack_from('<I', body, p + 4 * i)[0] for i in range(n)]
    p += 4 * n
    sizes = [struct.unpack_from('<q', body, p + 8 * i)[0] for i in range(n)]
    p += 8 * n
    assert p - at == size
    m['chunks'] = [dict(guid=g, hash=h, sha=s, group=gr, window=w, size=sz) for g, h, s, gr, w, sz in zip(guids, hashes, shas, groups, windows, sizes)]
    at += size
    size, n = struct.unpack_from('<I', body, at)[0], struct.unpack_from('<I', body, at + 5)[0]
    p = at + 9
    files = []
    for _ in range(n):
        name, p = read_fstring(body, p)
        files.append({'name': name})
    for f in files:
        f['link'], p = read_fstring(body, p)
    for f in files:
        f['sha'] = body[p:p + 20]
        p += 20
    p += n
    for f in files:
        assert struct.unpack_from('<I', body, p)[0] == 0
        p += 4
    for f in files:
        k = struct.unpack_from('<I', body, p)[0]
        p += 4
        f['parts'] = []
        for _ in range(k):
            ps, g0, g1, g2, g3, off, sz = struct.unpack_from('<IIIIIII', body, p)
            assert ps == 28
            f['parts'].append(((g0, g1, g2, g3), off, sz))
            p += 28
    assert p - at == size
    at += size
    size, n = struct.unpack_from('<I', body, at)[0], struct.unpack_from('<I', body, at + 5)[0]
    p = at + 9
    keys = []
    for _ in range(n):
        k, p = read_fstring(body, p)
        keys.append(k)
    vals = []
    for _ in range(n):
        v, p = read_fstring(body, p)
        vals.append(v)
    assert p - at == size and at + size == len(body)
    m['custom'] = dict(zip(keys, vals))
    m['files'] = files
    return m


def decode_chunk(blob, expect):
    magic, hv, hs, cs = struct.unpack_from('<IIII', blob)
    guid = struct.unpack_from('<IIII', blob, 16)
    h, stored = struct.unpack_from('<Q', blob, 32)[0], blob[40]
    sha, ht, us = blob[41:61], blob[61], struct.unpack_from('<I', blob, 62)[0]
    assert (magic, hv, hs, ht, us, cs) == (0xB1FE3AA2, 3, 66, 3, MiB, len(blob) - 66)
    data = zlib.decompress(blob[66:]) if stored & 1 else blob[66:]
    assert len(data) == MiB and hashlib.sha1(data).digest() == sha == expect['sha']
    assert rolling(data) == h == expect['hash'] and guid == expect['guid'] and len(blob) == expect['size']
    return data


def digest(files):
    """Set digest: SHA-1 over files sorted by name: name NUL size(u64 LE) sha1."""
    d = hashlib.sha1()
    for name, data in sorted(files, key=lambda x: x[0].encode()):
        d.update(name.encode() + b'\0' + struct.pack('<Q', len(data)) + hashlib.sha1(data).digest())
    return d.hexdigest()


# ---------------------------------------------------------------- fake datastorage + signed storage
KEY = b'test-signing-key'


def sign(kind, rel):
    return hmac.new(KEY, (kind + ':' + rel).encode(), hashlib.sha256).hexdigest()[:32]


def link(kind, rel, bad=False):
    sig = sign(kind, rel)
    if bad:
        sig = sig[:-1] + ('0' if sig[-1] != '0' else '1')
    return 'https://%s/%s/%s/%s/%s?X-Amz-Signature=%s&X-Amz-Expires=3600' % (
        LINK_HOST, kind, ACCT, APP, urllib.parse.quote(rel, safe='/'), sig)


class Cloud:
    def __init__(self):
        self.blobs = {}
        self.modified = {}
        self.faults = []       # (method, path prefix, action)
        self.log = []          # (method, path, headers, body length)
        self.puts = []
        self.lock = threading.Lock()
        self.key_prefix = ''
        self.omit_write = set()
        self.bad_write = set()
        self.bad_read = set()
        self.hide = set()      # names not listed (POST still answers)
        self.post_hide = set()
        self.extra_entries = {}
        self.listing_override = None

    def fault(self, method, path):
        with self.lock:
            for i, (m, prefix, action) in enumerate(self.faults):
                if m == method and path.startswith(prefix):
                    del self.faults[i]
                    return action
        return None

    def files_json(self):
        out = {}
        for rel in sorted(self.blobs):
            if rel in self.hide:
                continue
            out[self.key_prefix + '%s/%s/%s' % (ACCT, APP, rel)] = {
                'readLink': link('r', rel, rel in self.bad_read), 'hash': hashlib.sha1(self.blobs[rel]).hexdigest(),
                'lastModified': self.modified.get(rel, '2024-01-02T03:04:06.123Z'), 'size': len(self.blobs[rel])}
        out.update(self.extra_entries)
        return json.dumps({'files': out}).encode()


def response(status=200, body=b'', headers=(), reason='OK', length=True):
    h = ['HTTP/1.1 %d %s' % (status, reason)] + list(headers)
    if length:
        h.append('Content-Length: %d' % len(body))
    return ('\r\n'.join(h) + '\r\n\r\n').encode() + body


class FakeServer:
    def __init__(self, certs, cloud, leaf='leaf'):
        self.cloud = cloud
        self.sock = socket.socket()
        self.sock.bind(('127.0.0.1', 0))
        self.sock.listen(16)
        self.sock.settimeout(0.1)
        self.port = self.sock.getsockname()[1]
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.ctx.load_cert_chain(certs / (leaf + '.pem'), certs / (leaf + '.key'))
        self.errors, self.threads, self.stop = [], [], False
        self.acceptor = threading.Thread(target=self.accept, daemon=True)
        self.acceptor.start()

    def accept(self):
        while not self.stop:
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            t = threading.Thread(target=self.serve, args=(conn,), daemon=True)
            t.start()
            self.threads.append(t)

    def serve(self, conn):
        try:
            conn.settimeout(10)
            with conn, self.ctx.wrap_socket(conn, server_side=True) as tls:
                data = b''
                while b'\r\n\r\n' not in data:
                    part = tls.recv(4096)
                    if not part:
                        return
                    data += part
                head, body = data.split(b'\r\n\r\n', 1)
                lines = head.decode('latin-1').split('\r\n')
                method, target, _ = lines[0].split(' ')
                headers = {}
                for line in lines[1:]:
                    k, v = line.split(':', 1)
                    headers[k.strip().lower()] = v.strip()
                need = int(headers.get('content-length', '0'))
                while len(body) < need:
                    part = tls.recv(65536)
                    if not part:
                        return
                    body += part
                self.handle(tls, method, target, headers, body)
        except (OSError, ssl.SSLError):
            pass
        except Exception as e:  # noqa: BLE001
            self.errors.append(e)

    def handle(self, tls, method, target, headers, body):
        c = self.cloud
        path, _, query = target.partition('?')
        with c.lock:
            c.log.append((method, path, headers, len(body)))
        action = c.fault(method, path)
        if action == 'close':
            return
        if action in ('500', '503'):
            return tls.sendall(response(int(action), b'busy', reason='Busy'))
        if action and action.startswith('429'):
            return tls.sendall(response(429, b'{}', ['Retry-After: %s' % action[4:]] if len(action) > 3 else [], reason='Slow'))
        if action == 'huge':
            return tls.sendall(response(200, b'', ['Content-Length: %d' % (64 * MiB)], length=False))
        api = '/api/v1/access/egstore/savesync/%s/%s/' % (ACCT, APP)
        if headers.get('host') == HOST:
            if path != api or headers.get('authorization') != 'bearer ' + TOKEN:
                return tls.sendall(response(401 if path == api else 404, b'{"errorCode":"errors.com.epicgames.unauthorized"}'))
            if method == 'GET':
                return tls.sendall(response(200, c.listing_override or c.files_json(), ['Content-Type: application/json']))
            if method == 'POST':
                assert headers.get('content-type') == 'application/json'
                names = json.loads(body)['files']
                out = {}
                for n in names:
                    if n in c.omit_write or n in c.post_hide:
                        continue
                    out[n] = {'writeLink': link('w', n, n in c.bad_write), 'readLink': link('r', n)}
                return tls.sendall(response(200, json.dumps({'files': out}).encode()))
            return tls.sendall(response(405))
        if headers.get('host') != LINK_HOST or 'authorization' in headers:
            return tls.sendall(response(400))
        parts = path.split('/', 4)
        if len(parts) != 5 or parts[2:4] != [ACCT, APP]:
            return tls.sendall(response(404))
        kind, rel = parts[1], urllib.parse.unquote(parts[4])
        sig = urllib.parse.parse_qs(query).get('X-Amz-Signature', [''])[0]
        if not hmac.compare_digest(sig, sign(kind, rel)):
            return tls.sendall(response(403, b'<Error><Code>SignatureDoesNotMatch</Code></Error>', reason='Forbidden'))
        if kind == 'r' and method == 'GET':
            blob = c.blobs.get(rel)
            if blob is None:
                return tls.sendall(response(404, reason='Not Found'))
            if action == 'corrupt':
                blob = blob[:100] + bytes([blob[100] ^ 1]) + blob[101:]
            if action == 'chunk0x':   # size line with a 0x prefix: not HTTP chunk syntax
                return tls.sendall(response(200, b'0x%x\r\n' % len(blob) + blob + b'\r\n0\r\n\r\n', ['Transfer-Encoding: chunked'], length=False))
            if action == 'chunked':
                out = b''.join(b'%x\r\n' % len(blob[i:i + 70000]) + blob[i:i + 70000] + b'\r\n' for i in range(0, len(blob), 70000))
                return tls.sendall(response(200, out + b'0\r\n\r\n', ['Transfer-Encoding: chunked'], length=False))
            return tls.sendall(response(200, blob, ['Content-Type: application/octet-stream']))
        if kind == 'w' and method == 'PUT':
            assert headers.get('content-type') == 'application/octet-stream'
            with c.lock:
                c.blobs[rel] = body
                c.puts.append(rel)
            return tls.sendall(response(200, b''))
        return tls.sendall(response(405))

    def close(self):
        self.stop = True
        self.acceptor.join(3)
        for t in self.threads:
            t.join(10)
        self.sock.close()
        assert not self.errors, self.errors


def make_certs(work):
    openssl = shutil.which('openssl') or '/usr/bin/openssl'

    def run(*a):
        subprocess.run([openssl, *a], check=True, capture_output=True, cwd=work)
    run('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', 'ca.key')
    (work / 'ca.ext').write_text('basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n')
    run('req', '-new', '-key', 'ca.key', '-subj', '/CN=PS5Steam Epic cloud test CA', '-out', 'ca.csr')
    run('x509', '-req', '-in', 'ca.csr', '-signkey', 'ca.key', '-days', '30', '-sha256', '-extfile', 'ca.ext', '-out', 'ca.pem')
    for name, sans in [('leaf', 'DNS:%s,DNS:%s' % (HOST, LINK_HOST)), ('wrong', 'DNS:www.example.org,DNS:epicgames.com')]:
        run('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', name + '.key')
        (work / (name + '.ext')).write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=' + sans + '\n')
        run('req', '-new', '-key', name + '.key', '-subj', '/CN=' + sans.split(',')[0][4:], '-out', name + '.csr')
        run('x509', '-req', '-in', name + '.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key', '-set_serial', str(2000 + len(name)), '-days', '30',
            '-sha256', '-extfile', name + '.ext', '-out', name + '.pem')


class EpicCloudTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        work = cls.work = Path(cls.tmp.name)
        source, archive = network_deps.build(host=True)
        cls.certs = work / 'certs'
        cls.certs.mkdir()
        make_certs(cls.certs)
        trust = work / 'trust.c'  # throwaway test CA only, compiled into this temporary harness
        trust.write_text('#include <stddef.h>\nstatic const unsigned char pem[]=' + json.dumps((cls.certs / 'ca.pem').read_text()) +
                         ';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        cls.exe = work / 'epic_cloud_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-DSTEAM_TRANSPORT_TEST=1', '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"', str(trust), str(ROOT / 'tests/epic_cloud_harness.c'),
                        *[str(ROOT / 'src' / f) for f in SOURCES], str(archive), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(dir=self.work))

    def run_c(self, *ops, server=None, cfg=True):
        pre = []
        if server:
            pre += ['connect', str(server.port)]
        if cfg:
            pre += ['cfg', ACCT, APP, TOKEN, 'retry', '3', '1', '20']
        r = subprocess.run([str(self.exe), *pre, *map(str, ops)], capture_output=True, text=True, env=ENV, timeout=300)
        if server:
            server.close()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-6000:])
        self.assertEqual(r.stderr, '')  # the module never logs
        self.assertNotIn(TOKEN, r.stdout)
        lines = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1], {'memory_current': 0})
        return lines[:-1]

    def server(self, cloud, leaf='leaf'):
        return FakeServer(self.certs, cloud, leaf)

    def write_tree(self, root, files, mtime=None):
        for name, data in files:
            p = root / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
            if mtime is not None:
                os.utime(p, (mtime, mtime))

    def tree(self, root):
        return sorted((str(p.relative_to(root)), p.read_bytes()) for p in root.rglob('*') if p.is_file())

    # ------------------------------------------------------------ CloudSaveFolder
    def test_resolve_folder_variables_in_the_prefix(self):
        prefix = self.dir / 'prefix'
        user = prefix / 'drive_c/users/prospero'
        (user / 'AppData/Local/MyGame/SaveGames').mkdir(parents=True)
        (user / 'Documents/My Games').mkdir(parents=True)
        (user / 'Saved Games').mkdir(parents=True)
        install = self.dir / 'games/Sugar'
        (install / 'Saved').mkdir(parents=True)
        cases = [
            ('{AppData}/MyGame/SaveGames', str(user / 'AppData/Local/MyGame/SaveGames')),
            ('{appdata}\\mygame\\savegames\\', str(user / 'AppData/Local/MyGame/SaveGames')),   # case + backslashes
            ('{APPDATA}/MyGame/New/Deeper', str(user / 'AppData/Local/MyGame/New/Deeper')),    # missing tail kept as is
            ('{UserDir}/my games/Sugar/{EpicId}', str(user / 'Documents/My Games/Sugar' / ACCT)),
            ('{UserProfile}/x_{EpicId}_y', str(user / ('x_%s_y' % ACCT))),
            ('{UserSavedGames}/Studio', str(user / 'Saved Games/Studio')),
            ('{InstallDir}/saved/{epicid}', str(install / 'Saved' / ACCT)),
            ('  {AppData}//MyGame/  ', str(user / 'AppData/Local/MyGame')),
            ('{UserProfile}', str(user)),
            # Unity (art of rally, console 2026-10-26): LocalLow beside Local; "." skipped.
            ('{AppData}/../LocalLow/Funselektor Labs/art of rally', str(user / 'AppData/LocalLow/Funselektor Labs/art of rally')),
            ('{AppData}/./MyGame/../MyGame/SaveGames', str(user / 'AppData/Local/MyGame/SaveGames')),
            ('{InstallDir}/saved/../Saved', str(install / 'Saved')),
        ]
        ops = []
        for value, _ in cases:
            ops += ['resolve', value, str(prefix) + '/', str(install), ACCT, '-']
        out = self.run_c(*ops, cfg=False)
        self.assertEqual([(r['rc'], r['path']) for r in out], [(OK, p) for _, p in cases])
        bad = [('{AppData}/../../../x', E_PATH), ('{UserProfile}/../x', E_PATH), ('{InstallDir}/../x', E_PATH), ('{Unknown}/x', E_PATH), ('C:/Users/x', E_PATH),
               ('Saves/{AppData}', E_PATH), ('{EpicId}/x', E_PATH), ('{AppData}x/y', E_PATH), ('{AppData}/a\tb', E_PATH),
               ('{AppData}/{Other}', E_PATH), ('{AppData}/a{EpicId', E_PATH), ('{AppData}/c:/x', E_PATH), ('', E_PATH),
               ('{AppData}/' + 'a' * 1100, E_PATH)]
        ops = []
        for value, _ in bad:
            ops += ['resolve', value, str(prefix), str(install), ACCT, '-']
        ops += ['resolve', '{InstallDir}/x', str(prefix), '-', ACCT, '-', 'resolve', '{AppData}/{EpicId}', str(prefix), '-', 'NOTHEX', '-',
                'resolve', '{AppData}/x', 'relative/prefix', '-', ACCT, '-', 'resolve', '{AppData}/x', str(prefix), '-', ACCT, '..',
                'resolve', '{UserDir}/G', str(prefix), '-', ACCT, 'steamuser',
                'resolve', '{AppData}/' + 'b/' * 495, str(prefix), '-', ACCT, '-']
        out = self.run_c(*ops, cfg=False)
        self.assertEqual([r['rc'] for r in out], [rc for _, rc in bad] + [E_PATH, E_ARGUMENT, E_ARGUMENT, E_ARGUMENT, OK, E_TOO_LARGE])
        self.assertEqual(out[-2]['path'], str(prefix / 'drive_c/users/steamuser/Documents/G'))
        for r in out[:-2] + out[-1:]:
            self.assertEqual(r['path'], '')

    # ------------------------------------------------------------ pure helpers
    def test_manifest_names_links_and_errors(self):
        out = self.run_c('name', 1704164645, 'name', 0, 'name', -1, 'name', 951782400 + 86400 * 2,
                         'pname', '2024.01.02-03.04.05.manifest', 'pname', '2024.02.30-03.04.05.manifest', 'pname', '2024.01.02-03.04.05',
                         'pname', '2024.1.02-03.04.05.manifest', 'pname', '2024.01.02-24.00.00.manifest', 'pname', '2000.02.29-00.00.00.manifest',
                         'errors', cfg=False)
        self.assertEqual([(r['rc'], r['name']) for r in out[:4]], [(0, '2024.01.02-03.04.05.manifest'), (0, '1970.01.01-00.00.00.manifest'),
                                                                   (-1, ''), (0, '2000.03.02-00.00.00.manifest')])
        self.assertEqual([r['rc'] for r in out[4:10]], [0, -1, -1, -1, -1, 0])
        self.assertEqual((out[4]['utc'], out[9]['utc']), (1704164645, 951782400))
        self.assertEqual(out[10]['names'][0], 'ok')
        self.assertEqual(out[10]['names'][E_LINK_REFUSED], 'link_refused')
        self.assertEqual(out[10]['names'][-1], 'unknown')
        good = [('https://epic-saves.s3.test/r/a?X-Amz-Signature=ab&x=1', 'epic-saves.s3.test', '/r/a?X-Amz-Signature=ab&x=1'),
                ('https://EPIC-Saves.S3.test:443/k', 'epic-saves.s3.test', '/k')]
        bad = ['http://epic-saves.s3.test/x', 'https://epic-saves.s3.test:8443/x', 'https://user@epic-saves.s3.test/x',
               'https://127.0.0.1/x', 'https://epic-saves.s3.test', 'https://epic-saves.s3.test?x=1', 'https://epic-saves.s3.test/a b',
               'https://epic-saves.s3.test/a#frag', 'https://-bad.test/x', 'https://bad..test/x', 'https://localhost/x', 'ftp://x.test/y',
               'https://epic-saves.s3.test/' + 'a' * 5000, 'https://ep_ic.test/x']
        out = self.run_c(*sum([['link', u] for u, _, _ in good] + [['link', u] for u in bad], []), cfg=False)
        self.assertEqual([(r['rc'], r['host'], r['path']) for r in out[:2]], [(0, h, p) for _, h, p in good])
        self.assertEqual([(r['rc'], r['host'], r['path']) for r in out[2:]], [(-1, '', '')] * len(bad))

    def test_zlib_streams_are_valid_and_compact(self):
        rnd = os.urandom(300000)
        samples = {'empty': b'', 'one': b'x', 'zeros': bytes(MiB), 'runs': b'a' * 259 + b'b' * 260 + b'c' * 261 + b'd' * 3 + b'e' * 2 + b'f' * 516,
                   'text': (b'save game slot 1 ' * 5000) + bytes(range(256)) * 40, 'random': rnd, 'pad': rnd[:1000] + bytes(MiB - 1000)}
        ops = []
        for name, data in samples.items():
            (self.dir / name).write_bytes(data)
            ops += ['zlib', self.dir / name, self.dir / (name + '.z')]
        out = self.run_c(*ops, cfg=False)
        for (name, data), r in zip(samples.items(), out):
            z = (self.dir / (name + '.z')).read_bytes()
            self.assertEqual(r['size'], len(z), name)
            self.assertEqual(zlib.decompress(z), data, name)
            if data:
                self.assertEqual(r['short'], 0, name)  # a too small buffer is refused, never truncated
        self.assertLess(out[2]['size'], 8000)   # ~18 bits per 258-byte run
        self.assertLess(out[6]['size'], 10000)
        self.assertLess(out[5]['size'], len(rnd) * 9 // 8 + 64)

    def test_filters_follow_legendary_rules_case_insensitively(self):
        cases = [(None, None, 'a.sav', 1), ('*.sav', None, 'x/a.SAV', 1), ('*.sav', None, 'a.cfg', 0), ('Profiles/', None, 'profiles/p1.dat', 1),
                 ('Profiles/', None, 'other/profiles/p1.dat', 0), ('slot?.dat', None, 'slot1.dat', 1), ('slot?.dat', None, 'slot10.dat', 0),
                 ('.dat', None, 'deep/x.dat', 1), (None, '*.log, cache/', 'run.log', 0), (None, '*.log, cache/', 'cache/a', 0),
                 (None, '*.log, cache/', 'save.bin', 1), ('*.sav', '*backup*', 'backup1.sav', 0), (' , ', None, 'a', 1), ('', '', 'a', 1),
                 ('a*b*c', None, 'aXXbYYc', 1), ('a*b*c', None, 'aXXbYY', 0), ('*', None, 'any/thing', 1)]
        ops = []
        for inc, exc, name, _ in cases:
            ops += ['filter', inc if inc is not None else '-', exc if exc is not None else '-', name]
        out = self.run_c(*ops, cfg=False)
        self.assertEqual([r['match'] for r in out], [m for *_, m in cases])

    def test_listing_parser_keys_links_and_order(self):
        rl = lambda rel: link('r', rel)  # noqa: E731
        files = {
            '%s/%s/manifests/2024.01.02-03.04.05.manifest' % (ACCT, APP): {'readLink': rl('m1'), 'lastModified': '2024-01-02T03:04:06.500Z'},
            'egstore/%s/%s/manifests/2025.06.07-08.09.10.manifest' % (ACCT, APP): {'readLink': rl('m2'), 'lastModified': '2025-06-07T08:09:11Z'},
            '/%s/%s/manifests/2023.01.01-00.00.00.manifest' % (ACCT, APP): {'readLink': rl('m3'), 'lastModified': 'yesterday'},
            '%s/%s/ChunksV4/07/0000000000000001_00000000000000000000000000000001.chunk' % (ACCT, APP): {'readLink': rl('c1')},
            'ChunksV4/08/0000000000000002_00000000000000000000000000000002.chunk': {'readLink': rl('c2')},
            '%s/%s/manifests/2022.01.01-00.00.00.manifest' % (OTHER, APP): {'readLink': rl('other')},
            '%s/Other/manifests/2022.01.01-00.00.00.manifest' % ACCT: {'readLink': rl('other-app')},
            '%s/%s/manifests/bad.manifest' % (ACCT, APP): {'readLink': rl('x')},
            '%s/%s/ChunksV4/../../etc/passwd.chunk' % (ACCT, APP): {'readLink': rl('x')},
            '%s/%s/manifests/2021.01.01-00.00.00.manifest' % (ACCT, APP): {'readLink': 'http://insecure.test/x'},
            '%s/%s/manifests/2020.01.01-00.00.00.manifest' % (ACCT, APP): {'writeLink': rl('w')},
            '%s/%s/manifests/2019.01.01-00.00.00.manifest' % (ACCT, APP): 'string',
            'x/%s/%s/manifests/2024.01.02-03.04.05.manifest' % (ACCT, APP): {'readLink': rl('dup')},
        }
        doc = self.dir / 'listing.json'
        doc.write_text(json.dumps({'files': files, 'other': [1, 2]}))
        out = self.run_c('cfg', ACCT, APP, TOKEN, 'parse', doc, cfg=False)
        r = out[0]
        self.assertEqual(r['rc'], OK)
        self.assertEqual([(m['name'], m['build'], m['modified']) for m in r['manifests']],
                         [('2025.06.07-08.09.10.manifest', 1749283750, 1749283751), ('2024.01.02-03.04.05.manifest', 1704164645, 1704164646),
                          ('2023.01.01-00.00.00.manifest', 1672531200, -1)])
        self.assertEqual(r['chunks'], 2)
        self.assertEqual(r['skipped'], 8)   # every dropped entry: foreign account/app, bad names, insecure link, no readLink, duplicate
        self.assertEqual(r['links'], [rl('m1'), rl('c1')])
        bad_docs = [b'', b'not json', b'[]', b'{"files":[]}', b'{"files":{}} x', b'{"nofiles":{}}', b'{"files":{}}' + b' ' * (4 * MiB)]
        ops = []
        for i, d in enumerate(bad_docs):
            (self.dir / ('b%d' % i)).write_bytes(d)
            ops += ['parse', self.dir / ('b%d' % i)]
        (self.dir / 'empty.json').write_bytes(b' {"files":{}}\n')
        out = self.run_c('cfg', ACCT, APP, TOKEN, *ops, 'parse', self.dir / 'empty.json', 'cfg', 'ABC', APP, TOKEN, 'parse', doc, cfg=False)
        self.assertEqual([x['rc'] for x in out], [E_RESPONSE] * len(bad_docs) + [OK, E_ARGUMENT])

    # ------------------------------------------------------------ list over TLS
    def test_list_retries_auth_and_certificates(self):
        cloud = Cloud()
        manifest, chunks = build_save([('a.sav', b'1' * 10)])
        cloud.blobs['manifests/2024.01.02-03.04.05.manifest'] = manifest
        cloud.blobs.update(chunks)
        cloud.faults = [('GET', '/api/', '500'), ('GET', '/api/', '429:0')]
        srv = self.server(cloud)
        out = self.run_c('list', server=srv)
        self.assertEqual((out[0]['rc'], out[0]['attempts'], out[0]['http'], out[0]['stage']), (OK, 3, 200, 0))
        self.assertEqual([m['name'] for m in out[0]['manifests']], ['2024.01.02-03.04.05.manifest'])
        self.assertEqual(out[0]['chunks'], 1)
        get = [h for m, p, h, _ in cloud.log if m == 'GET']
        self.assertEqual(get[0]['authorization'], 'bearer ' + TOKEN)
        self.assertTrue(get[0]['user-agent'].startswith('UELauncher/'))
        self.assertEqual(get[0]['host'], HOST)

        cloud = Cloud()
        cloud.faults = [('GET', '/api/', '503')] * 3 + [('GET', '/api/', '429:1')] * 3
        out = self.run_c('list', 'list', server=self.server(cloud))
        self.assertEqual([(r['rc'], r['attempts'], r['stage']) for r in out], [(E_SERVER, 3, 1), (E_THROTTLED, 3, 1)])
        self.assertEqual(out[1]['retry_after'], 1)
        out = self.run_c('connect', 1, 'retry', 2, 1, 5, 'list', cfg=True)
        self.assertEqual((out[0]['rc'], out[0]['attempts']), (E_TRANSPORT, 2))
        out = self.run_c('cfg', ACCT, APP, 'wrong-token', 'list', server=self.server(Cloud()))
        self.assertEqual((out[0]['rc'], out[0]['http'], out[0]['attempts']), (E_AUTH, 401, 1))
        out = self.run_c('list', server=self.server(Cloud(), leaf='wrong'))
        self.assertEqual(out[0]['rc'], E_CERTIFICATE)
        cloud = Cloud()
        cloud.listing_override = b'{"files":' + b'[' * 3000 + b']' * 3000 + b'}'
        out = self.run_c('list', server=self.server(cloud))
        self.assertEqual(out[0]['rc'], E_RESPONSE)
        cloud = Cloud()
        cloud.faults = [('GET', '/api/', 'huge')]
        out = self.run_c('list', server=self.server(cloud))
        self.assertEqual(out[0]['rc'], E_TOO_LARGE)
        out = self.run_c('cancel', 'list', 'cfg', 'x', APP, TOKEN, 'reset', 'list', 'cfg', ACCT, 'bad/app', TOKEN, 'list',
                         'cfg', ACCT, APP, 'two words', 'list', cfg=True)
        self.assertEqual([r['rc'] for r in out], [E_CANCELLED, E_ARGUMENT, E_ARGUMENT, E_ARGUMENT])

    # ------------------------------------------------------------ download
    def remote(self, files, build='2024.01.02-03.04.05', **kw):
        cloud = Cloud()
        manifest, chunks = build_save(files, build=build, **kw)
        cloud.blobs['manifests/%s.manifest' % build] = manifest
        cloud.blobs.update(chunks)
        return cloud, chunks

    def test_download_writes_verified_files_with_backup_and_mtime(self):
        big = os.urandom(MiB + 300000)
        files = [('Profile/slot1.sav', os.urandom(5000)), ('Profile/zero.dat', b''), ('big.bin', big),
                 ('Zapis gry/ąę.sav', b'unicode name'), ('tail.cfg', b'k=v\n' * 100)]
        cloud, chunks = self.remote(files)
        cloud.faults = [('GET', '/r/', 'chunked')]
        old = self.dir / 'old'
        self.write_tree(old, [('2023.01.01-00.00.00.manifest', b'x')])
        save = self.dir / 'save'
        self.write_tree(save, [('Profile/slot1.sav', b'old local save'), ('keep.txt', b'untouched')])
        out = self.run_c('list', 'download', 0, save, self.dir / 'work', self.dir / 'backup', 'state', save, '-', 'keep.txt', server=self.server(cloud))
        r = out[1]
        self.assertEqual((r['rc'], r['stage'], r['files'], r['chunks'], r['fetches'], r['backed_up']), (OK, 0, 5, 2, 2, 1))
        self.assertEqual(r['bytes'], sum(len(d) for _, d in files))
        self.assertEqual(r['manifest'], '2024.01.02-03.04.05.manifest')
        self.assertEqual(r['digest'], digest(files))
        self.assertGreaterEqual(r['progress'], 2)
        for name, data in files:
            self.assertEqual((save / name).read_bytes(), data)
            self.assertEqual(int((save / name).stat().st_mtime), 1704164645)
        self.assertEqual((save / 'keep.txt').read_bytes(), b'untouched')
        self.assertEqual((self.dir / 'backup/Profile/slot1.sav').read_bytes(), b'old local save')
        self.assertEqual(list((self.dir / 'work').iterdir()), [])
        self.assertEqual((out[2]['files'], out[2]['digest'], out[2]['latest']), (5, digest(files), 1704164645))
        reads = [p for m, p, h, _ in cloud.log if p.startswith('/r/')]
        self.assertEqual(len(reads), 3)  # manifest + 2 chunks, each chunk once

    def test_download_header_versions_uncompressed_and_sha_only(self):
        for kw in [dict(chunk_version=1, hash_type=1), dict(chunk_version=2, chunk_compress=False, hash_type=2),
                   dict(chunk_version=3, chunk_compress=False, compress=False, hash_type=1)]:
            files = [('a.sav', os.urandom(70000)), ('b.sav', b'B' * 1000)]
            cloud, _ = self.remote(files, **kw)
            save = self.dir / ('save%d' % kw['chunk_version'])
            out = self.run_c('list', 'download', 0, save, self.dir / 'w', '-', server=self.server(cloud))
            self.assertEqual(out[1]['rc'], OK, kw)
            self.assertEqual(self.tree(save), sorted(files))

    def test_download_refuses_bad_signatures_and_damage_without_touching_saves(self):
        files = [('slot.sav', os.urandom(2000)), ('big.bin', os.urandom(MiB + 10))]
        save = self.dir / 'save'
        self.write_tree(save, [('slot.sav', b'local')])
        before = self.tree(save)
        cases = []
        cloud, chunks = self.remote(files)
        cloud.bad_read.add(sorted(chunks)[1])                          # chunk readLink with a forged signature
        cases.append((cloud, E_LINK_REFUSED, 4))
        cloud, _ = self.remote(files)
        cloud.bad_read.add('manifests/2024.01.02-03.04.05.manifest')  # manifest readLink forged
        cases.append((cloud, E_LINK_REFUSED, 3))
        cloud, chunks = self.remote(files)
        cloud.faults = [('GET', '/r/%s/%s/Chunks' % (ACCT, APP), 'corrupt')]
        cases.append((cloud, E_DAMAGED, 4))
        cloud, _ = self.remote(files)
        cloud.faults = [('GET', '/r/%s/%s/manifests' % (ACCT, APP), 'corrupt')]
        cases.append((cloud, E_DAMAGED, 3))
        cloud, chunks = self.remote(files)
        rel = sorted(chunks)[0]
        blob = bytearray(chunks[rel])
        blob[41] ^= 0xff                                               # header SHA-1 differs from the window
        cloud.blobs[rel] = bytes(blob)
        cases.append((cloud, E_DAMAGED, 4))
        cloud, chunks = self.remote(files)
        cloud.hide.add(sorted(chunks)[0])
        cloud.post_hide.add(sorted(chunks)[0])                         # gone from the Cloud entirely
        cases.append((cloud, E_INCOMPLETE, 2))
        cloud, _ = self.remote(files, unsafe='../escape.sav')
        cases.append((cloud, E_PATH, 3))
        cloud, _ = self.remote(files, unsafe='C:/abs.sav')
        cases.append((cloud, E_PATH, 3))
        cloud, _ = self.remote(files, symlink='target')
        cases.append((cloud, E_UNSUPPORTED, 3))
        cloud, _ = self.remote(files, bad_section=1000)                # section size beyond the body
        cases.append((cloud, E_DAMAGED, 3))
        cloud, _ = self.remote([('a', b'a'), ('a', b'a')])               # duplicate names
        cases.append((cloud, E_DAMAGED, 3))
        for cloud, rc, stage in cases:
            out = self.run_c('list', 'download', 0, save, self.dir / 'work', self.dir / 'backup', server=self.server(cloud))
            self.assertEqual((out[1]['rc'], out[1]['stage']), (rc, stage), (rc, stage))
            self.assertEqual(self.tree(save), before)
            self.assertFalse((self.dir / 'backup').exists())
            if (self.dir / 'work').exists():
                self.assertEqual(list((self.dir / 'work').iterdir()), [])

    def test_download_refuses_name_clashes_and_blocked_destinations_before_any_change(self):
        save = self.dir / 'save'
        self.write_tree(save, [('a.sav', b'local a'), ('z.sav/inner', b'dir in the way'), ('Profile', b'file in the way')])
        before = self.tree(save)
        cases = [([('a', b'1'), ('a/b', b'2')], E_DAMAGED, 3),              # a file and a folder of the same name
                 ([('Dir/x', b'1'), ('dir', b'2')], E_DAMAGED, 3),           # ... ignoring case
                 ([('Save.sav', b'1'), ('save.sav', b'2')], E_DAMAGED, 3),   # names equal ignoring case
                 ([('a.sav', b'new a'), ('z.sav', b'z')], E_LOCAL_IO, 9),    # local folder where a file goes
                 ([('a.sav', b'new a'), ('Profile/x.sav', b'x')], E_LOCAL_IO, 9)]  # local file where a folder goes
        for files, rc, stage in cases:
            cloud, _ = self.remote(files)
            out = self.run_c('list', 'download', 0, save, self.dir / 'work', self.dir / 'backup', server=self.server(cloud))
            self.assertEqual((out[1]['rc'], out[1]['stage']), (rc, stage), files)
            self.assertEqual(self.tree(save), before, files)
            self.assertFalse((self.dir / 'backup').exists())
            self.assertEqual(list((self.dir / 'work').iterdir()) if (self.dir / 'work').exists() else [], [])

    def test_download_binds_chunks_to_the_manifest_and_rejects_bad_chunk_syntax(self):
        files = [('a.sav', os.urandom(3000))]
        # manifest without chunk SHA-1 + SHA-only chunk header: the rolling hash binds the window to the manifest
        cloud, chunks = self.remote(files, chunk_version=3, hash_type=2, zero_sha=True)
        out = self.run_c('list', 'download', 0, self.dir / 'ok', self.dir / 'work', '-', server=self.server(cloud))
        self.assertEqual(out[1]['rc'], OK)
        self.assertEqual(self.tree(self.dir / 'ok'), files)
        # same GUID, same bytes for the file, other padding, self-consistent SHA-1: not the chunk the manifest names
        rel = sorted(chunks)[0]
        guid = struct.unpack('>IIII', bytes.fromhex(rel.split('_')[1][:32]))
        forged, _, _ = chunk_file(guid, files[0][1] + b'\x01' * (MiB - len(files[0][1])), 3, True, 2)
        cloud.blobs[rel] = forged
        out = self.run_c('list', 'download', 0, self.dir / 'forged', self.dir / 'work', '-', server=self.server(cloud))
        self.assertEqual((out[1]['rc'], out[1]['stage']), (E_DAMAGED, 4))
        self.assertFalse((self.dir / 'forged').exists())
        cloud, _ = self.remote(files)
        cloud.faults = [('GET', '/r/%s/%s/Chunks' % (ACCT, APP), 'chunk0x')]
        out = self.run_c('list', 'download', 0, self.dir / 'hex', self.dir / 'work', '-', server=self.server(cloud))
        self.assertEqual((out[1]['rc'], out[1]['stage'], out[1]['attempts']), (E_TRANSPORT, 4, 1))

    def test_listing_parser_never_stores_more_than_it_sized(self):
        # the first entry fails the link check; 20004 good entries follow with long links: only 20000 are kept
        files = {'%s/%s/manifests/2024.01.02-03.04.05.manifest' % (ACCT, APP): {'readLink': 'http://insecure.test/x'}}
        for i in range(20004):   # 104+ bytes per entry; the refused first entry accounted for only 63
            rel = 'ChunksV4/%02d/%016X_%032X.chunk' % (i % 100, i, i)
            files[rel] = {'readLink': 'https://%s/r?s=%d' % (LINK_HOST, i)}
        doc = self.dir / 'many.json'
        doc.write_text(json.dumps({'files': files}))
        self.assertLess(doc.stat().st_size, 4 * MiB)
        out = self.run_c('cfg', ACCT, APP, TOKEN, 'parse', doc, cfg=False)
        self.assertEqual((out[0]['rc'], out[0]['chunks'], out[0]['skipped'], out[0]['manifests']), (OK, 20000, 5, []))

    def test_download_requests_links_for_unlisted_chunks(self):
        files = [('a.sav', os.urandom(MiB + 5))]
        cloud, chunks = self.remote(files)
        cloud.hide.update(chunks)
        save = self.dir / 'save'
        out = self.run_c('list', 'download', 0, save, self.dir / 'work', '-', 'download', 5, save, self.dir / 'work', '-', server=self.server(cloud))
        self.assertEqual(out[0]['chunks'], 0)
        self.assertEqual(out[1]['rc'], OK)
        self.assertEqual(out[2]['rc'], E_NOT_FOUND)
        self.assertEqual(self.tree(save), files)
        post = [b for m, p, h, b in cloud.log if m == 'POST']
        self.assertEqual(len(post), 1)

    def test_download_limits(self):
        cloud = Cloud()
        manifest, _ = build_save([('a', b'a')])
        body = bytearray(zlib.decompress(manifest[41:]))
        # FML count field: after meta + CDL sections
        meta = struct.unpack_from('<I', body, 0)[0]
        cdl = struct.unpack_from('<I', body, meta)[0]
        struct.pack_into('<I', body, meta + cdl + 5, 10001)
        data = zlib.compress(bytes(body))
        cloud.blobs['manifests/2024.01.02-03.04.05.manifest'] = struct.pack('<IIII', 0x44BEC00C, 41, len(body), len(data)) + \
            hashlib.sha1(body).digest() + b'\x01' + struct.pack('<I', 18) + data
        cloud.blobs['manifests/2024.01.03-03.04.05.manifest'] = struct.pack('<IIII', 0x44BEC00C, 41, 17 * MiB, 10) + bytes(20) + b'\x01' + \
            struct.pack('<I', 18) + bytes(10)
        cloud.blobs['manifests/2024.01.04-03.04.05.manifest'] = manifest[:36] + b'\x03' + manifest[37:]
        out = self.run_c('list', 'download', 2, self.dir / 's', self.dir / 'w', '-', 'download', 1, self.dir / 's', self.dir / 'w', '-',
                         'download', 0, self.dir / 's', self.dir / 'w', '-', server=self.server(cloud))
        self.assertEqual([r['rc'] for r in out[1:]], [E_TOO_LARGE, E_TOO_LARGE, E_UNSUPPORTED])

    # ------------------------------------------------------------ upload
    def test_upload_packages_legendary_layout_and_round_trips(self):
        big = os.urandom(MiB + 123456)
        files = [('Saves/slot1.sav', os.urandom(3000)), ('Saves/empty.dat', b''), ('big.bin', big), ('Zapis/żółw.sav', b'turtle' * 50),
                 ('config.ini', b'[a]\nb=c\n'), ('cache/skip.tmp', b'temporary')]
        save = self.dir / 'save'
        self.write_tree(save, files, mtime=1700000000)
        os.symlink(save / 'config.ini', save / 'link.ini')
        cloud = Cloud()
        out = self.run_c('upload', save, 1704164645, '{AppData}/Sugar/Saves', '-', 'cache/', 'state', save, '-', 'cache/', server=self.server(cloud))
        r = out[0]
        kept = [f for f in files if not f[0].startswith('cache/')]
        self.assertEqual((r['rc'], r['stage'], r['files'], r['chunks'], r['bytes']), (OK, 0, 5, 2, sum(len(d) for _, d in kept)))
        self.assertEqual((r['manifest'], r['build']), ('2024.01.02-03.04.05.manifest', 1704164645))
        self.assertEqual(r['digest'], digest(kept))
        self.assertEqual(out[1]['digest'], r['digest'])
        self.assertEqual(r['progress'], 2)
        self.assertEqual(r['progress_done'], r['progress_total'])
        # one POST for all names, chunk PUTs, manifest PUT last
        post = [(h, b) for m, p, h, b in cloud.log if m == 'POST']
        self.assertEqual(len(post), 1)
        self.assertEqual(cloud.puts[-1], 'manifests/2024.01.02-03.04.05.manifest')
        self.assertEqual(len(cloud.puts), 3)
        for m, p, h, _ in cloud.log:
            if m == 'PUT':
                self.assertNotIn('authorization', h)
        m = parse_manifest(cloud.blobs['manifests/2024.01.02-03.04.05.manifest'])
        self.assertEqual((m['app'], m['build'], m['exe'], m['data_version'], m['feature']), (APP + ACCT, '2024.01.02-03.04.05', '', 0, 18))
        self.assertEqual(m['custom'], {'CloudSaveFolder': '{AppData}/Sugar/Saves'})
        names = [f['name'] for f in m['files']]
        self.assertEqual(names, sorted(names, key=lambda s: (s.lower(), s)))  # Legendary order (casefold)
        self.assertEqual(set(names), {n for n, _ in kept})
        windows = {}
        for c in m['chunks']:
            rel = chunk_path(c['guid'], c['hash'])
            self.assertEqual(c['group'], group(c['guid']))
            self.assertEqual(c['window'], MiB)
            windows[c['guid']] = decode_chunk(cloud.blobs[rel], c)
        for f in m['files']:
            data = b''.join(windows[g][off:off + size] for g, off, size in f['parts'])
            self.assertEqual(data, dict(kept)[f['name']])
            self.assertEqual(f['sha'], hashlib.sha1(data).digest())
            self.assertEqual(f['link'], '')
        self.assertLess(len(cloud.blobs[chunk_path(m['chunks'][1]['guid'], m['chunks'][1]['hash'])]), 200000)  # zero padding compressed
        # the C download of the uploaded set restores the same files
        back = self.dir / 'back'
        out = self.run_c('list', 'download', 0, back, self.dir / 'work', '-', 'state', back, '-', '-', server=self.server(cloud))
        self.assertEqual(out[1]['rc'], OK)
        self.assertEqual(self.tree(back), sorted(kept))
        self.assertEqual(out[1]['digest'], digest(kept))
        self.assertEqual(out[2]['digest'], digest(kept))

    def test_upload_refusals(self):
        save = self.dir / 'save'
        self.write_tree(save, [('a.sav', b'a' * 100), ('b.log', b'b')])
        cloud = Cloud()
        cloud.bad_write.add('manifests/2024.01.02-03.04.05.manifest')
        out = self.run_c('upload', save, 1704164645, '-', '-', '-', server=self.server(cloud))
        self.assertEqual((out[0]['rc'], out[0]['stage'], out[0]['http']), (E_LINK_REFUSED, 8, 403))
        self.assertNotIn('manifests/2024.01.02-03.04.05.manifest', cloud.blobs)   # chunks only, the set is not visible
        cloud = Cloud()
        cloud.omit_write.add('manifests/2024.01.02-03.04.05.manifest')
        out = self.run_c('upload', save, 1704164645, '-', '-', '-', server=self.server(cloud))
        self.assertEqual((out[0]['rc'], out[0]['stage']), (E_LINK, 2))
        self.assertEqual(cloud.puts, [])
        cloud = Cloud()
        cloud.faults = [('PUT', '/w/', '500')]
        out = self.run_c('upload', save, 1704164645, '-', '-', '-', server=self.server(cloud))
        self.assertEqual((out[0]['rc'], out[0]['attempts']), (OK, 1))  # last request = manifest, after a retried chunk PUT
        self.assertEqual(len(cloud.puts), 2)
        self.assertEqual(parse_manifest(cloud.blobs['manifests/2024.01.02-03.04.05.manifest'])['custom'], {'CloudSaveFolder': ''})  # always written
        out = self.run_c('upload', save, 1704164645, '-', 'none*', '-', 'upload', self.dir / 'missing', 1704164645, '-', '-', '-',
                         'upload', save, -5, '-', '-', '-', 'connect', 1, 'upload', save, 1704164645, '-', '-', '-', cfg=True)
        self.assertEqual([r['rc'] for r in out[:3]], [E_EMPTY, E_EMPTY, E_ARGUMENT])
        self.assertEqual(out[3]['rc'], E_TRANSPORT)   # nothing listens on port 1
        out = self.run_c('cancel', 'upload', save, 1704164645, '-', '-', '-', server=self.server(Cloud()))
        self.assertEqual(out[0]['rc'], E_CANCELLED)
        deep = self.dir / 'deep'
        p = deep
        for i in range(34):
            p = p / 'd'
        p.mkdir(parents=True)
        (p / 'x').write_bytes(b'x')
        out = self.run_c('upload', deep, 1704164645, '-', '-', '-', 'state', deep, '-', '-', cfg=True)
        self.assertEqual([r['rc'] for r in out], [E_TOO_LARGE, E_TOO_LARGE])

    # ------------------------------------------------------------ Windows case rules on a case-sensitive disk
    def case_sensitive_dir(self):
        """A folder on a 'Case-sensitive APFS' image (the Mac disk ignores case, the console's does not)."""
        if not shutil.which('hdiutil'):
            self.skipTest('hdiutil niedostępny')
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        image, mount = Path(scratch.name) / 'cs.dmg', Path(scratch.name) / 'cs'
        try:
            subprocess.run(['hdiutil', 'create', '-size', '16m', '-fs', 'Case-sensitive APFS', '-volname', 'PS5CS', '-o', str(image)],
                           check=True, capture_output=True, timeout=90)
            mount.mkdir()
            subprocess.run(['hdiutil', 'attach', str(image), '-mountpoint', str(mount), '-nobrowse'], check=True, capture_output=True, timeout=90)
        except (subprocess.SubprocessError, OSError) as error:
            self.skipTest(f'hdiutil nie utworzył obrazu: {error}')
        self.addCleanup(subprocess.run, ['hdiutil', 'detach', str(mount), '-force'], capture_output=True, timeout=90)
        (mount / 'probe').write_bytes(b'')
        self.assertFalse((mount / 'PROBE').exists(), 'obraz nie rozróżnia wielkości liter')
        return mount

    def test_download_joins_existing_folders_and_files_spelled_in_another_case(self):
        """Plan 2026-10-27 item 5 (the Steam fold_dirs rule, ETS2 2026-10-26): an older sync left
        profiles/626b72797374656b; the Cloud names the same folder 626B72797374656B. On Windows that is one folder,
        so new files join the folder on disk, a file spelled in another case is replaced in place (with a backup),
        new folders spelled two ways in one manifest become one, and the digest names files as the next scan sees them."""
        root = self.case_sensitive_dir()
        save, backup = root / 'save', root / 'backup'
        self.write_tree(save, [('profiles/626b72797374656b/config.cfg', b'old cfg'), ('Slot.SAV', b'old slot'), ('keep.txt', b'keep')])
        files = [('profiles/626B72797374656B/config.cfg', b'cfg'), ('profiles/626B72797374656B/profile.sii', b'profile'),
                 ('PROFILES/626b72797374656B/save/1/game.sii', b'game'), ('slot.sav', b'new slot'),
                 ('New/a.sav', b'a'), ('NEW/sub/b.sav', b'b'), ('new/sub/c.sav', b'c')]
        on_disk = [('profiles/626b72797374656b/config.cfg', b'cfg'), ('profiles/626b72797374656b/profile.sii', b'profile'),
                   ('profiles/626b72797374656b/save/1/game.sii', b'game'), ('Slot.SAV', b'new slot'),
                   ('New/a.sav', b'a'), ('New/sub/b.sav', b'b'), ('New/sub/c.sav', b'c')]
        cloud, _ = self.remote(files)
        out = self.run_c('list', 'download', 0, save, root / 'work', backup, 'state', save, '-', 'keep.txt', server=self.server(cloud))
        r = out[1]
        self.assertEqual((r['rc'], r['files'], r['backed_up']), (OK, 7, 2))
        self.assertEqual(self.tree(save), sorted(on_disk + [('keep.txt', b'keep')]))
        self.assertEqual(sorted(os.listdir(save)), ['New', 'Slot.SAV', 'keep.txt', 'profiles'])
        self.assertEqual(os.listdir(save / 'profiles'), ['626b72797374656b'])
        self.assertEqual(self.tree(backup), [('Slot.SAV', b'old slot'), ('profiles/626b72797374656b/config.cfg', b'old cfg')])
        self.assertEqual(r['digest'], digest(on_disk))
        self.assertEqual((out[2]['files'], out[2]['digest']), (7, r['digest']))   # next check: nothing changed locally
        # a folder on disk where the Cloud has a file of the same name in another case: refused before any change
        before = self.tree(save)
        cloud, _ = self.remote([('NEW', b'file where a folder is'), ('z.sav', b'z')])
        out = self.run_c('list', 'download', 0, save, root / 'work', root / 'backup2', server=self.server(cloud))
        self.assertEqual((out[1]['rc'], out[1]['stage']), (E_LOCAL_IO, 9))
        self.assertEqual(self.tree(save), before)
        self.assertFalse((root / 'backup2').exists())

    def test_upload_refuses_sets_windows_cannot_hold(self):
        """Names equal ignoring case (or a file named like another file's folder) exist only on a case-sensitive disk;
        such a manifest would be refused by every download (ours included), so it is not sent. Folders spelled two
        ways with different files are one folder on Windows and upload as they are."""
        root = self.case_sensitive_dir()
        for i, files in enumerate([[('Profile/a.sav', b'1'), ('profile/a.sav', b'2')], [('Profile', b'1'), ('profile/x.sav', b'2')]]):
            save = root / ('clash%d' % i)
            self.write_tree(save, files)
            cloud = Cloud()
            out = self.run_c('upload', save, 1704164645, '-', '-', '-', server=self.server(cloud))
            self.assertEqual((out[0]['rc'], out[0]['stage']), (E_PATH, 6), files)
            self.assertEqual((cloud.puts, [m for m, *_ in cloud.log]), ([], []))
        save = root / 'merge'
        files = [('Profile/a.sav', b'1'), ('profile/b.sav', b'2')]
        self.write_tree(save, files)
        cloud = Cloud()
        out = self.run_c('upload', save, 1704164645, '-', '-', '-', server=self.server(cloud))
        self.assertEqual((out[0]['rc'], out[0]['files'], out[0]['digest']), (OK, 2, digest(files)))
        back = root / 'back'
        out = self.run_c('list', 'download', 0, back, root / 'work', '-', server=self.server(cloud))
        self.assertEqual(out[1]['rc'], OK)
        self.assertEqual(self.tree(back), [('Profile/a.sav', b'1'), ('Profile/b.sav', b'2')])

    # ------------------------------------------------------------ conflict inputs
    def test_local_state_and_decisions(self):
        out = self.run_c('state', self.dir / 'none', '-', '-', cfg=False)
        self.assertEqual((out[0]['rc'], out[0]['files'], out[0]['latest'], out[0]['digest']), (OK, 0, 0, hashlib.sha1().hexdigest()))
        save = self.dir / 's'
        self.write_tree(save, [('a', b'1')], mtime=1000)
        self.write_tree(save, [('b/c', b'22')], mtime=2000)
        out = self.run_c('state', save, '-', '-', 'state', save / 'a', '-', '-', cfg=False)
        self.assertEqual((out[0]['files'], out[0]['bytes'], out[0]['latest'], out[0]['digest']), (2, 3, 2000, digest([('a', b'1'), ('b/c', b'22')])))
        self.assertEqual(out[1]['rc'], E_LOCAL_IO)
        D, E = 'aa' * 20, 'bb' * 20
        R, R2 = '2024.01.02-03.04.05.manifest', '2024.01.03-03.04.05.manifest'
        T = 1704164645
        cases = [  # files digest latest remote base_digest base_manifest -> verdict age lc rc
            ((0, '-', 0, '-', '-', '-'), (SYNC_NONE, AGE_NONE, 0, 0)),
            ((2, D, T, '-', '-', '-'), (SYNC_UPLOAD, AGE_LOCAL, 1, 0)),
            ((0, '-', 0, R, '-', '-'), (SYNC_DOWNLOAD, AGE_REMOTE, 0, 1)),
            ((2, D, T + 59, R, '-', '-'), (SYNC_UP_TO_DATE, AGE_SAME, 1, 1)),
            ((2, D, T + 61, R, '-', '-'), (SYNC_UPLOAD, AGE_LOCAL, 1, 1)),
            ((2, D, T - 61, R, '-', '-'), (SYNC_DOWNLOAD, AGE_REMOTE, 1, 1)),
            ((2, D, T + 999, R, D, R), (SYNC_UP_TO_DATE, AGE_LOCAL, 0, 0)),
            ((2, E, T, R, D, R), (SYNC_UPLOAD, AGE_SAME, 1, 0)),
            ((2, D, T + 999, R2, D, R), (SYNC_DOWNLOAD, AGE_REMOTE, 0, 1)),
            ((2, E, T + 999999, R2, D, R), (SYNC_CONFLICT, AGE_LOCAL, 1, 1)),
            ((0, '-', 0, R2, D, R), (SYNC_DOWNLOAD, AGE_REMOTE, 1, 1)),
            ((2, D, T, '-', D, R), (SYNC_UPLOAD, AGE_LOCAL, 0, 1)),
        ]
        ops = []
        for args, _ in cases:
            ops += ['decide', *args]
        out = self.run_c(*ops, cfg=False)
        self.assertEqual([(r['rc'], r['verdict'], r['age'], r['local_changed'], r['remote_changed']) for r in out],
                         [(OK, *exp) for _, exp in cases])


if __name__ == '__main__':
    unittest.main()
