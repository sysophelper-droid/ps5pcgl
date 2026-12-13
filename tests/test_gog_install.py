"""GOG install / update / verify / repair through the download manager (docs/GOG_INSTALL.md, src/gog_install.c +
gog_cdn.c + the shared engine of epic_install.c/epic_store.c + download_manager.c): builds, meta v2 (zlib), owned DLC,
depot selection by the profile language, secure links with two mirrors ({base_url}/token=...{path}), zlib + MD5 chunks
de-duplicated across files, a multi-chunk file without md5 (checked part by part), the dependency store (DOSBox in the game
folder, __redist skipped), goggame-<id>.info -> gog-game.bin, an expired secure link renewed on 403, a refused DLC link
skipped, generation 1 refused, a refused account token waiting for the account, a differential update and the update
check, "Sprawdź pliki" with repair. One threaded TLS fake (throwaway CA + leaf for the real names; every session goes to
127.0.0.1 while SNI and verification keep the names). ASan/UBSan; the managed memory counter returns to 0; no token,
signed link or product id reaches the output."""
import hashlib
import json
import os
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zlib

from tests.test_download_manager import NET, DM, config_text
from tests.gog_fake import make_certs, trust_source

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

CONTENT, CDN_A, CDN_B, OLD_CDN, EMBED = 'content-system.gog.com', 'gog-cdn-fastly.gog.com', 'gog-cdn.gcdn.co', 'cdn.gog.com', 'embed.gog.com'
HOSTS = [CONTENT, CDN_A, CDN_B, OLD_CDN, EMBED]
TOKEN, REFRESH, USER = 'gogAccessTokenXYZ123', 'gogRefreshTokenABC', '48628349957132247'
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1',
       'GOG_TEST_TOKEN': TOKEN, 'GOG_TEST_REFRESH': REFRESH, 'GOG_TEST_USER': USER}
BASE, DLC = 1207658930, 1207658931
GOG = 2 << 28
GAME = GOG + 1
DEPS = 0x2fffffff
QUEUED, RUNNING, PAUSED, WAITING, DONE, FAILED, CANCELLED = range(7)
ERR_OFFLINE, ERR_NO_DEPOTS = 1, 5
INTERNAL = 1
CHUNK = 64 * 1024


def md5(b): return hashlib.md5(b).hexdigest()
def galaxy(h): return '%s/%s/%s' % (h[:2], h[2:4], h)


def payload(n, seed):
    out, x = bytearray(), hashlib.sha256(seed.encode()).digest()
    while len(out) < n:
        x = hashlib.sha256(x).digest(); out += x * 8
    return bytes(out[:n])


class Depot:
    """One depot manifest v2: files cut into CHUNK-sized zlib chunks (keyed by compressedMd5)."""
    def __init__(self, files, md5_multi=True, flags=None, chunk=CHUNK):
        self.files, self.chunks, items = dict(files), {}, []
        for name, data in files:
            chunks = []
            for at in range(0, len(data), chunk):
                raw = data[at:at + chunk]; comp = zlib.compress(raw, 6)
                self.chunks[md5(comp)] = comp
                chunks.append({'md5': md5(raw), 'size': len(raw), 'compressedMd5': md5(comp), 'compressedSize': len(comp)})
            item = {'type': 'DepotFile', 'path': name.replace('/', '\\'), 'chunks': chunks}
            if len(chunks) > 1 and md5_multi: item['md5'] = md5(data)
            if flags and name in flags: item['flags'] = flags[name]
            items.append(item)
        items.append({'type': 'DepotDirectory', 'path': 'saves\\slots'})
        self.body = zlib.compress(json.dumps({'version': 2, 'depot': {'items': items}}).encode())
        self.id = md5(self.body)


def info_file(task_path='bin\\Game.exe', workdir='bin', args='-nolauncher "x y"'):
    return json.dumps({'version': 1, 'gameId': str(BASE), 'rootGameId': str(BASE), 'buildId': '1', 'clientId': '51153410217180642',
                       'playTasks': [{'type': 'URLTask', 'link': 'https://www.gog.com', 'category': 'document'},
                                     {'type': 'FileTask', 'isPrimary': True, 'name': 'Gra', 'path': task_path, 'workingDir': workdir,
                                      'arguments': args, 'category': 'game'}]}).encode()


class Build:
    def __init__(self, build_id, base_files, pl_files, dlc_files, info=None, deps=('DOSBox074', 'MSVC2017'), generation=2, chunk=CHUNK):
        self.build_id, self.generation = build_id, generation
        self.base = Depot(base_files, flags={'bin/Game.exe': ['executable']}, chunk=chunk)
        self.pl = Depot(pl_files)
        self.en = Depot([('lang/en.pak', payload(5000, 'en' + build_id))])
        self.galaxy = Depot([('goggame-%d.info' % BASE, info or info_file())])
        self.dlc = Depot(dlc_files)
        depots = [{'manifest': self.base.id, 'size': 1, 'compressedSize': 1, 'productId': str(BASE), 'languages': ['*']},
                  {'manifest': self.en.id, 'size': 1, 'compressedSize': 1, 'productId': str(BASE), 'languages': ['en-US']},
                  {'manifest': self.pl.id, 'size': 1, 'compressedSize': 1, 'productId': str(BASE), 'languages': ['pl-PL']},
                  {'manifest': self.galaxy.id, 'size': 1, 'compressedSize': 1, 'productId': str(BASE), 'languages': ['*'], 'isGogDepot': True},
                  {'manifest': self.dlc.id, 'size': 1, 'compressedSize': 1, 'productId': str(DLC), 'languages': ['*']}]
        self.meta = zlib.compress(json.dumps({'version': 2, 'baseProductId': str(BASE), 'buildId': build_id, 'platform': 'windows',
                                              'installDirectory': 'Sugar Game', 'clientId': '51153410217180642', 'clientSecret': 'c' * 64,
                                              'scriptInterpreter': True, 'dependencies': list(deps), 'depots': depots}).encode())
        self.meta_id = md5(self.meta)
        self.depots = [self.base, self.en, self.pl, self.galaxy, self.dlc]


class Deps:
    def __init__(self):
        self.dosbox = Depot([('DOSBOX/DOSBox.exe', payload(70000, 'dosbox')), ('DOSBOX/SDL.dll', payload(3000, 'sdl'))])
        self.msvc = Depot([('__redist/MSVC2017/vcredist_x86.exe', payload(4000, 'msvc'))])
        self.repo = zlib.compress(json.dumps({'depots': [
            {'dependencyId': 'DOSBox074', 'executable': {'path': '', 'arguments': ''}, 'manifest': self.dosbox.id, 'readableName': 'DOSBox',
             'size': 73000, 'compressedSize': 73000, 'languages': ['*'], 'internal': False},
            {'dependencyId': 'MSVC2017', 'executable': {'path': '__redist/MSVC2017/vcredist_x86.exe', 'arguments': '/quiet'},
             'manifest': self.msvc.id, 'size': 4000, 'compressedSize': 4000, 'languages': ['*']}]}).encode())
        self.repo_id = md5(self.repo)


class FakeGog:
    def __init__(self, certs, build, deps):
        self.build, self.deps, self.old = build, deps, []
        self.requests, self.probes, self.lock = [], [], threading.Lock()
        self.faults = []            # (host, path prefix, status) consumed once
        self.link_calls, self.stale_links = 0, 0   # the first stale_links secure links hand out an expired signature (sig1)
        self.expire = False                        # chunks accept only sig2 signatures
        self.refuse_link = set()    # products whose secure link answers 403
        self.builds_status = 200
        self.owned = [BASE, DLC]
        self.sock = socket.socket(); self.sock.bind(('127.0.0.1', 0)); self.sock.listen(32); self.sock.settimeout(0.1)
        self.port = self.sock.getsockname()[1]
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); self.ctx.load_cert_chain(certs / 'leaf.pem', certs / 'leaf.key')
        self.stop, self.errors = False, []
        self.thread = threading.Thread(target=self.accept, daemon=True); self.thread.start()

    def close(self):
        self.stop = True; self.thread.join(5); self.sock.close()
        assert not self.errors, self.errors

    def accept(self):
        while not self.stop:
            try: conn, _ = self.sock.accept()
            except socket.timeout: continue
            except OSError: return
            threading.Thread(target=self.serve, args=(conn,), daemon=True).start()

    def serve(self, conn):
        try:
            conn.settimeout(10)
            with conn, self.ctx.wrap_socket(conn, server_side=True) as tls:
                while True:
                    data = b''
                    while b'\r\n\r\n' not in data:
                        part = tls.recv(4096)
                        if not part: return
                        data += part
                    head = data.split(b'\r\n\r\n', 1)[0].decode('latin-1').split('\r\n')
                    method, target, _ = head[0].split(' ')
                    headers = {k.strip().lower(): v.strip() for k, v in (l.split(':', 1) for l in head[1:])}
                    status, body = self.route(method, target, headers)
                    keep = headers.get('connection', '').lower() != 'close'
                    tls.sendall(('HTTP/1.1 %d X\r\nContent-Length: %d\r\n%s\r\n' % (status, len(body), '' if keep else 'Connection: close\r\n')).encode() + body)
                    if not keep: return
        except (OSError, ssl.SSLError):
            pass
        except Exception as e:  # noqa: BLE001
            self.errors.append(e)

    def route(self, method, target, headers):
        host = headers.get('host'); path, _, query = target.partition('?')
        with self.lock:
            probe = 'range' in headers
            records = self.probes if probe else self.requests
            records.append((host, path, query, headers.get('authorization')))
            fault = next((f for f in self.faults if not probe and f[0] == host and path.startswith(f[1])), None)
            if fault: self.faults.remove(fault)
        if fault: return fault[2], b'busy'
        b, d = self.build, self.deps
        bearer = headers.get('authorization') == 'Bearer ' + TOKEN
        if host == CONTENT:
            if path == '/products/%d/os/windows/builds' % BASE:
                if not bearer or self.builds_status != 200: return (self.builds_status if self.builds_status != 200 else 401), b'{}'
                items = [{'build_id': b.build_id, 'product_id': str(BASE), 'os': 'windows', 'branch': None, 'version_name': '1.%s' % b.build_id,
                          'generation': b.generation, 'link': 'https://%s/content-system/v2/meta/%s' % (CDN_A, galaxy(b.meta_id))}]
                if b.generation == 1: items[0]['legacy_build_id'] = 37794096
                return 200, json.dumps({'total_count': 1, 'count': 1, 'items': items}).encode()
            if path.startswith('/products/') and path.endswith('/secure_link'):
                prod = int(path.split('/')[2])
                if not bearer: return 401, b'{}'
                if prod in self.refuse_link: return 403, b'{}'
                with self.lock: self.link_calls += 1; sig = 1 if self.link_calls <= self.stale_links else 2
                mk = lambda base, prio: {'endpoint_name': base, 'url_format': '{base_url}/token=nva=1~token={token}{path}', 'priority': prio,
                                         'parameters': {'base_url': 'https://' + base, 'token': 'sig%d-%d' % (sig, prod), 'path': '/content-system/v2/store/%d' % prod, 'expires_at': 1700000000}}
                return 200, json.dumps({'product_id': prod, 'urls': [mk(CDN_B, 1), mk(CDN_A, 5)]}).encode()
            if path == '/open_link':
                # the shape of the real answer (2026-10-29): url_format = the full base URL, parameters {} (G6: refused before)
                mk = lambda base, prio, fb: {'endpoint_name': base, 'url': 'https://%s/content-system/v2/dependencies/store' % base,
                                             'url_format': 'https://%s/content-system/v2/dependencies/store' % base, 'parameters': {}, 'priority': prio,
                                             'max_fails': 100, 'supports_generation': [1, 2], 'fallback_only': fb}
                return 200, json.dumps({'urls': [mk(CDN_A, 10, False), mk(CDN_B, 1, True)]}).encode()
            if path == '/dependencies/repository':
                return 200, json.dumps({'repository_manifest': 'https://%s/content-system/v2/dependencies/meta/%s' % (CDN_A, galaxy(d.repo_id)), 'build_id': '1', 'generation': 2}).encode()
        if host == EMBED and path == '/user/data/games':
            return (200, json.dumps({'owned': self.owned}).encode()) if bearer else (401, b'{}')
        if host in (CDN_A, CDN_B, OLD_CDN):
            if path == '/content-system/v2/meta/' + galaxy(b.meta_id): return 200, b.meta
            if path == '/content-system/v2/dependencies/meta/' + galaxy(d.repo_id): return 200, d.repo
            for dep in [*b.depots, *[x for o in self.old for x in o.depots]]:
                if path == '/content-system/v2/meta/' + galaxy(dep.id): return 200, dep.body
            for dep in (d.dosbox, d.msvc):
                if path == '/content-system/v2/dependencies/meta/' + galaxy(dep.id): return 200, dep.body
            if path.startswith('/token=nva=1~token=sig'):
                sig, rest = path[len('/token=nva=1~token='):].split('/', 1)
                if self.expire and not sig.startswith('sig2-'): return 403, b''
                cm = rest.rsplit('/', 1)[1]
                for dep in [*b.depots, *[x for o in self.old for x in o.depots]]:
                    if cm in dep.chunks: return 200, dep.chunks[cm]
            if path.startswith('/content-system/v2/dependencies/store/'):
                cm = path.rsplit('/', 1)[1]
                for dep in (d.dosbox, d.msvc):
                    if cm in dep.chunks: return 200, dep.chunks[cm]
        return 404, b''

    def chunk_gets(self):
        return [p for h, p, q, a in self.requests if p.startswith('/token=') or p.startswith('/content-system/v2/dependencies/store/')]


class GogInstallTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = Path(cls.tmp.name)
        source, archive = network_deps.build(host=True)
        build = work / 'build'; build.mkdir(); config_text(build)
        cls.certs = work / 'certs'; cls.certs.mkdir(); make_certs(cls.certs, HOSTS)
        (build / 'trust.c').write_text(trust_source(cls.certs))
        cls.exe = build / 'gog_dm_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-pthread', '-DPS5PCGL_MAPPED_BUFFERS=1', '-I', str(build), '-I', str(ROOT / 'src'),
                        '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-DSTEAM_TRANSPORT_TEST=1', '-DSTEAM_CDN_TEST=1',
                        '-DDOWNLOAD_MANAGER_TEST=1', '-DINSTALL_STORE_TEST=1', '-DEPIC_INSTALL_TEST=1', str(build / 'trust.c'),
                        str(ROOT / 'tests/download_manager_harness.c'), str(ROOT / 'tests/download_manager_fake.c'), str(ROOT / 'tests/native_adapter_fake.c'),
                        str(ROOT / 'tests/sgdb_fake.c'), *[str(ROOT / 'src' / f) for f in NET + DM], str(archive), '-o', str(cls.exe)], check=True)
        exe = payload(200000, 'exe')
        cls.shared = payload(CHUNK, 'shared')   # one chunk used by two files
        cls.v1 = Build('5001', [('bin/Game.exe', exe), ('data/a.dat', cls.shared), ('data/b.dat', cls.shared), ('data/empty.txt', b''),
                                ('data/old.pak', payload(30000, 'old')), ('data/big.pak', payload(3 * CHUNK + 77, 'big'))],
                       [('lang/pl.pak', payload(9000, 'pl'))], [('dlc/extra.pak', payload(20000, 'dlc'))])
        cls.v2 = Build('5002', [('bin/Game.exe', exe[:100000] + payload(5000, 'patch') + exe[105000:]), ('data/a.dat', cls.shared),
                                ('data/b.dat', cls.shared), ('data/empty.txt', b''), ('data/new.pak', payload(12000, 'new')),
                                ('data/big.pak', payload(3 * CHUNK + 77, 'big')), ('bin/galaxy64.DLL', payload(3000, 'galaxy'))],
                       [('lang/pl.pak', payload(9000, 'pl'))], [('dlc/extra.pak', payload(20000, 'dlc'))])
        cls.deps = Deps()

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        for d in ['state', 'net', 'data', 'mnt/usb0', 'prospero', 'homebrew']:
            (self.work / d).mkdir(parents=True, mode=0o700)
        os.chmod(self.work / 'state', 0o700); os.chmod(self.work / 'net', 0o700)
        self.cfg = self.work / 'fake.txt'; self.cfg.write_text('')
        self.srv = None

    def tearDown(self):
        if self.srv: self.srv.close()

    def server(self, build=None):
        self.srv = FakeGog(self.certs, build or self.v1, self.deps); return self.srv

    def run_dm(self, *cmds, check_end=True, env=None, reg=True):
        args = [str(self.exe), str(self.work), 'testcfg:100:3000:0', 'config:%s' % self.cfg, 'connect:%d' % self.srv.port, 'gogon',
                *(['gogreg:%d' % BASE] if reg else []), *cmds]
        r = subprocess.run(args, capture_output=True, text=True, env={**ENV, 'DM_FAKE_CONFIG': str(self.cfg), **(env or {})}, timeout=300)
        self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-8000:])
        self.assertNotIn('runtime error', r.stderr)
        lines = [json.loads(x) for x in r.stdout.splitlines()]
        if check_end:
            self.assertEqual(lines[-1]['cmd'], 'end'); self.assertEqual(lines[-1]['memory_current'], 0); self.assertEqual(lines[-1]['diag_bad'], 0)
        text = ''.join(l + '\n' for l in r.stdout.splitlines() if '"goginfo"' not in l) + r.stderr   # goginfo: the test's own view of the file
        for secret in (TOKEN, REFRESH, USER, 'sig1-', 'sig2-', str(BASE), str(DLC), 'c' * 64):
            self.assertNotIn(secret, text)
        return lines

    def find(self, lines, cmd, n=0): return [x for x in lines if x['cmd'] == cmd][n]
    def game(self): return self.work / 'data/ps5pcgamelauncher/games/gog-1'

    def assert_build(self, b, dlc=True):
        g = self.game()
        files = {**b.base.files, **b.pl.files, **b.galaxy.files, **(b.dlc.files if dlc else {}), **self.deps.dosbox.files}
        for name, data in files.items():
            self.assertEqual((g / name).read_bytes(), data, name)
        self.assertFalse((g / 'lang/en.pak').exists())                # another language
        self.assertFalse((g / '__redist').exists())                   # system installers skipped
        self.assertTrue((g / 'saves/slots').is_dir())                 # DepotDirectory

    def test_install_game_dlc_dependencies_and_launch_facts(self):
        srv = self.server()
        srv.faults = [(CDN_A, '/token=', 503)]   # mirror A (priority 5) fails once: that chunk comes from mirror B
        out = self.run_dm('gogready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'app:%d' % GAME,
                          'goginfo:%d' % GAME, 'end')
        self.assertEqual(self.find(out, 'gogreg')['id'], GAME)
        w = self.find(out, 'wait'); self.assertEqual(w['state'], DONE, w)
        self.assertEqual(w['bytes_done'], w['bytes_total'])
        self.assert_build(self.v1)
        meta = sorted(p.name for p in (self.game() / '.ps5steam').iterdir())
        for name in ['install.rec', 'gog-game.bin', 'gog-manifest-%d.bin' % GAME, 'gog-manifest-%d.bin' % DEPS]: self.assertIn(name, meta)
        self.assertFalse([n for n in meta if n.startswith(('gog-journal', 'gog-stage', 'commit-', 'gog-direct', 'epic-'))], meta)
        info = self.find(out, 'goginfo')
        self.assertEqual((info['rc'], info['exe'], info['workdir'], info['args'], info['language'], info['client'], info['build'], info['dlc']),
                         (0, 'bin/Game.exe', 'bin', '-nolauncher "x y"', 'pl-PL', 1, '5001', [DLC]))
        self.assertEqual(info['flags'] & 3, 3)   # scriptInterpreter + task found
        self.assertEqual(info['flags'] & 16, 0)  # no Galaxy SDK in build 5001 (GOG_INFO_GALAXY)
        self.assertEqual(self.find(out, 'app')['install_state'], 4)
        # The shared chunk once; every chunk once plus the refused try on mirror A.
        gets = srv.chunk_gets(); self.assertIn(len(gets) - len(set(gets)), (0, 1))   # the refused try on mirror A (same path)
        game_chunks = set().union(*(d.chunks for d in (self.v1.base, self.v1.pl, self.v1.galaxy, self.v1.dlc)))
        self.assertEqual(len(set(gets)), len(game_chunks) + len(self.deps.dosbox.chunks))
        self.assertEqual(len([h for h, p, q, a in srv.requests if h == CDN_B and p.startswith('/token=')]) >= 1, True)   # the failed chunk came from mirror B
        # API calls carried the account token; CDN calls never did.
        api = [(h, a) for h, p, q, a in srv.requests if h == CONTENT and ('/builds' in p or 'secure_link' in p)]
        self.assertTrue(api and all(a == 'Bearer ' + TOKEN for h, a in api))
        self.assertTrue(all(a is None for h, p, q, a in srv.requests if h in (CDN_A, CDN_B)))

    def test_expired_secure_link_is_renewed(self):
        srv = self.server(); srv.expire = True; srv.stale_links = 2   # game + DLC links of the start are already expired
        out = self.run_dm('gogready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assert_build(self.v1)
        self.assertGreaterEqual(srv.link_calls, 4)   # game + DLC, then both renewed

    def test_large_chunks_install_at_the_minimum_memory_budget(self):
        # PS5 trial 2026-10-29: real GOG chunks are ~10 MiB; at the 64 MiB budget DOWNLOAD_BUFFER_BUDGET is 16 MiB, less
        # than one worker (compressed + window) - every GOG install failed with "za mało pamięci" (depot.failed 4250/14).
        huge = os.urandom(9_700_000)   # incompressible: compressed size ~ window size
        build = Build('6001', [('bin/Game.exe', payload(200000, 'exe')), ('data/huge.bin', huge)], [('lang/pl.pak', payload(9000, 'pl'))],
                      [('dlc/extra.pak', payload(20000, 'dlc'))], chunk=10 * 1024 * 1024)
        self.server(build)
        out = self.run_dm('memlimit:64', 'gogready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:120000' % (GAME, DONE), 'end')
        w = self.find(out, 'wait'); self.assertEqual((w['state'], w['error']), (DONE, 0), w)
        self.assertEqual((self.game() / 'data/huge.bin').read_bytes(), huge)

    def test_refused_dlc_link_is_skipped(self):
        srv = self.server(); srv.refuse_link = {DLC}
        out = self.run_dm('gogready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'goginfo:%d' % GAME, 'end')
        w = self.find(out, 'wait'); self.assertEqual(w['state'], DONE, w)
        self.assert_build(self.v1, dlc=False)
        self.assertFalse((self.game() / 'dlc/extra.pak').exists())
        self.assertEqual(self.find(out, 'goginfo')['dlc'], [])

    def test_token_refused_waits_and_legacy_build_fails(self):
        srv = self.server(); srv.builds_status = 401
        out = self.run_dm('gogready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:20000' % (GAME, WAITING), 'end')
        w = self.find(out, 'wait'); self.assertEqual((w['state'], w['error']), (WAITING, ERR_OFFLINE), w)
        self.srv.close()
        legacy = Build('4001', [('bin/Game.exe', b'x')], [], [], generation=1)
        self.srv = FakeGog(self.certs, legacy, self.deps)
        out = self.run_dm('gogready:1', 'start', 'resume:%d' % GAME, 'wait:%d:%d:20000' % (GAME, FAILED), 'end', reg=False)
        w = self.find(out, 'wait'); self.assertEqual((w['state'], w['error']), (FAILED, ERR_NO_DEPOTS), w)

    def test_no_account_and_no_registry_entry(self):
        self.server()
        out = self.run_dm('start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:20000' % (GAME, WAITING), 'end')
        self.assertEqual(self.find(out, 'wait')['error'], ERR_OFFLINE)
        out = self.run_dm('gogready:1', 'start', 'install:%d:%d' % (GOG + 9, INTERNAL), 'wait:%d:%d:20000' % (GOG + 9, WAITING), 'end')
        self.assertEqual(self.find(out, 'wait')['error'], ERR_OFFLINE)   # library not synchronized: no product for the id

    def test_update_check_differential_update_and_verify_repair(self):
        srv = self.server()
        self.run_dm('gogready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assert_build(self.v1)
        srv.build = self.v2; srv.old = [self.v1]
        before = len(srv.chunk_gets())
        out = self.run_dm('gogready:1', 'start', 'check:%d' % GAME, 'sleep:1500', 'app:%d' % GAME, 'update:%d' % GAME,
                          'wait:%d:%d:60000' % (GAME, DONE), 'goginfo:%d' % GAME, 'end')
        self.assertEqual(self.find(out, 'app')['update'], 2)
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assert_build(self.v2)
        self.assertFalse((self.game() / 'data/old.pak').exists())
        self.assertEqual(self.find(out, 'goginfo')['build'], '5002')
        self.assertEqual(self.find(out, 'goginfo')['flags'] & 16, 16)   # Galaxy64.dll (any case) in build 5002: GOG_INFO_GALAXY
        new = srv.chunk_gets()[before:]
        changed = {c for c in self.v2.base.chunks if c not in self.v1.base.chunks}
        self.assertTrue(changed and {p.rsplit('/', 1)[1] for p in new} <= changed | set(self.v2.base.chunks))
        self.assertLess(len(new), len(self.v2.base.chunks))   # unchanged files kept
        # "Sprawdź pliki": a damaged multi-part file (no md5: checked part by part), a missing one, a damaged single-chunk file.
        g = self.game()
        big = bytearray((g / 'data/big.pak').read_bytes()); big[CHUNK + 5] ^= 1; (g / 'data/big.pak').write_bytes(bytes(big))
        (g / 'data/new.pak').unlink()
        pl = bytearray((g / 'lang/pl.pak').read_bytes()); pl[3] ^= 1; (g / 'lang/pl.pak').write_bytes(bytes(pl))
        before = len(srv.chunk_gets())
        out = self.run_dm('gogready:1', 'start', 'verify:%d' % GAME, 'wait:%d:%d:60000' % (GAME, DONE), 'app:%d' % GAME, 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assert_build(self.v2)
        repaired = srv.chunk_gets()[before:]
        self.assertLessEqual(len(repaired), 4 + 1 + 1)   # big.pak (4 parts), new.pak, pl.pak - nothing else
        self.assertEqual(self.find(out, 'app')['install_state'], 4)
        # Intact: verify finds nothing and downloads nothing; offline verify of an intact game works.
        before = len(srv.chunk_gets())
        out = self.run_dm('start', 'verify:%d' % GAME, 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE); self.assertEqual(len(srv.chunk_gets()), before)

    def test_uninstall_removes_the_folder(self):
        self.server()
        out = self.run_dm('gogready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE),
                          'uninstall:%d' % GAME, 'wait:%d:%d:60000' % (GAME, DONE), 'app:%d' % GAME, 'end')
        self.assertEqual(self.find(out, 'app')['install_state'], 0)
        self.assertFalse(self.game().exists())


if __name__ == '__main__':
    unittest.main()
