"""Epic manifest parser (epic_manifest.c) under ASan/UBSan: binary v18/v21/v22/v24 (zlib, AES-256-GCM
encrypted data), legacy JSON (blob numbers), chunk CDN paths, path safety, limits, install/update plan,
truncation and mutation fuzzing, allocation failures.

The generator below is an independent Python writer of the layout described in
docs/research/EPIC_RESEARCH.md §3 (Legendary models/manifest.py, models/json_manifest.py);
only AES-GCM comes from the harness (Mbed TLS), checked against a published GCM vector."""
import base64
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

SOURCES = ['steam_crypto.c', 'steam_inflate.c', 'steam_wire.c', 'storage_targets.c', 'i18n.c', 'i18n_plural.c', 'memory_budget.c', 'contract_json.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:abort_on_error=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
MAGIC = 0x44BEC00C
MIB = 1024 * 1024
E = dict(OK=0, ARGS=-1, MAGIC=-2, HEADER=-3, VERSION=-4, INFLATE=-5, HASH=-6, FORMAT=-7, LIMIT=-8, KEY=-9,
         DECRYPT=-10, PATH=-11, DUPLICATE=-12, CHUNK=-13, JSON=-14, ALLOC=-15)
KEY = bytes(range(32))
SECRET = (0x11111111, 0x22222222, 0x33333333, 0x44444444)


def fs(s):
    if not s: return struct.pack('<i', 0)
    try:
        b = s.encode('ascii'); return struct.pack('<i', len(b) + 1) + b + b'\0'
    except UnicodeEncodeError:
        u = s.encode('utf-16le'); return struct.pack('<i', -(len(u) // 2 + 1)) + u + b'\0\0'


def guid_hex(g): return ''.join('%08X' % x for x in g)
def sized(body): return struct.pack('<I', 4 + len(body)) + body


def chunk_dir(v):
    return 'ChunksV5' if v >= 22 else 'ChunksV4' if v >= 15 else 'ChunksV3' if v >= 6 else 'ChunksV2' if v >= 3 else 'Chunks'


def chunk_path(v, c):
    if v >= 22:
        b = lambda x: base64.urlsafe_b64encode(x).decode().strip('=')
        sec = c.get('secret', (0, 0, 0, 0))
        sp = 'plain' if sec == (0, 0, 0, 0) else b(struct.pack('<IIII', *sec))
        return f'{chunk_dir(v)}/{sp}/{c["group"]:02d}/{b(struct.pack("<Q", c["hash"]))}_{b(struct.pack("<IIII", *c["guid"]))}.chunk'
    return '{}/{:02d}/{:016X}_{}.chunk'.format(chunk_dir(v), c['group'], c['hash'], guid_hex(c['guid']))


def mkchunk(i, window=MIB, size=None, **kw):
    g = (0x1000 + i, 0xABCDEF00 + i, i * 7, 0xFEDC0000 | i)
    c = dict(guid=g, hash=(0x0123456789ABCDEF * (i + 1)) & (2**64 - 1), sha=hashlib.sha1(b'c%d' % i).digest(),
             group=(zlib.crc32(struct.pack('<IIII', *g)) & 0xffffffff) % 100, window=window,
             file_size=size if size is not None else 1000 + i)
    c.update(kw); return c


def mkfile(name, parts, link='', flags=0, tags=(), sha=None):
    return dict(name=name, link=link, flags=flags, tags=list(tags), parts=parts,
                sha=sha if sha is not None else hashlib.sha1(name.encode()).digest())


class Manifest:
    def __init__(self, **kw):
        self.version = 18; self.feature_level = None; self.data_version = 0; self.app_id = 0
        self.app_name = 'TestApp'; self.build_version = '1.0.0-CL-1'; self.launch_exe = 'Bin/Game.exe'
        self.launch_command = '-nosplash'; self.prereq_ids = []; self.prereq_name = ''; self.prereq_path = ''
        self.prereq_args = ''; self.build_id = ''; self.uninstall_path = ''; self.uninstall_args = ''
        self.chunks = []; self.files = []; self.fml_version = 0; self.fields = []
        self.compress = True; self.encrypt = False; self.secret = SECRET; self.key = KEY; self.iv = bytes(12)
        self.inner_compress = False; self.part_extra = 0; self.harness = None; self.cdl_version = 0
        self.header_size = None; self.stored_extra = 0
        for k, v in kw.items(): setattr(self, k, v)

    @property
    def fl(self): return self.feature_level if self.feature_level is not None else self.version

    def meta(self):
        clear = not self.encrypt
        b = struct.pack('<BIBI', self.data_version, self.fl, 0, self.app_id) + fs(self.app_name) + fs(self.build_version)
        b += fs(self.launch_exe if clear else '') + fs(self.launch_command if clear else '')
        ids = self.prereq_ids if clear else []
        b += struct.pack('<I', len(ids)) + b''.join(fs(x) for x in ids)
        b += b''.join(fs(x if clear else '') for x in (self.prereq_name, self.prereq_path, self.prereq_args))
        if self.data_version >= 1: b += fs(self.build_id)
        if self.data_version >= 2: b += fs(self.uninstall_path if clear else '') + fs(self.uninstall_args if clear else '')
        return sized(b)

    def cdl(self):
        cs = self.chunks; b = struct.pack('<BI', self.cdl_version, len(cs))
        b += b''.join(struct.pack('<IIII', *c['guid']) for c in cs)
        b += b''.join(struct.pack('<Q', c['hash']) for c in cs)
        b += b''.join(c['sha'] for c in cs)
        b += b''.join(struct.pack('B', c['group']) for c in cs)
        b += b''.join(struct.pack('<I', c['window']) for c in cs)
        b += b''.join(struct.pack('<q', c['file_size']) for c in cs)
        if self.fl >= 22:
            b += b''.join(struct.pack('<IIII', *c.get('secret', (0, 0, 0, 0))) for c in cs)
            b += b''.join(struct.pack('<I', c.get('wsc', 0)) for c in cs)
            b += b''.join(c.get('tag', bytes(16)) for c in cs)
        return sized(b)

    def fml(self):
        fl = self.files; clear = not self.encrypt; b = bytearray(struct.pack('<BI', self.fml_version, len(fl)))
        b += b''.join(fs(f['name'] if clear else '') for f in fl)
        b += b''.join(fs(f['link'] if clear else '') for f in fl)
        b += b''.join(f['sha'] for f in fl)
        b += b''.join(struct.pack('B', f['flags']) for f in fl)
        b += b''.join(struct.pack('<I', len(f['tags'])) + b''.join(fs(t) for t in f['tags']) for f in fl)
        for f in fl:
            b += struct.pack('<I', len(f['parts']))
            for g, off, size in f['parts']:
                b += struct.pack('<I', 28 + self.part_extra) + struct.pack('<IIII', *g) + struct.pack('<II', off, size) + b'\xEE' * self.part_extra
        if self.fml_version >= 1:
            for i, f in enumerate(fl): b += struct.pack('<I', i & 1) + (hashlib.md5(f['sha']).digest() if i & 1 else b'')
            b += b''.join(fs('application/octet-stream') for f in fl)
        if self.fml_version >= 2: b += b''.join(hashlib.sha256(f['sha']).digest() for f in fl)
        return sized(bytes(b))

    def cf(self):
        b = struct.pack('<BI', 0, len(self.fields)) + b''.join(fs(k) for k, _ in self.fields) + b''.join(fs(v) for _, v in self.fields)
        return sized(b)

    def plaintext(self):
        b = fs(self.launch_exe) + fs(self.launch_command) + struct.pack('<I', len(self.prereq_ids)) + b''.join(fs(x) for x in self.prereq_ids)
        b += fs(self.prereq_name) + fs(self.prereq_path) + fs(self.prereq_args) + fs(self.uninstall_path) + fs(self.uninstall_args)
        b += b''.join(fs(f['name']) + fs(f['link']) for f in self.files)
        return b

    def encrypted(self):
        plain = self.plaintext(); unc = len(plain)
        if self.inner_compress: plain = zlib.compress(plain)
        ct, tag = self.harness.gcm(self.key, self.iv, plain)
        self.tag = tag
        edh = struct.pack('<IBII', 1, int(self.inner_compress), unc, len(plain)) + struct.pack('<I', len(self.iv)) + self.iv
        edh = struct.pack('<I', 4 + len(edh)) + edh
        block = edh + struct.pack('<I', len(ct)) + ct
        return sized(struct.pack('<BI', 0, len(block)) + block)

    def data(self):
        d = self.meta() + self.cdl() + self.fml() + self.cf()
        if self.encrypt: d += self.encrypted()
        return d

    def build(self, data=None, sha=None):
        self.tag = bytes(16)
        data = self.data() if data is None else data
        stored = (1 if self.compress else 0) | (2 if self.encrypt else 0) | self.stored_extra
        payload = zlib.compress(data) if self.compress else data
        hs = self.header_size or (73 if self.version >= 22 else 41)
        h = struct.pack('<IIII', MAGIC, hs, len(data), len(payload)) + (sha or hashlib.sha1(data).digest()) + struct.pack('<BI', stored, self.version)
        if self.version >= 22: h += struct.pack('<IIII', *(self.secret if self.encrypt else (0, 0, 0, 0))) + self.tag
        h = h.ljust(hs, b'\0')
        return h + payload

    # what the C model should report
    def expect(self):
        chunks = sorted(self.chunks, key=lambda c: c['guid'])
        files = sorted(self.files, key=lambda f: f['name'].replace('\\', '/').encode())
        return chunks, files


def blob(n, nbytes): return ''.join('%03d' % b for b in n.to_bytes(nbytes, 'little'))
def bblob(data): return ''.join('%03d' % b for b in data)


def json_manifest(m, groups=True, sha=True):
    d = {'ManifestFileVersion': blob(m.version, 4), 'bIsFileData': False, 'AppID': blob(m.app_id, 4),
         'AppNameString': m.app_name, 'BuildVersionString': m.build_version, 'LaunchExeString': m.launch_exe,
         'LaunchCommand': m.launch_command, 'PrereqIds': m.prereq_ids, 'PrereqName': m.prereq_name,
         'PrereqPath': m.prereq_path, 'PrereqArgs': m.prereq_args, 'FileManifestList': [], 'ChunkHashList': {},
         'ChunkFilesizeList': {}, 'CustomFields': dict(m.fields)}
    if sha: d['ChunkShaList'] = {}
    if groups: d['DataGroupList'] = {}
    for c in m.chunks:
        k = guid_hex(c['guid']); d['ChunkHashList'][k] = blob(c['hash'], 8); d['ChunkFilesizeList'][k] = blob(c['file_size'], 8)
        if sha: d['ChunkShaList'][k] = c['sha'].hex()
        if groups: d['DataGroupList'][k] = blob(c['group'], 1)
    for f in m.files:
        e = {'Filename': f['name'], 'FileHash': bblob(f['sha']), 'FileChunkParts': [
            {'Guid': guid_hex(g), 'Offset': blob(off, 4), 'Size': blob(size, 4)} for g, off, size in f['parts']]}
        if f['flags'] & 1: e['bIsReadOnly'] = True
        if f['flags'] & 2: e['bIsCompressed'] = 'true'
        if f['flags'] & 4: e['bIsUnixExecutable'] = True
        if f['tags']: e['InstallTags'] = f['tags']
        d['FileManifestList'].append(e)
    return json.dumps(d).encode()


class Harness:
    def __init__(self, work):
        source, archive = network_deps.build(host=True)
        self.work = Path(work); self.n = 0
        inc = ['-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"']
        flags = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-Wall', '-Wextra', '-Werror', *inc]
        deps = [str(ROOT / 'src' / f) for f in SOURCES]
        self.exe = self.work / 'epic_manifest_asan'
        subprocess.run([*flags, str(ROOT / 'tests/epic_manifest_harness.c'), str(ROOT / 'src/epic_manifest.c'), *deps, str(archive), '-o', str(self.exe)], check=True)
        obj = self.work / 'epic_manifest_fail.o'
        subprocess.run([*flags, '-Dmemory_alloc=harness_alloc', '-Dmemory_calloc=harness_calloc', '-Dmemory_realloc=harness_realloc',
                        '-c', str(ROOT / 'src/epic_manifest.c'), '-o', str(obj)], check=True)
        self.fail_exe = self.work / 'epic_manifest_fail'
        subprocess.run([*flags, str(ROOT / 'tests/epic_manifest_harness.c'), str(obj), *deps, str(archive), '-o', str(self.fail_exe)], check=True)

    def call(self, *args, exe=None):
        r = subprocess.run([str(exe or self.exe), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=900)
        if r.returncode: raise AssertionError('harness failed rc=%d\n%s\n%s' % (r.returncode, r.stdout[-2000:], r.stderr[-6000:]))
        return json.loads(r.stdout.splitlines()[-1])

    def file(self, data, suffix='.bin'):
        self.n += 1; p = self.work / ('m%05d%s' % (self.n, suffix)); p.write_bytes(data); return p

    def gcm(self, key, iv, plain):
        out = self.work / 'gcm.out'; r = self.call('gcm', key.hex(), iv.hex(), self.file(plain), out)
        return out.read_bytes(), bytes.fromhex(r['tag'])

    def parse(self, data, secrets=()):
        args = [x for s in secrets for x in s]
        r = self.call('parse', self.file(data), *args)
        assert r['zeroed'] and r['managed_end'] == 0, r
        return r


def secret_args(secret=SECRET, key=KEY): return (guid_hex(secret), key.hex())


def basic(**kw):
    cs = [mkchunk(i) for i in range(4)]
    g = [c['guid'] for c in cs]
    files = [mkfile('Bin/Game.exe', [(g[2], 0, MIB), (g[0], 100, 5000)], flags=4, tags=['core']),
             mkfile('Content/Paks/a.pak', [(g[1], 0, 300000)], flags=1, tags=['core', 'hd']),
             mkfile('Readme.txt', [(g[1], 300000, 10)]),
             mkfile('empty.ini', [])]
    m = Manifest(chunks=cs, files=files, fields=[('CloudSaveFolder', '{AppData}/Test'), ('BuildLabel', 'Live')], **kw)
    m.unused = mkchunk(9); m.chunks.append(m.unused)
    return m


class EpicManifestTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.h = Harness(cls.tmp.name)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def check_model(self, r, m, fmt=1):
        self.assertEqual(r['rc'], 0, r)
        chunks, files = m.expect()
        self.assertEqual(r['format'], fmt)
        self.assertEqual(r['feature_level'], m.fl)
        for k in ('app_name', 'build_version', 'launch_exe', 'launch_command', 'prereq_name', 'prereq_path', 'prereq_args'):
            self.assertEqual(r[k], getattr(m, k), k)
        self.assertEqual(r['prereq_ids'], ','.join(m.prereq_ids))
        self.assertEqual(len(r['chunks']), len(chunks))
        for got, c in zip(r['chunks'], chunks):
            self.assertEqual(got['guid'], guid_hex(c['guid'])); self.assertEqual(int(got['hash'], 16), c['hash'])
            self.assertEqual(got['window'], c['window'] if fmt == 1 else MIB); self.assertEqual(got['file_size'], c['file_size'])
            self.assertEqual(got['group'], c['group']); self.assertTrue(got['found'])
            self.assertEqual(got['path'], chunk_path(m.fl, c))
            if fmt == 1 or got['has_sha']: self.assertEqual(got['sha'], c['sha'].hex())
            self.assertEqual(got['source'], m.chunks.index(c))
        self.assertEqual([f['name'] for f in r['files']], [f['name'].replace('\\', '/') for f in files])
        used = set(); total = 0
        for got, f in zip(r['files'], files):
            self.assertEqual(got['sha'], f['sha'].hex()); self.assertEqual(got['flags'], f['flags']); self.assertTrue(got['found'])
            self.assertEqual(got['link'], f['link'] or None); self.assertEqual(got['tags'], ','.join(f['tags']))
            at = 0; exp = []
            for g, off, size in f['parts']: exp.append([guid_hex(g), off, size, at]); at += size; used.add(g)
            self.assertEqual(got['parts'], exp); self.assertEqual(got['size'], at); total += at
        self.assertEqual(r['install_size'], total)
        self.assertEqual(r['referenced_chunks'], len(used))
        self.assertEqual(r['download_size'], sum(c['file_size'] for c in m.chunks if c['guid'] in used))
        self.assertEqual([tuple(x) for x in r['fields']], list(m.fields))

    # ---------- binary ----------
    def test_binary_v18_compressed_and_plain(self):
        for compress in (True, False):
            m = basic(compress=compress); body = m.build(); r = self.h.parse(body)
            self.check_model(r, m)
            self.assertEqual(r['version'], 18); self.assertEqual(r['stored_as'], int(compress))
            self.assertEqual(r['body_sha'], hashlib.sha1(body).hexdigest())
            self.assertTrue(all(c['path'].startswith('ChunksV4/') for c in r['chunks']))

    def test_chunk_dirs_by_feature_level(self):
        for v in (3, 6, 12, 15, 17, 21):
            m = basic(version=v); r = self.h.parse(m.build()); self.check_model(r, m)
            self.assertTrue(r['chunks'][0]['path'].startswith(chunk_dir(v) + '/'), v)

    def test_v21_data_version2_fml2_utf16_tags(self):
        m = basic(version=21, data_version=2, fml_version=2, build_id='abcBUILD', uninstall_path='u.exe', uninstall_args='/q',
                  prereq_ids=['p1', 'p2'], prereq_name='VC', prereq_path='Redist/vc.exe', prereq_args='/quiet', part_extra=8)
        g = m.chunks[3]['guid']
        m.files.append(mkfile('Zapisy/Żółć gęślą.sav', [(g, 0, 7)]))
        m.files.append(mkfile('Emoji/\U0001F600.txt', [(g, 7, 3)]))
        m.app_name = 'Gra – ąę'
        r = self.h.parse(m.build()); self.check_model(r, m)
        self.assertEqual(r['build_id'], 'abcBUILD'); self.assertEqual(r['uninstall_path'], 'u.exe'); self.assertEqual(r['uninstall_args'], '/q')
        self.assertIn('Zapisy/Żółć gęślą.sav', [f['name'] for f in r['files']])

    def test_v22_chunk_secrets_and_paths(self):
        m = basic(version=22)
        m.chunks[1]['secret'] = (5, 6, 7, 8); m.chunks[1]['wsc'] = 4321; m.chunks[1]['tag'] = b'T' * 16
        r = self.h.parse(m.build()); self.check_model(r, m)
        by = {c['guid']: c for c in r['chunks']}
        got = by[guid_hex(m.chunks[1]['guid'])]
        self.assertEqual(got['secret'], guid_hex((5, 6, 7, 8))); self.assertEqual(got['wsc'], 4321); self.assertEqual(got['tag'], (b'T' * 16).hex())
        self.assertIn('/plain/', by[guid_hex(m.chunks[0]['guid'])]['path'])
        self.assertTrue(got['path'].startswith('ChunksV5/'))

    def test_gcm_vector(self):
        # NIST GCM test case 13 (AES-256, zero key/IV, empty plaintext) and test case 14 (one zero block).
        ct, tag = self.h.gcm(bytes(32), bytes(12), b'')
        self.assertEqual(tag.hex(), '530f8afbc74536b9a963b4f1c4cb738b')
        ct, tag = self.h.gcm(bytes(32), bytes(12), bytes(16))
        self.assertEqual(ct.hex(), 'cea7403d4d606b6e074ec5d3baf39d18'); self.assertEqual(tag.hex(), 'd0d1c8a799996bf0265b98b5d48ab919')

    def test_v24_encrypted(self):
        for inner, compress in ((False, True), (True, False), (True, True)):
            m = basic(version=24, data_version=2, encrypt=True, harness=self.h, inner_compress=inner, compress=compress,
                      prereq_ids=['x'], prereq_name='Pre', uninstall_path='un.exe', iv=b'\x07' * 12)
            m.files[2]['link'] = 'Content/Paks/a.pak'
            body = m.build(); self.assertEqual(m.tag != bytes(16), True)
            r = self.h.parse(body, [secret_args()]); self.check_model(r, m)
            self.assertEqual(r['secret_guid'], guid_hex(SECRET)); self.assertEqual(r['uninstall_path'], 'un.exe')
            self.assertEqual(r['stored_as'] & 2, 2)
            self.assertEqual(self.h.parse(body)['rc'], E['KEY'])
            self.assertEqual(self.h.parse(body, [secret_args(key=bytes(32))])['rc'], E['DECRYPT'])
            self.assertEqual(self.h.parse(body, [secret_args(secret=(1, 2, 3, 4))])['rc'], E['KEY'])
            self.assertEqual(self.h.parse(body, [secret_args(secret=(1, 2, 3, 4)), secret_args()])['rc'], 0)
            p = self.h.call('probe', self.h.file(body))
            self.assertEqual((p['rc'], p['version'], p['stored_as'], p['secret_guid']), (0, 24, 2 | int(compress), guid_hex(SECRET)))

    def test_encrypted_requires_v24_and_v22_header(self):
        m = basic(version=22, encrypt=True, harness=self.h)
        self.assertEqual(self.h.parse(m.build(), [secret_args()])['rc'], E['VERSION'])
        m = basic(version=21, stored_extra=2)
        self.assertEqual(self.h.parse(m.build())['rc'], E['HEADER'])

    def test_header_errors(self):
        m = basic(); body = m.build()
        self.assertEqual(self.h.parse(b'\x00' * 50)['rc'], E['MAGIC'])
        self.assertEqual(self.h.parse(body[:40])['rc'], E['MAGIC'])
        self.assertEqual(self.h.parse(basic(version=25).build())['rc'], E['VERSION'])
        self.assertEqual(self.h.parse(basic(stored_extra=4).build())['rc'], E['HEADER'])
        bad = bytearray(body); bad[4:8] = struct.pack('<I', 30); self.assertEqual(self.h.parse(bytes(bad))['rc'], E['HEADER'])
        bad = bytearray(body); bad[4:8] = struct.pack('<I', len(body) + 1); self.assertEqual(self.h.parse(bytes(bad))['rc'], E['HEADER'])
        self.assertEqual(self.h.parse(body + b'x')['rc'], E['HEADER'])  # compressed size mismatch
        bad = bytearray(body); bad[-1] ^= 1; self.assertEqual(self.h.parse(bytes(bad))['rc'], E['INFLATE'])  # adler32
        bad = bytearray(body); bad[8:12] = struct.pack('<I', struct.unpack('<I', body[8:12])[0] + 1); self.assertEqual(self.h.parse(bytes(bad))['rc'], E['INFLATE'])
        self.assertEqual(self.h.parse(m.build(sha=b'\x01' * 20))['rc'], E['HASH'])
        plain = basic(compress=False)
        self.assertEqual(self.h.parse(plain.build(sha=b'\x01' * 20))['rc'], E['HASH'])
        self.assertEqual(self.h.parse(plain.build(sha=bytes(20)))['rc'], 0)  # uncompressed, hash not set
        r = self.h.parse(basic(header_size=60).build()); self.assertEqual(r['rc'], 0)  # longer header skipped
        self.assertEqual(self.h.parse(b'')['rc'], E['ARGS'])

    def test_paths(self):
        cs = [mkchunk(0)]; g = cs[0]['guid']
        for name in ('../evil', '/abs', 'a//b', 'a/', 'C:/x', 'dir/con.txt', 'a/./b', 'tab\tname', 'trailing.', 'q?x'):
            m = Manifest(chunks=cs, files=[mkfile(name, [(g, 0, 1)])])
            self.assertEqual(self.h.parse(m.build())['rc'], E['PATH'], name)
        m = Manifest(chunks=cs, files=[mkfile('Dir\\Sub\\f.bin', [(g, 0, 1)])]); r = self.h.parse(m.build())
        self.assertEqual(r['rc'], 0); self.assertEqual(r['files'][0]['name'], 'Dir/Sub/f.bin')
        for link, ok in (('../b.bin', True), ('c/../b.bin', False), ('../c/./b.bin', True), ('./../b.bin', True), ('./x', True), ('Sub\\x', True), ('../../b', False),
                         ('/etc/passwd', False), ('a//b', False), ('a/../../../x', False), ('bad|name', False)):
            m = Manifest(chunks=cs, files=[mkfile('d/link', [], link=link), mkfile('b.bin', [(g, 0, 1)])])
            r = self.h.parse(m.build()); self.assertEqual(r['rc'], 0 if ok else E['PATH'], link)
            if ok: self.assertEqual(r['files'][1]['link'], link.replace('\\', '/'))

    def test_file_directory_conflicts(self):
        # regression: "x" and "x/y" (file used as a directory; a symlink "x" would redirect "x/y")
        cs = [mkchunk(0)]; g = cs[0]['guid']
        for names in (('x', 'x/y'), ('a/b', 'a/b/c/d'), ('x', 'x-a', 'x/y')):
            m = Manifest(chunks=cs, files=[mkfile(n, [(g, 0, 1)]) for n in names])
            self.assertEqual(self.h.parse(m.build())['rc'], E['DUPLICATE'], names)
        m = Manifest(chunks=cs, files=[mkfile('x/y', [(g, 0, 1)]), mkfile('xy', []), mkfile('x-a/y', [])])
        self.assertEqual(self.h.parse(m.build())['rc'], 0)
        # symlink "l" -> "." then "l/q" -> ".." would point above the root
        m = Manifest(chunks=cs, files=[mkfile('l', [], link='.'), mkfile('l/q', [], link='..')])
        self.assertEqual(self.h.parse(m.build())['rc'], E['DUPLICATE'])
        # "d/l" -> "..", "d/s" -> "l/../.." resolves to root/.. via the symlink: rejected
        m = Manifest(chunks=cs, files=[mkfile('d/l', [], link='..'), mkfile('d/s', [], link='l/../..')])
        self.assertEqual(self.h.parse(m.build())['rc'], E['PATH'])
        m = Manifest(chunks=cs, files=[mkfile('d/l', [], link='..'), mkfile('d/s', [], link='l/b.bin'), mkfile('b.bin', [(g, 0, 1)])])
        self.assertEqual(self.h.parse(m.build())['rc'], 0)
        # JSON path goes through the same checks
        jm = Manifest(version=13, chunks=[mkchunk(0, window=MIB)], files=[mkfile('x', []), mkfile('x/y', [])])
        self.assertEqual(self.h.parse(json_manifest(jm))['rc'], E['DUPLICATE'])
        # exFAT: "Data" file and "data/x" counted as a fold conflict by the plan
        fold = Manifest(chunks=cs, files=[mkfile('Data', []), mkfile('data/x', []), mkfile('other/y', [])])
        self.assertEqual(self.h.call('plan', self.h.file(fold.build()), '-')['fold_conflicts'], 1)

    def test_encrypted_section_errors(self):
        def body_with(mut):
            m = basic(version=24, data_version=2, encrypt=True, harness=self.h, compress=False)
            enc = m.encrypted(); tag = m.tag; data = bytearray(m.meta() + m.cdl() + m.fml() + m.cf()); at = len(data)
            enc = bytearray(enc); mut(enc); data += enc
            m.data = lambda: bytes(data); m.build_tag = tag
            b = bytearray(m.build()); b[57:73] = tag; return bytes(b)
        ok = body_with(lambda e: None); self.assertEqual(self.h.parse(ok, [secret_args()])['rc'], 0)
        # layout inside the section: size(4) version(1) cipher_size(4) | hsize(4) hver(4) stored(1) unc(4) comp(4) ivlen(4) iv ...
        cases = {
            'cipher_size huge': (lambda e: e.__setitem__(slice(5, 9), struct.pack('<I', 0xFFFFFFF0)), E['FORMAT']),
            'iv_len zero': (lambda e: e.__setitem__(slice(26, 30), struct.pack('<I', 0)), E['FORMAT']),
            'iv_len huge': (lambda e: e.__setitem__(slice(26, 30), struct.pack('<I', 65)), E['FORMAT']),
            'stored bits': (lambda e: e.__setitem__(17, 4), E['FORMAT']),
            'header size short': (lambda e: e.__setitem__(slice(9, 13), struct.pack('<I', 8)), E['FORMAT']),
            'ciphertext flipped': (lambda e: e.__setitem__(-1, e[-1] ^ 1), E['DECRYPT']),
            'ct len zero': (lambda e: e.__setitem__(slice(30 + 12, 34 + 12), struct.pack('<I', 0)), E['FORMAT']),
            'ct len huge': (lambda e: e.__setitem__(slice(30 + 12, 34 + 12), struct.pack('<I', 0x7FFFFFFF)), E['FORMAT']),
            'section size short': (lambda e: e.__setitem__(slice(0, 4), struct.pack('<I', 8)), E['FORMAT']),
        }
        for name, (mut, rc) in cases.items():
            self.assertEqual(self.h.parse(body_with(mut), [secret_args()])['rc'], rc, name)
        # inner compression flag set but plaintext is not zlib
        self.assertEqual(self.h.parse(body_with(lambda e: e.__setitem__(17, 1)), [secret_args()])['rc'], E['INFLATE'])
        # the cipher_size convention that counts its own field is accepted too
        alt = body_with(lambda e: e.__setitem__(slice(5, 9), struct.pack('<I', struct.unpack('<I', bytes(e[5:9]))[0] + 4)))
        self.assertEqual(self.h.parse(alt, [secret_args()])['rc'], 0)

    def test_duplicates_and_chunk_refs(self):
        cs = [mkchunk(0), mkchunk(1)]; g = cs[0]['guid']
        self.assertEqual(self.h.parse(Manifest(chunks=cs + [mkchunk(0)], files=[]).build())['rc'], E['DUPLICATE'])
        self.assertEqual(self.h.parse(Manifest(chunks=cs, files=[mkfile('a', []), mkfile('a', [])]).build())['rc'], E['DUPLICATE'])
        self.assertEqual(self.h.parse(Manifest(chunks=cs, files=[mkfile('a', []), mkfile('a\\', [])]).build())['rc'], E['PATH'])
        self.assertEqual(self.h.parse(Manifest(chunks=cs, files=[mkfile('a', [((9, 9, 9, 9), 0, 1)])]).build())['rc'], E['CHUNK'])
        self.assertEqual(self.h.parse(Manifest(chunks=cs, files=[mkfile('a', [(g, MIB - 10, 11)])]).build())['rc'], E['CHUNK'])
        self.assertEqual(self.h.parse(Manifest(chunks=cs, files=[mkfile('a', [(g, MIB - 10, 10)])]).build())['rc'], 0)
        r = self.h.parse(Manifest(chunks=cs, files=[mkfile('a', [(g, 0, 5), (g, 0, 5)])]).build())
        self.assertEqual((r['rc'], r['referenced_chunks'], r['download_size']), (0, 1, cs[0]['file_size']))

    def test_limits(self):
        cs = [mkchunk(0)]
        self.assertEqual(self.h.parse(Manifest(chunks=[mkchunk(0, window=16 * MIB + 1)]).build())['rc'], E['LIMIT'])
        self.assertEqual(self.h.parse(Manifest(chunks=[mkchunk(0, size=-1)]).build())['rc'], E['LIMIT'])
        self.assertEqual(self.h.parse(Manifest(chunks=cs, app_name='x' * 4095).build())['rc'], 0)
        self.assertEqual(self.h.parse(Manifest(chunks=cs, app_name='x' * 4096).build())['rc'], E['LIMIT'])
        self.assertEqual(self.h.parse(Manifest(chunks=cs, files=[mkfile('t', [], tags=['t%d' % i for i in range(65)])]).build())['rc'], E['LIMIT'])
        self.assertEqual(self.h.parse(Manifest(chunks=cs, fields=[('k%d' % i, 'v') for i in range(1025)]).build())['rc'], E['LIMIT'])
        # count fields above the limits (data region patched, uncompressed, re-hashed)
        m = Manifest(chunks=cs, compress=False); meta = m.meta(); cdl = m.cdl(); data = bytearray(m.data())
        at = len(meta) + 5; data[at:at + 4] = struct.pack('<I', 1000001)
        self.assertEqual(self.h.parse(m.build(data=bytes(data)))['rc'], E['LIMIT'])
        data[at:at + 4] = struct.pack('<I', 1000000)
        self.assertEqual(self.h.parse(m.build(data=bytes(data)))['rc'], E['FORMAT'])
        data = bytearray(m.data()); at = len(meta) + len(cdl) + 5; data[at:at + 4] = struct.pack('<I', 200001)
        self.assertEqual(self.h.parse(m.build(data=bytes(data)))['rc'], E['LIMIT'])
        # file whose parts sum above 1 TiB
        big = [(cs[0]['guid'], 0, MIB)] * (1024 * 1024 + 1)
        self.assertEqual(self.h.parse(Manifest(chunks=cs, files=[mkfile('big', big)]).build())['rc'], E['LIMIT'])

    def test_200k_files_accepted(self):
        cs = [mkchunk(0)]; g = cs[0]['guid']
        files = [mkfile('d%03d/f%06d.bin' % (i % 500, i), [(g, i % 1000, 1)] if i % 2 else [], sha=bytes(20)) for i in range(200000)]
        m = Manifest(chunks=cs, files=files)
        body = m.build(); r = self.h.parse(body)
        self.assertEqual(r['rc'], 0); self.assertEqual(len(r['files']), 200000); self.assertEqual(r['install_size'], 100000)
        names = [f['name'] for f in r['files']]; self.assertEqual(names, sorted(names))

    def test_section_bounds(self):
        m = basic(compress=False); meta = m.meta(); data = bytearray(m.data())
        data[0:4] = struct.pack('<I', 9)  # meta shorter than its fields
        self.assertEqual(self.h.parse(m.build(data=bytes(data)))['rc'], E['FORMAT'])
        data = bytearray(m.data()); data[0:4] = struct.pack('<I', len(data) + 1)
        self.assertEqual(self.h.parse(m.build(data=bytes(data)))['rc'], E['FORMAT'])
        # longer meta (future fields) is skipped
        extra = sized(meta[4:] + b'FUTURE'); r = self.h.parse(m.build(data=extra + bytes(m.data()[len(meta):])))
        self.assertEqual(r['rc'], 0); self.check_model(r, m)
        # trailing bytes after the last section are tolerated
        self.assertEqual(self.h.parse(m.build(data=m.data() + b'\0' * 7))['rc'], 0)
        # embedded NUL / bad UTF-16
        for bad in (struct.pack('<i', 3) + b'a\0\0', struct.pack('<i', 2) + b'ab', struct.pack('<i', -2) + b'\x00\xD8\0\0',
                    struct.pack('<i', -2) + b'\x00\xDC\0\0', struct.pack('<i', -2147483648)):
            d = meta[:14] + bad + meta[14 + len(fs(m.app_name)):]
            d = struct.pack('<I', len(d)) + d[4:]
            self.assertIn(self.h.parse(m.build(data=d + m.data()[len(meta):]))['rc'], (E['FORMAT'], E['LIMIT']), bad)

    # ---------- JSON ----------
    def test_json_manifest(self):
        m = basic(version=13, prereq_ids=['a', 'b'], prereq_path='p.exe')
        for c in m.chunks: c['window'] = MIB
        body = json_manifest(m); r = self.h.parse(body); self.check_model(r, m, fmt=2)
        self.assertEqual(r['version'], 13); self.assertTrue(r['chunks'][0]['path'].startswith('ChunksV3/'))
        self.assertTrue(all(c['has_sha'] for c in r['chunks']))
        self.assertEqual(self.h.call('probe', self.h.file(body))['format'], 2)
        # no DataGroupList (CRC32 % 100), no ChunkShaList, BOM + whitespace
        r = self.h.parse(b'\xef\xbb\xbf \n' + json_manifest(m, groups=False, sha=False)); self.check_model(r, m, fmt=2)
        self.assertFalse(any(c['has_sha'] for c in r['chunks']))
        self.assertEqual(self.h.parse(json_manifest(basic(version=17)))['chunks'][0]['path'][:9], 'ChunksV4/')

    def test_json_errors(self):
        m = basic(version=13)
        def mutate(fn):
            d = json.loads(json_manifest(m)); fn(d); return self.h.parse(json.dumps(d).encode())['rc']
        self.assertEqual(self.h.parse(b'{"x":')['rc'], E['JSON'])
        self.assertEqual(self.h.parse(b'[1]')['rc'], E['MAGIC'])
        self.assertEqual(mutate(lambda d: d.pop('ChunkHashList')), E['JSON'])
        self.assertEqual(mutate(lambda d: d.pop('FileManifestList')), E['JSON'])
        self.assertEqual(mutate(lambda d: d['ChunkHashList'].pop(guid_hex(m.chunks[0]['guid']))), E['JSON'])
        self.assertEqual(mutate(lambda d: d.update(ManifestFileVersion='0130000000')), E['FORMAT'])
        self.assertEqual(mutate(lambda d: d.update(ManifestFileVersion='256000000000')), E['FORMAT'])
        self.assertEqual(mutate(lambda d: d.update(ManifestFileVersion=blob(25, 4))), E['VERSION'])
        self.assertEqual(mutate(lambda d: d.update(bIsFileData=True)), E['VERSION'])
        self.assertEqual(mutate(lambda d: d['FileManifestList'][0].update(Filename='../x')), E['PATH'])
        self.assertEqual(mutate(lambda d: d['FileManifestList'][0]['FileChunkParts'][0].update(Guid='00' * 16)), E['CHUNK'])
        self.assertEqual(mutate(lambda d: d['FileManifestList'][0]['FileChunkParts'][0].update(Guid='zz')), E['FORMAT'])
        self.assertEqual(mutate(lambda d: d['FileManifestList'][0].update(bIsReadOnly=3)), E['FORMAT'])
        self.assertEqual(mutate(lambda d: d['ChunkFilesizeList'].update({'00' * 16: '001', guid_hex(m.chunks[0]['guid']).lower(): '001'})), E['DUPLICATE'])
        self.assertEqual(mutate(lambda d: d.update(CustomFields={'a': 1})), E['FORMAT'])
        self.assertEqual(mutate(lambda d: d['DataGroupList'].update({guid_hex(m.chunks[0]['guid']): blob(256, 2)})), E['FORMAT'])

    # ---------- plan ----------
    def test_plan(self):
        old = basic(); new = basic()
        g = [c['guid'] for c in new.chunks]
        new.files[1]['sha'] = b'\x99' * 20; new.files[1]['parts'] = [(g[3], 0, 77)]  # changed
        new.files.pop(2)                                                         # Readme removed
        new.files.append(mkfile('New/added.dat', [(g[0], 0, 9)]))                # added (chunk 0 also used by kept exe)
        a, b = self.h.file(new.build()), self.h.file(old.build())
        r = self.h.call('plan', a, b)
        self.assertEqual(r['rc'], 0)
        self.assertEqual(sorted(r['write']), ['Content/Paks/a.pak', 'New/added.dat'])
        self.assertEqual(r['removed'], ['Readme.txt'])
        self.assertEqual(sorted(r['chunks']), sorted(guid_hex(x) for x in (g[0], g[3])))
        self.assertEqual(r['write_bytes'], 86); self.assertEqual(r['download_bytes'], new.chunks[0]['file_size'] + new.chunks[3]['file_size'])
        self.assertEqual(r['install_bytes'], MIB + 5000 + 86); self.assertEqual(r['fold_conflicts'], 0); self.assertEqual(r['managed_end'], 0)
        fresh = self.h.call('plan', a, '-')
        self.assertEqual(fresh['write_count'], 4); self.assertEqual(fresh['removed'], []); self.assertEqual(fresh['needed_chunks'], 3)
        same = self.h.call('plan', b, b); self.assertEqual((same['write_count'], same['needed_chunks'], same['download_bytes']), (0, 0, 0))
        flagged = basic(); flagged.files[3]['flags'] = 4   # empty.ini became executable: rewritten (attributes)
        r = self.h.call('plan', self.h.file(flagged.build()), b); self.assertEqual(r['write'], ['empty.ini'])
        fold = Manifest(chunks=[mkchunk(0)], files=[mkfile('Data/Ąb.txt', []), mkfile('data/ąB.txt', []), mkfile('x', [])])
        self.assertEqual(self.h.call('plan', self.h.file(fold.build()), '-')['fold_conflicts'], 1)

    # ---------- robustness ----------
    def test_truncation_and_mutation_fuzz(self):
        seeds = [(basic(compress=False, version=18), ()),
                 (basic(compress=False, version=21, data_version=2, fml_version=2, prereq_ids=['p']), ()),
                 (basic(compress=False, version=24, data_version=2, encrypt=True, harness=self.h, inner_compress=True), (secret_args(),)),
                 (basic(compress=True, version=22), ())]
        total = 0
        for m, sec in seeds:
            body = m.build(); args = [x for s in sec for x in s]
            r = self.h.call('fuzz', self.h.file(body), *args)
            self.assertEqual(r['managed_end'], 0); self.assertGreater(r['accepted'], 0); total += r['runs']
        jm = basic(version=13)
        r = self.h.call('fuzz', self.h.file(json_manifest(jm), '.json')); self.assertEqual(r['managed_end'], 0); total += r['runs']
        self.assertGreater(total, 100000)

    def test_allocation_failures(self):
        cases = [(basic(), ()), (basic(version=24, data_version=2, encrypt=True, harness=self.h, inner_compress=True), (secret_args(),))]
        for m, sec in cases:
            r = self.h.call('failalloc', self.h.file(m.build()), *[x for s in sec for x in s], exe=self.h.fail_exe)
            self.assertGreater(r['allocations'], 5); self.assertEqual(r['alloc_errors'], r['allocations']); self.assertEqual(r['managed_end'], 0)
        r = self.h.call('failalloc', self.h.file(json_manifest(basic(version=13)), '.json'), exe=self.h.fail_exe)
        self.assertEqual(r['alloc_errors'], r['allocations'])

    def test_secret_parse(self):
        m = basic(version=24, encrypt=True, harness=self.h); body = m.build()
        self.assertEqual(self.h.parse(body, [(guid_hex(SECRET).lower(), KEY.hex().upper())])['rc'], 0)
        r = subprocess.run([str(self.h.exe), 'parse', str(self.h.file(body)), 'xyz', KEY.hex()], capture_output=True, text=True, env=ENV)
        self.assertEqual(r.returncode, 2)


if __name__ == '__main__':
    unittest.main()
