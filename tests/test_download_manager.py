"""Download manager (tasks 44-46): queue, persistence, install/update/verify/uninstall/move,
pause/resume/cancel, resume after a crash from the chunk journal, CDN failover, Retry-After,
network loss with backoff, manifest request code refresh, no space, Steam Cloud hooks and the
Cloud HTTP(S) transport; network worker native calls and the cover RAM capacity.

Everything runs locally: a fake TLS CDN (test-only CA, as in tests/test_steam_cdn.py), a fake CM
depot layer (tests/download_manager_fake.c) behind the production network worker, real
manifests and chunks built here (LZMA/zstd/zip compressed, AES encrypted with a known depot
key), and the production install store on temporary storage targets. Harnesses run with
ASan/UBSan; the managed memory counter must return to 0."""
import errno
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest

from tests.test_steam_cdn import FakeCdn, response
from tests.test_steam_chunk import Harness as ChunkHarness, vzip, vzstd, zstd_raw_frame, pkzip, payload, adler0
from tests.test_steam_manifest import b, mapping, chunk as chunk_proto, metadata, sections, zipped

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

NET = ['steam_artwork.c', 'steam_vdf.c', 'steam_wire.c', 'network_client.c', 'tls_platform.c', 'library_index.c','library_merge.c', 'memory_budget.c',
       'metadata_cache.c', 'cover_cache.c', 'private_store.c', 'library_search.c', 'library_sort.c','i18n.c', 'i18n_plural.c', 'game_details.c',
       'playtime_display.c', 'cover_image.c', 'performance.c', 'net_platform.c', 'contract.c', 'contract_json.c', 'pairing_store.c',
       'settings_platform.c', 'qr_code.c', 'app_paths.c', 'cover_choice.c','sgdb_match.c', 'provider.c', 'provider_steam.c']
DM = ['download_manager.c', 'offline_install.c', 'inno_setup.c', 'game_zip.c', 'release_fetch.c', 'runtime_prospero.c',
      'local_games.c', 'local_batch.c', 'pe_image.c', 'settings_store.c', 'game_data.c', 'local_manage.c', 'install_store.c', 'storage_targets.c', 'steam_cdn.c', 'steam_crypto.c', 'steam_lzma.c',
      'steam_zstd.c', 'steam_inflate.c', 'steam_transport.c', 'steam_manifest.c', 'steamworks_layer.c',
      # Epic games through the same queue (docs/EPIC_INSTALL.md): installer engine, stored manifests, facts, Epic Cloud.
      'epic_install.c', 'epic_store.c', 'epic_games.c', 'epic_cloud.c', 'epic_launch.c', 'epic_chunk.c', 'epic_manifest.c',
      # GOG games (docs/GOG_INSTALL.md, docs/GOG_CLOUD.md): content-system v2 through the same engine, registry, Cloud.
      'gog_install.c', 'gog_task.c', 'gog_cdn.c', 'gog_cloud.c', 'gog_launch.c', 'gog_playtime.c', 'gog_manifest.c', 'gog_json.c', 'gog_library.c', 'html_text.c', 'gog_auth.c', 'session_store.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
QUEUED, RUNNING, PAUSED, WAITING, DONE, FAILED, CANCELLED = range(7)
INSTALL, UPDATE, VERIFY, UNINSTALL, MOVE = 1, 2, 3, 4, 5
ERR = dict(NONE=0, OFFLINE=1, NETWORK=2, CDN=3, NOT_OWNED=4, NO_DEPOTS=5, MANIFEST=6, SPACE=7, STORAGE=8, IO=9, PLAN=10, MEMORY=11, DAMAGED=12)
INSTALLED_STATE = 4
INTERNAL, USB0 = 1, 16
EXT0, M2 = 32, 33   # STORAGE_ID_EXT: /mnt/ext0 extended storage, /mnt/ext1 M.2 SSD
KEY201 = bytes(range(1, 33))
KEY401 = bytes(range(101, 133))
FAULT_WRITE = 1


def config_text(network_build):
    """Writes network_config.h for the native backend (as tests/test_native_adapter.py)."""
    config = {'BACKEND_NATIVE': 1, 'SERVICE_HOST': '127.0.0.1', 'TLS_NAME': '127.0.0.1', 'DNS_PROBE': 'localhost', 'SERVICE_CA': 'unused',
              'SERVICE_PORT': 1, 'UNTRUSTED_PORT': 1, 'SLOW_PORT': 1, 'CONNECT_TIMEOUT_MS': 500, 'REQUEST_TIMEOUT_MS': 1000, 'COVER_DELAY_MS': 0}
    (network_build / 'network_config.h').write_text('\n'.join('#define PS5PCGL_' + k + ' ' + json.dumps(v) for k, v in config.items()) + '\n')


class Depot:
    """A depot version: files -> chunks (compressed + encrypted) and the CDN manifest body."""
    CODECS = ('vza', 'vsza', 'pk')

    def __init__(self, crypt, depot, gid, key, files, chunk_size=48 * 1024, codec_offset=0):
        self.depot, self.gid, self.key = depot, gid, key
        self.files = {}           # name -> bytes (None = directory)
        self.bodies = {}          # sha hex -> encrypted chunk body
        self.refs = {}            # name -> [(sha hex, offset, size, comp)]
        plains, order = [], []
        n = codec_offset
        for name, data, *rest in files:
            self.files[name] = data
            if data is None: continue
            size = rest[0] if rest else chunk_size
            for off in range(0, len(data), size):
                piece = data[off:off + size]
                codec = self.CODECS[n % 3]; n += 1
                packed = vzip(piece) if codec == 'vza' else vzstd(zstd_raw_frame(piece), piece) if codec == 'vsza' else pkzip(piece)
                plains.append(packed); order.append((name, off, piece))
        bodies = crypt.encrypt_many(plains, key) if plains else []
        for (name, off, piece), body in zip(order, bodies):
            sha = hashlib.sha1(piece).hexdigest()
            self.bodies[sha] = body
            self.refs.setdefault(name, []).append((sha, off, piece, len(body)))
        maps = []
        original = compressed = 0
        for name, data in self.files.items():
            if data is None:
                maps.append(mapping(name, 0, (), 64, None, hashlib.sha1(b'').digest())); continue
            chunks = [chunk_proto(piece, off, comp) for sha, off, piece, comp in self.refs.get(name, [])]
            original += len(data); compressed += sum(c for *_, c in self.refs.get(name, []))
            maps.append(mapping(name, len(data), chunks, 0, None, hashlib.sha1(data).digest()))
        body = b''.join(b(1, m) for m in maps)
        self.manifest = zipped(sections(body, metadata(body, depot=depot, gid=gid, original=original, compressed=compressed)))
        self.size, self.download = original, compressed

    def chunk_count(self): return len(self.bodies)


class Cdn:
    """Serves manifests and chunks of the registered depots; per-path counters and failure modes."""
    def __init__(self, require_code_from=0):
        self.depots = {}
        self.counts = {}
        self.lock = threading.Lock()
        self.require_code_from = require_code_from
        self.fail_requests = 0        # close the connection for the first N requests
        self.status_all = None        # (status, headers) for every request
        self.delay = 0.0
        self.chunk_delays = {}
        self.corrupt_every = 0        # every n-th chunk request: a damaged body of the right size
        self.close_every = 0          # every n-th chunk request: connection closed without a response
        self.busy_every = 0           # every n-th chunk request: 503 with Retry-After: 1
        self.chunk_no = 0
        self.server = FakeCdn(self.handle)
        self.port = self.server.port

    def add(self, depot):
        self.depots[(depot.depot, depot.gid)] = depot

    def handle(self, server, tls, request, conn_no, req_no):
        path = request.split(b' ')[1].decode()
        with self.lock:
            self.counts[path] = self.counts.get(path, 0) + 1
            if self.fail_requests > 0:
                self.fail_requests -= 1; return False
            status_all = self.status_all
        if status_all:
            tls.sendall(response(status_all[0], b'busy', headers=status_all[1], reason='X')); return True
        if self.delay: time.sleep(self.delay)
        parts = path.split('/')
        try:
            if parts[3] == 'manifest':
                depot, gid, code = int(parts[2]), int(parts[4]), int(parts[6]) if len(parts) > 6 else 0
                d = self.depots.get((depot, gid))
                if d is None: tls.sendall(response(404, b'')); return True
                if code < self.require_code_from: tls.sendall(response(401, b'', reason='Unauthorized')); return True
                tls.sendall(response(body=d.manifest)); return True
            if parts[3] == 'chunk':
                depot, sha = int(parts[2]), parts[4]
                if sha in self.chunk_delays:
                    time.sleep(self.chunk_delays[sha])
                with self.lock:
                    self.chunk_no += 1; k = self.chunk_no
                if self.close_every and k % self.close_every == 0: return False
                if self.busy_every and k % self.busy_every == 0:
                    tls.sendall(response(503, b'busy', headers={'Retry-After': '1'}, reason='Busy')); return True
                for (dep, _), d in self.depots.items():
                    if dep == depot and sha in d.bodies:
                        body = d.bodies[sha]
                        if self.corrupt_every and k % self.corrupt_every == 0:
                            body = body[:40] + bytes(x ^ 0x5A for x in body[40:80]) + body[80:]
                        tls.sendall(response(body=body)); return True
                tls.sendall(response(404, b'')); return True
        except (IndexError, ValueError):
            pass
        tls.sendall(response(400, b'')); return True

    def chunk_requests(self, depot=None):
        with self.lock:
            return sum(n for p, n in self.counts.items() if '/chunk/' in p and (depot is None or p.startswith('/depot/%d/' % depot)))

    def manifest_requests(self):
        with self.lock: return sum(n for p, n in self.counts.items() if '/manifest/' in p)

    def reset(self):
        with self.lock: self.counts = {}

    def close(self):
        self.server.close()


def write_config(path, apps, servers, extra=()):
    lines = []
    for appid, build, name, depots in apps:
        lines.append('app %d %d %s cloud' % (appid, build, name))
        for d, dlc, lang, flag, *other in depots:   # other: (depot_from_app,) for a depot of another app
            lines.append('depot %d %d %d %d %d %d %d %s 64 %s' % (appid, d.depot, d.gid, d.size, d.download, dlc, other[0] if other else 0, lang, flag))
            lines.append('key %d %s' % (d.depot, d.key.hex()))
    for port in servers:
        lines.append('server 127.0.0.1 %d' % port)
    lines += list(extra)
    Path(path).write_text('\n'.join(lines) + '\n')


class DownloadManagerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        work = Path(cls.tmp.name)
        source, archive = network_deps.build(host=True)
        build = work / 'build'; build.mkdir()
        config_text(build)
        trust = build / 'trust.c'
        trust.write_text('#include <stddef.h>\nstatic const unsigned char pem[]=' + json.dumps((ROOT / 'config/server-ca.pem').read_text()) +
                         ';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        flags = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                 '-pthread', '-DPS5PCGL_MAPPED_BUFFERS=1', '-I', str(build), '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                 '-DMBEDTLS_CONFIG_FILE="tls_config.h"']
        cls.exe = build / 'dm_asan'
        subprocess.run([*flags, '-DSTEAM_TRANSPORT_TEST=1', '-DSTEAM_CDN_TEST=1', '-DDOWNLOAD_MANAGER_TEST=1', '-DINSTALL_STORE_TEST=1',
                        str(trust), str(ROOT / 'tests/download_manager_harness.c'), str(ROOT / 'tests/download_manager_fake.c'),
                        str(ROOT / 'tests/native_adapter_fake.c'), str(ROOT / 'tests/sgdb_fake.c'), *[str(ROOT / 'src' / f) for f in NET + DM], str(archive), '-o', str(cls.exe)], check=True)
        cls.calls_exe = build / 'calls_asan'
        subprocess.run([*flags, str(ROOT / 'tests/native_adapter_calls_harness.c'), str(ROOT / 'tests/native_adapter_fake.c'), str(ROOT / 'tests/sgdb_fake.c'),
                        *[str(ROOT / 'src' / f) for f in NET + ['steam_transport.c']], str(archive), '-o', str(cls.calls_exe)], check=True)
        crypt_dir = work / 'crypt'; crypt_dir.mkdir()
        cls.crypt = ChunkHarness(crypt_dir, sanitize=False)
        # Game 20 v1: base depot 201 (3 files, a directory, an empty file) + owned DLC depot 401;
        # depot 202 (German) and 203 (low violence) must never be selected.
        cls.exe_v1 = payload(200 * 1024, 'exe-v1')
        cls.level1 = payload(100 * 1024, 'level1')
        cls.dlc = payload(70 * 1024, 'dlc')
        cls.v1 = Depot(cls.crypt, 201, 1111, KEY201, [('game.exe', cls.exe_v1), ('data/level1.bin', cls.level1), ('data/empty.txt', b''), ('saves', None)])
        cls.dlc401 = Depot(cls.crypt, 401, 4444, KEY401, [('dlc/content.pak', cls.dlc)])
        cls.german = Depot(cls.crypt, 202, 2222, KEY201, [('lang/de.txt', b'deutsch')])
        cls.lowv = Depot(cls.crypt, 203, 3333, KEY201, [('gore.pak', b'x' * 10)])
        # v2: game.exe changes one chunk, level1 unchanged, level2 new, empty.txt removed.
        cls.exe_v2 = cls.exe_v1[:48 * 1024] + payload(48 * 1024, 'exe-v2-patch') + cls.exe_v1[96 * 1024:]
        cls.level2 = payload(60 * 1024, 'level2')
        cls.v2 = Depot(cls.crypt, 201, 1112, KEY201, [('game.exe', cls.exe_v2), ('data/level1.bin', cls.level1), ('data/level2.bin', cls.level2), ('saves', None)])
        # Game 30: many small chunks (journal flushes every 32 chunks).
        cls.big = payload(100 * 4096, 'big')
        cls.many = Depot(cls.crypt, 301, 5555, KEY201, [('big.bin', cls.big, 4096)])
        # Game 30 with a file far larger than any disk (no space).
        cls.huge = Depot(cls.crypt, 302, 6666, KEY201, [('huge.bin', b'')])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        for d in ['state', 'net', 'data', 'mnt/usb0', 'prospero', 'homebrew']:
            (self.work / d).mkdir(parents=True, mode=0o700)
        os.chmod(self.work / 'state', 0o700); os.chmod(self.work / 'net', 0o700)
        self.cdns = []

    def tearDown(self):
        for c in self.cdns: c.close()

    def cdn(self, *depots, **kw):
        c = Cdn(**kw)
        for d in depots: c.add(d)
        self.cdns.append(c); return c

    def config(self, name, apps, servers, extra=()):
        p = self.work / name; write_config(p, apps, servers, extra); return p

    def game20(self, v=None, dlc_owned=True):
        v = v or self.v1
        return [(20, 1001 if v is self.v1 else 1002, 'Gra_20', [(v, 0, '-', ''), (self.dlc401, 40 if dlc_owned else 99, '-', ''),
                                                              (self.german, 0, 'german', ''), (self.lowv, 0, '-', 'lowviolence')])]

    def run_dm(self, config, *cmds, retry=100, timeout=2000, cloud_port=0, check_end=True, env=None):
        args = [str(self.exe), str(self.work), 'testcfg:%d:%d:%d' % (retry, timeout, cloud_port), 'config:%s' % config, *cmds]
        r = subprocess.run(args, capture_output=True, text=True, env={**ENV, 'DM_FAKE_CONFIG': str(config), **(env or {})}, timeout=300)
        self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-8000:])
        self.assertNotIn('runtime error', r.stderr)
        lines = [json.loads(x) for x in r.stdout.splitlines()]
        if check_end:
            self.assertEqual(lines[-1]['cmd'], 'end'); self.assertEqual(lines[-1]['memory_current'], 0); self.assertEqual(lines[-1]['diag_bad'], 0)
        return lines

    def find(self, lines, cmd, n=0):
        found = [x for x in lines if x['cmd'] == cmd]
        return found[n]

    def game_dir(self, root='data', appid=20):
        return self.work / root / 'ps5pcgamelauncher/games' / ('steam-%d' % appid)

    def assert_v1_files(self, root='data'):
        g = self.game_dir(root)
        self.assertEqual((g / 'game.exe').read_bytes(), self.exe_v1)
        self.assertEqual((g / 'data/level1.bin').read_bytes(), self.level1)
        self.assertEqual((g / 'data/empty.txt').read_bytes(), b'')
        self.assertTrue((g / 'saves').is_dir())
        self.assertEqual((g / 'dlc/content.pak').read_bytes(), self.dlc)
        self.assertFalse((g / 'lang').exists()); self.assertFalse((g / 'gore.pak').exists())
        self.assertEqual(list((g / '.ps5steam/staging').iterdir()), [])

    # ------------------------------------------------------------------ tests
    def test_native_calls_run_on_the_network_worker_and_cover_capacity_shrinks(self):
        r = subprocess.run([str(self.calls_exe), str(self.work / 'net'), str(ROOT / 'tests/fixtures/covers/green.jpg')],
                           capture_output=True, text=True, env=ENV, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr[-6000:])
        out = json.loads(r.stdout)
        self.assertTrue(all(out[k] for k in ['native_calls', 'worker_thread', 'offline_and_owner', 'withdraw', 'queue_bound', 'stop', 'cover_capacity',
                                             'live_licences']))

    def test_install_selects_depots_downloads_verifies_and_reports_progress(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'size:20', 'sleep:300', 'app:20', 'install:20:1', 'wait:20:4:60000', 'app:20', 'calls', 'status', 'end')
        size = self.find(out, 'app')
        self.assertEqual((size['size_known'], size['install_size'], size['download_size']), (1, self.v1.size + self.dlc401.size, self.v1.download + self.dlc401.download))
        done = self.find(out, 'wait')
        self.assertEqual((done['rc'], done['state'], done['error'], done['op']), (0, DONE, 0, INSTALL))
        self.assertEqual(done['bytes_done'], done['bytes_total']); self.assertEqual(done['bytes_total'], self.v1.download + self.dlc401.download)
        self.assertEqual(done['files_done'], 4); self.assertEqual(done['name'], 'Gra_testowa ąę')
        self.assertTrue(self.find(out, 'waitinfo')['seen_running'])
        app = self.find(out, 'app', 1)
        self.assertEqual((app['install_state'], app['target'], app['build'], app['queued']), (INSTALLED_STATE, INTERNAL, 1001, -1))
        self.assert_v1_files()
        self.assertEqual(c.chunk_requests(), self.v1.chunk_count() + self.dlc401.chunk_count())
        self.assertEqual(c.manifest_requests(), 2)
        self.assertEqual(c.chunk_requests(202) + c.chunk_requests(203), 0)
        calls = self.find(out, 'calls'); self.assertEqual(calls['key'], 2); self.assertEqual(calls['servers'], 1)
        # Queue file persisted; restart keeps the finished entry and the install table.
        out = self.run_dm(cfg, 'start', 'status', 'app:20', 'install:20:1', 'end')
        st = self.find(out, 'status')
        self.assertEqual([(e['appid'], e['state']) for e in st['entries']], [(20, DONE)])
        self.assertEqual(self.find(out, 'app')['install_state'], INSTALLED_STATE)
        self.assertEqual(self.find(out, 'install')['errno'], errno.EEXIST)  # already installed

    def beta20(self, *extra):
        return ['beta 20 998', 'manifest 201 1112 %d %d' % (self.v2.size, self.v2.download),
                'manifest 401 4444 %d %d' % (self.dlc401.size, self.dlc401.download),
                'betacode 1112', 'publiccode 1111', *extra]

    def test_branch_estimate_changed_chunks_pause_restart_and_public(self):
        c = self.cdn(self.v1, self.v2, self.dlc401)
        cfg = self.config('branch', self.game20(), [c.port], self.beta20())
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:30000', 'branches:20',
                          'preview:20:1', 'choose:20:1', 'faults:0:200:0', 'choose:20', 'pause:20', 'end')
        self.assertEqual(self.find(out, 'branches')['current'], 'public')
        preview = self.find(out, 'preview')
        self.assertEqual((preview['known'], preview['bytes']), (1, sum(len(v) for k, v in self.v2.bodies.items() if k not in self.v1.bodies)))
        self.assertEqual([x['rc'] for x in out if x['cmd'] == 'choose'], [-1, 0])
        self.assert_v1_files()
        chunks = c.chunk_requests()
        out = self.run_dm(cfg, 'start', 'login', 'resume:20', 'wait:20:4:30000', 'app:20', 'branches:20', 'end')
        self.assertEqual((self.find(out, 'app')['build'], self.find(out, 'branches')['current']), (998, 'legacy'))
        self.assertEqual(c.chunk_requests() - chunks, len(self.v2.bodies.keys() - self.v1.bodies.keys()))
        self.assertEqual((self.game_dir() / 'game.exe').read_bytes(), self.exe_v2)
        out = self.run_dm(cfg, 'start', 'login', 'branches:20', 'preview:20:0', 'choose:20', 'wait:20:4:30000', 'app:20', 'end')
        self.assertEqual(self.find(out, 'app')['build'], 1001)
        self.assert_v1_files()

    def test_branch_install_repair_missing_and_uninstall(self):
        c = self.cdn(self.v2, self.dlc401)
        cfg = self.config('branch', self.game20(), [c.port], self.beta20('betacode 4444'))
        out = self.run_dm(cfg, 'start', 'login', 'branches:20', 'preview:20:1', 'choose:20', 'end')
        self.assertEqual(self.find(out, 'choose')['current'], 'legacy')
        out = self.run_dm(cfg, 'start', 'login', 'size:20', 'sleep:300', 'app:20', 'install:20:1', 'wait:20:4:30000', 'end')
        self.assertEqual(self.find(out, 'app')['download_size'], self.v2.download + self.dlc401.download)
        self.assertEqual(self.find(out, 'wait')['rc'], 0)
        (self.game_dir() / 'game.exe').write_bytes(b'damaged')
        (self.game_dir() / '.ps5steam/manifest-401.bin').unlink()
        out = self.run_dm(cfg, 'start', 'login', 'verify:20', 'wait:20:4:30000', 'check:20', 'sleep:800', 'app:20', 'end')
        self.assertEqual(self.find(out, 'app')['update'], 1)
        self.assertTrue((self.game_dir() / '.ps5steam/manifest-401.bin').is_file())
        self.assertEqual((self.game_dir() / 'game.exe').read_bytes(), self.exe_v2)
        for extra in [[], self.beta20('encrypted 20 401'), self.beta20('manifest 201 0 0 0')]:
            gone = self.config('gone', self.game20(), [c.port], extra)
            out = self.run_dm(gone, 'start', 'login', 'branches:20', 'update:20', 'wait:20:5:10000', 'app:20', 'end')
            self.assertEqual(self.find(out, 'app')['missing'], int(not extra))
            self.assertEqual(self.find(out, 'branches')['missing'], int(not extra))
            self.assertEqual(self.find(out, 'wait')['error'], 32)  # DL_ERR_BRANCH
            self.assertEqual((self.game_dir() / 'dlc/content.pak').read_bytes(), self.dlc)
        out = self.run_dm(cfg, 'start', 'login', 'uninstall:20', 'wait:20:4:10000', 'branches:20', 'end')
        self.assertEqual(self.find(out, 'branches')['current'], 'public')

    def test_branch_without_newer_dlc_removes_it_and_has_no_pending_update(self):
        c = self.cdn(self.v1, self.v2, self.dlc401)
        cfg = self.config('branch', self.game20(), [c.port], self.beta20('manifest 401 0 0 0'))
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:30000', 'branches:20',
                          'preview:20:1', 'choose:20', 'wait:20:4:30000', 'check:20', 'waitcheck', 'app:20', 'end')
        self.assertEqual(self.find(out, 'preview')['bytes'], sum(len(v) for k, v in self.v2.bodies.items() if k not in self.v1.bodies))
        self.assertEqual(self.find(out, 'wait', 1)['rc'], 0)
        app = self.find(out, 'app')
        self.assertEqual((app['build'], app['download_size'], app['update']), (998, self.v2.download, 1))
        self.assertFalse((self.game_dir() / 'dlc/content.pak').exists())
        self.assertFalse((self.game_dir() / '.ps5steam/manifest-401.bin').exists())

    def test_branch_no_windows_base_or_required_encrypted_manifest(self):
        c = self.cdn(self.v1, self.v2, self.dlc401)
        public = self.config('public', self.game20(), [c.port], self.beta20())
        self.run_dm(public, 'start', 'login', 'install:20:1', 'wait:20:4:30000', 'end')
        for flag, extra in [('linux', []), ('', ['encrypted 20 201'])]:
            apps = [(20, 1001, 'Game', [(self.v1, 0, '-', flag), (self.dlc401, 40, '-', '')])]
            cfg = self.config('no-base', apps, [c.port], self.beta20(*extra))
            out = self.run_dm(cfg, 'start', 'login', 'branches:20', 'preview:20:1', 'choose:20', 'end')
            self.assertEqual(self.find(out, 'preview')['state'], 8)
            self.assertEqual(self.find(out, 'choose')['rc'], -1)
            self.assert_v1_files()
        cfg = self.config('unowned', self.game20(dlc_owned=False), [c.port], self.beta20('encrypted 20 401'))
        out = self.run_dm(cfg, 'start', 'login', 'branches:20', 'preview:20:1', 'end')
        self.assertEqual(self.find(out, 'preview')['known'], 1)

    def test_branch_redist_public_only_one_lookup_size_resume_and_repair(self):
        vc = Depot(self.crypt, 228989, 9891, KEY401, [('_CommonRedist/vc.exe', b'VC')])
        c = self.cdn(self.v2, vc)
        extra = self.beta20('depot 20 228989 0 0 0 0 228980 - 64 shared',
                            'depot 20 228990 0 0 0 0 228980 - 64 shared',
                            'codeapp 228989 228980', 'publiccode 9891')
        apps = [(20, 1001, 'Game', [(self.v1, 0, '-', '')]), (228980, 1, 'Common', [(vc, 0, '-', '')])]
        cfg = self.config('redist', apps, [c.port], extra)
        out = self.run_dm(cfg, 'start', 'login', 'branches:20', 'preview:20:1', 'choose:20', 'calls',
                          'size:20', 'sleep:300', 'app:20', 'calls', 'faults:0:200:0', 'install:20:1', 'pause:20', 'end')
        self.assertEqual(self.find(out, 'calls', 1)['appinfo'] - self.find(out, 'calls')['appinfo'], 2)
        self.assertEqual(self.find(out, 'app')['download_size'], self.v2.download + vc.download)
        out = self.run_dm(cfg, 'start:20', 'login', 'resume:20', 'wait:20:4:30000', 'check:20', 'waitcheck', 'app:20', 'end')
        self.assertEqual((self.find(out, 'appinfo')['rc'], self.find(out, 'appinfo')['branch']), (1, 'legacy'))
        self.assertEqual((self.find(out, 'wait')['rc'], self.find(out, 'app')['update']), (0, 1))
        self.assertEqual((self.game_dir() / '_CommonRedist/vc.exe').read_bytes(), b'VC')
        manifest = self.game_dir() / '.ps5steam/manifest-228989.bin'
        manifest.unlink()
        # The installed GID still belongs to public even if the reference disappears from live PICS.
        repair = [line for line in extra if not line.startswith('depot 20 228989 ')]
        denied = self.config('refuse', apps, [c.port], [*repair, 'fail code 1 -6 15'])
        out = self.run_dm(denied, 'start', 'login', 'verify:20', 'wait:20:5:10000', 'end')
        self.assertEqual(self.find(out, 'wait')['error'], ERR['NOT_OWNED'])
        c.require_code_from = 4243
        cfg = self.config('retry', apps, [c.port], repair)
        out = self.run_dm(cfg, 'start', 'login', 'resume:20', 'wait:20:4:30000', 'calls', 'end')
        self.assertEqual(self.find(out, 'wait')['rc'], 0)
        self.assertGreaterEqual(self.find(out, 'calls')['code'], 2)
        self.assertTrue(manifest.is_file())

    def test_branch_owner_prefers_same_version_then_public_per_depot(self):
        v = Depot(self.crypt, 301, 5556, KEY201, [('big.bin', b'older')])
        c = self.cdn(self.v1, self.v2, v, self.dlc401, self.many)
        apps = [(20, 1001, 'Game', [(self.v1, 0, '-', '')]),
                (21, 1002, 'Owner', [(self.many, 0, '-', ''), (self.dlc401, 0, '-', '')])]
        extra = self.beta20('depot 20 301 0 0 0 0 21 - 64', 'depot 20 401 0 0 0 0 21 - 64',
                            'beta 21 5', 'manifest 301 5556 %d %d' % (v.size, v.download), 'manifest 401 0 0 0',
                            'codeapp 301 21', 'codeapp 401 21', 'betacode 5556', 'publiccode 4444', 'publiccode 5555')
        cfg = self.config('owner', apps, [c.port], extra)
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:30000', 'branches:20', 'preview:20:1',
                          'choose:20', 'wait:20:4:30000', 'check:20', 'waitcheck', 'app:20', 'end')
        self.assertEqual(self.find(out, 'preview')['bytes'], v.download + sum(len(b) for k, b in self.v2.bodies.items() if k not in self.v1.bodies))
        self.assertEqual(self.find(out, 'app')['update'], 1)
        self.assertEqual((self.game_dir() / 'big.bin').read_bytes(), b'older')
        self.assertEqual((self.game_dir() / 'dlc/content.pak').read_bytes(), self.dlc)
        # The owner withdraws the branch. Verify must still ask for the original beta GID by name.
        (self.game_dir() / '.ps5steam/manifest-301.bin').unlink()
        cfg = self.config('owner-gone', apps, [c.port], [e for e in extra if not e.startswith(('beta 21', 'manifest 301 '))])
        out = self.run_dm(cfg, 'start', 'login', 'verify:20', 'wait:20:4:30000', 'update:20', 'wait:20:4:30000', 'end')
        self.assertEqual([x['rc'] for x in out if x['cmd'] == 'wait'], [0, 0])
        self.assertEqual((self.game_dir() / 'big.bin').read_bytes(), self.big)

    def test_branch_transient_private_read_retried_before_ready(self):
        cfg = self.config('branch', self.game20(), [], self.beta20())
        self.run_dm(cfg, 'start', 'login', 'branches:20', 'preview:20:1', 'choose:20', 'end')
        out = self.run_dm(cfg, 'start:20', 'appinfo:20', 'login', 'branches:20', 'end', env={'DM_TEST_STORE_RETRY': '1'})
        self.assertEqual([(x['rc'], x['branch']) for x in out if x['cmd'] == 'appinfo'], [(1, ''), (1, 'legacy')])
        self.assertEqual(self.find(out, 'branches')['current'], 'legacy')
        self.assertFalse((self.work / 'state/steam-branches.bin.bad').exists())

    def test_branch_storage_link_never_followed_public_install_and_early_launch(self):
        target = self.work / 'unrelated'
        target.write_bytes(b'preserve this file')
        (self.work / 'state/steam-branches.bin').symlink_to(target)
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('branch', self.game20(), [c.port], self.beta20())
        out = self.run_dm(cfg, 'start:20', 'login', 'branches:20', 'install:20:1', 'wait:20:4:30000', 'end')
        self.assertEqual(self.find(out, 'appinfo')['rc'], 1)
        self.assertEqual(self.find(out, 'branches')['current'], 'public')
        self.assertEqual(self.find(out, 'wait')['rc'], 0)
        self.assertEqual(target.read_bytes(), b'preserve this file')

    def test_corrupt_choices_isolate_beta_and_reselect_after_restart(self):
        c = self.cdn(self.v1, self.v2, self.dlc401, self.many)
        apps = self.game20() + [(30, 2, 'Public', [(self.many, 0, '-', '')])]
        cfg = self.config('branch', apps, [c.port], self.beta20())
        self.run_dm(cfg, 'start', 'login', 'branches:20', 'preview:20:1', 'choose:20', 'install:20:1', 'wait:20:4:30000', 'end')
        choices = self.work / 'state/steam-branches.bin'
        bad = choices.with_suffix('.bin.bad')
        choices.write_bytes(b'damaged')
        out = self.run_dm(cfg, 'start:30', 'login', 'appinfo:30', 'install:30:1', 'wait:30:4:30000', 'verify:30',
                          'wait:30:4:30000', 'update:30', 'wait:30:4:30000', 'appinfo:20', 'app:20', 'end')
        self.assertEqual([x['rc'] for x in out if x['cmd'] == 'wait'], [0, 0, 0])
        self.assertEqual([(x['rc'], x['branch']) for x in out if x['cmd'] == 'appinfo'], [(1, ''), (0, ''), (0, 'legacy')])
        self.assertEqual(self.find(out, 'app')['missing'], 1)
        self.assertEqual(bad.read_bytes(), b'damaged')
        out = self.run_dm(cfg, 'start:30', 'login', 'update:20', 'wait:20:5:10000', 'branches:20', 'preview:20:1',
                          'choose:20', 'wait:20:4:30000', 'app:20', 'end')
        self.assertEqual(self.find(out, 'appinfo')['rc'], 1)
        self.assertEqual(self.find(out, 'wait')['error'], 32)  # DL_ERR_BRANCH
        self.assertEqual(self.find(out, 'branches')['missing'], 1)
        self.assertEqual(self.find(out, 'wait', 1)['rc'], 0)
        self.assertEqual(self.find(out, 'app')['missing'], 0)
        self.assertEqual((self.game_dir() / 'game.exe').read_bytes(), self.exe_v2)
        self.assertTrue(choices.read_bytes().startswith(b'PS5BRN1'))
        self.assertEqual(bad.read_bytes(), b'damaged')
        out = self.run_dm(cfg, 'start:20', 'login', 'branches:20', 'end')
        self.assertEqual(self.find(out, 'appinfo')['branch'], 'legacy')
        self.assertEqual(self.find(out, 'branches')['current'], 'legacy')
        choices.unlink()
        out = self.run_dm(cfg, 'start', 'login', 'branches:20', 'preview:20:0', 'choose:20', 'wait:20:4:30000', 'end')
        self.assertEqual(self.find(out, 'wait')['rc'], 0)
        self.assertTrue(choices.is_file())
        self.assertFalse((self.game_dir() / '.ps5steam/branch.bin').exists())
        self.assert_v1_files()

    def test_branch_family_copy_and_changed_dlc(self):
        env = {'DM_FAKE_FAMILY': '1'}
        beta = Depot(self.crypt, 401, 4445, KEY401, [('dlc/content.pak', b'legacy content')])
        c = self.cdn(self.v2, beta)
        cfg = self.config('family', [(20, 1001, 'Family', [(self.v1, 0, '-', ''), (self.dlc401, 41, '-', '')])],
                          [c.port], self.beta20('manifest 401 4445 %d %d' % (beta.size, beta.download), 'betacode 4445'))
        self.run_dm(cfg, 'start', 'login', 'end', env=env)
        out = self.run_dm(cfg, 'start', 'signin', 'branches:20', 'preview:20:1', 'choose:20', 'install:20:1',
                          'wait:20:4:30000', 'dlcquery:20', 'dlcwait:20', 'calls', 'end', env=env)
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertGreater(self.find(out, 'calls')['access'], 3)
        self.assertEqual(self.find(out, 'dlcwait')['entries'], [[41, 1, 1, 1, beta.size, beta.download]])
        self.assertEqual((self.game_dir() / 'dlc/content.pak').read_bytes(), b'legacy content')
        out = self.run_dm(cfg, 'start', 'signin', 'verify:20', 'wait:20:5:10000', 'calls', 'end', env={**env, 'DM_FAKE_LOST':'1'})
        self.assertEqual((self.find(out, 'wait')['error'], self.find(out, 'calls')['key']), (23, 0))

    def test_integration_app_info_and_installed_list_for_the_launch_pipeline(self):
        """download_app_info runs on the network worker (owned DLC per depot, offline before sign-in);
        download_installed lists only INSTALLED games."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(dlc_owned=False), [c.port])
        out = self.run_dm(cfg, 'start', 'appinfo:20', 'installed', 'login', 'appinfo:20', 'install:20:1', 'wait:20:4:60000',
                          'installed', 'appinfo:999', 'end')
        offline, online = self.find(out, 'appinfo'), self.find(out, 'appinfo', 1)
        self.assertEqual((offline['rc'], offline['depots'], offline['dlc']), (1, 0, []))
        self.assertEqual((online['rc'], online['appid'], online['depots']), (0, 20, 4))
        self.assertEqual(online['dlc'], [[99, 0]])                       # DLC 99 is not owned by the account
        self.assertEqual(self.find(out, 'installed')['appids'], [])
        self.assertEqual(self.find(out, 'installed', 1)['appids'], [20])
        self.assertNotEqual(self.find(out, 'appinfo', 2)['rc'], 0)       # unknown app: CM error, zeroed result
        self.assertEqual(self.find(out, 'appinfo', 2)['depots'], 0)
        cfg = self.config('d.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'appinfo:20', 'calls', 'logout', 'sleep:1500', 'calls', 'end')
        self.assertEqual(self.find(out, 'appinfo')['dlc'], [[40, 1]])   # owned DLC (catalog)
        # forget_account: once per installed game folder after the logout, never before.
        before, after = self.find(out, 'calls'), self.find(out, 'calls', 1)
        self.assertEqual((before['forget'], after['forget'], after['forget_bad']), (0, 1, 0))
        # Restart with the saved session: the library comes from the cache (no sync at start-up, 2026-10-26),
        # and owned DLC still counts (before the fix: none, so ETS2 started without its DLC).
        cfg = self.config('e.txt', self.game20(), [c.port])
        self.run_dm(cfg, 'start', 'login', 'end')
        out = self.run_dm(cfg, 'start', 'signin', 'appinfo:20', 'end')
        self.assertEqual((self.find(out, 'signin')['from_disk'], self.find(out, 'signin')['account_ready']), (1, 1))
        self.assertEqual(self.find(out, 'appinfo')['dlc'], [[40, 1]])

    def test_wave4_language_choice_changes_depot_selection_and_drops_cached_sizes(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'size:20', 'sleep:300', 'app:20', 'lang:german', 'app:20', 'size:20', 'sleep:300', 'app:20',
                          'lang:klingon', 'lang:-', 'end')
        langs = [x for x in out if x['cmd'] == 'lang']
        self.assertEqual([(x['rc'], x['language']) for x in langs], [(0, 'german'), (-1, 'german'), (0, 'english')])  # host: no SystemService
        polish, dropped, german = self.find(out, 'app'), self.find(out, 'app', 1), self.find(out, 'app', 2)
        self.assertEqual((polish['size_known'], polish['install_size']), (1, self.v1.size + self.dlc401.size))  # no Polish depot: English
        self.assertEqual(dropped['size_known'], 0)                                       # selection changed: size recomputed
        self.assertEqual((german['size_known'], german['install_size']), (1, self.v1.size + self.dlc401.size + self.german.size))

    def test_game_language_override_of_the_profile_selects_that_games_depots(self):
        """docs/GAME_PROFILES.md "Język gry": the profile's override (DownloadConfig.game_language) wins over the default
        for that game only; a language the game lacks still falls back to English."""
        c = self.cdn(self.v1, self.dlc401, self.german)
        cfg = self.config('c.txt', self.game20(), [c.port])
        env = {'DM_GAME_LANGUAGE': '20:3,21:1'}   # 20: niemiecki, 21: polski
        out = self.run_dm(cfg, 'start', 'login', 'size:20', 'sleep:300', 'app:20', 'gamelang:20', 'app:20', 'effective:20', 'effective:21',
                          'effective:22', 'gamelang:0', 'install:20:1', 'wait:20:4:60000', 'end', env=env)
        first, dropped = self.find(out, 'app'), self.find(out, 'app', 1)
        self.assertEqual((first['size_known'], first['install_size']), (1, self.v1.size + self.dlc401.size + self.german.size))
        self.assertEqual((self.find(out, 'gamelang')['rc'], dropped['size_known']), (0, 0))   # this game's size recomputed
        self.assertEqual([x['language'] for x in out if x['cmd'] == 'effective'], ['german', 'polish', 'polish'])
        self.assertEqual(self.find(out, 'gamelang', 1)['rc'], -1)
        self.assertEqual((self.game_dir() / 'lang/de.txt').read_bytes(), b'deutsch')
        # Without the override: the default (Polish) is missing from the game -> English, no German depot.
        out = self.run_dm(cfg, 'start', 'login', 'size:20', 'sleep:300', 'app:20', 'end')
        self.assertEqual(self.find(out, 'app')['install_size'], self.v1.size + self.dlc401.size)

    def test_game_languages_from_the_appinfo_lists(self):
        c = self.cdn(self.v1)
        cfg = self.config('c.txt', self.game20(), [c.port], ['languages 20 english,polish,klingon,German'])
        out = self.run_dm(cfg, 'start', 'applang:20', 'login', 'applang:20', 'applang:21', 'end')
        langs = [x for x in out if x['cmd'] == 'applang']
        self.assertEqual((langs[0]['rc'], langs[0]['languages']), (1, []))                 # signed out: NETWORK_CALL_OFFLINE
        self.assertEqual((langs[1]['rc'], langs[1]['languages']), (0, ['polish', 'english', 'german']))
        self.assertNotEqual(langs[2]['rc'], 0)                                             # unknown app
        text = self.work / 'langs.vdf'
        text.write_text('"appinfo"\n{\n"common"\n{\n"languages"\n{\n"english" "1"\n"french" "0"\n"czech" "false"\n}\n'
                        '"supported_languages"\n{\n"polish"\n{\n"supported" "true"\n"full_audio" "false"\n}\n'
                        '"japanese"\n{\n"supported" "false"\n}\n"german"\n{\n"subtitles" "true"\n}\n}\n}\n'
                        '"extended"\n{\n"languages"\n{\n"russian" "1"\n}\n}\n}\n')
        bad = self.work / 'bad.vdf'
        bad.write_text('"appinfo"\n{\n"common"\n{\n')
        none = self.work / 'none.vdf'
        none.write_text('"appinfo"\n{\n"common"\n{\n"type" "Game"\n}\n}\n')
        out = self.run_dm(cfg, f'parselang:{text}', f'parselang:{bad}', f'parselang:{none}', 'end')
        p = [x for x in out if x['cmd'] == 'parselang']
        self.assertEqual((p[0]['rc'], p[0]['languages']), (0, ['polish', 'english', 'german']))
        self.assertEqual((p[1]['rc'], p[1]['languages']), (-1, []))
        self.assertEqual((p[2]['rc'], p[2]['languages']), (0, []))

    def test_wave4_install_table_for_the_ui_follows_installs_moves_and_uninstalls(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'table', 'table', 'login', 'install:20:1', 'wait:20:4:60000', 'table', 'table', 'move:20:16',
                          'wait:20:4:60000', 'table', 'uninstall:20', 'wait:20:4:60000', 'table', 'end')
        t = [x for x in out if x['cmd'] == 'table']
        self.assertEqual((t[0]['rc'], t[0]['entries']), (0, []))                     # start-up scan done, nothing installed
        self.assertEqual(t[1]['rc'], 2)                                              # unchanged: nothing copied
        self.assertEqual((t[2]['rc'], t[2]['entries']), (0, [[20, INTERNAL, INSTALLED_STATE, 0]]))
        self.assertGreater(t[2]['revision'], t[0]['revision'])
        self.assertEqual(t[3]['rc'], 2)
        self.assertEqual(t[4]['entries'], [[20, USB0, INSTALLED_STATE, 0]])
        self.assertEqual(t[5]['entries'], [])
        # A damaged record is listed too (the UI shows "Uszkodzona").
        (self.game_dir()).mkdir(parents=True)
        out = self.run_dm(cfg, 'start', 'table', 'end')
        self.assertEqual([e[0] for e in self.find(out, 'table')['entries']], [20])
        self.assertNotEqual(self.find(out, 'table')['entries'][0][3], 0)

    def test_personal_cached_and_unlisted_use_no_family_worker_even_on_timeout(self):
        apps=self.game20()+[(99,1,'Tool',[(self.v1,0,'-','')])]
        cfg=self.config('personal.txt',apps,[],['fail access 100 -5 0','fail appinfo 1 -5 0','dlclist 99 40'])
        out=self.run_dm(cfg,'start','login','access:20','appinfo:20','access:99','appinfo:99','dlc:99','calls','end')
        self.assertEqual(self.find(out,'appinfo')['rc'],-5)
        self.assertEqual(self.find(out,'appinfo',1)['rc'],0)
        self.assertEqual(self.find(out,'dlc')['dlc'],[40])
        self.assertEqual([x['rc'] for x in out if x['cmd']=='access'],[0,0])
        self.assertEqual(self.find(out,'calls')['access'],0)
        out=self.run_dm(cfg,'start','signin','access:20','access:99','calls','end')
        self.assertEqual([(x['live'],x['rc'],x['family']) for x in out if x['cmd']=='access'],[(-2,0,0),(-1,0,0)])
        self.assertEqual(self.find(out,'calls')['access'],0)

    def test_cached_family_routes_play_install_dlc_update_and_repair_to_confirmation(self):
        env={'DM_FAKE_FAMILY':'1'}
        cfg=self.config('family.txt',self.game20(),[],['dlclist 20 40,41','deny 201'])
        self.run_dm(cfg,'start','login','end',env=env)
        out=self.run_dm(cfg,'start','signin','access:20','appinfo:20','dlc:20','access:20','install:20:1','wait:20:5:10000','calls','end',env=env)
        self.assertEqual([(x['live'],x['rc'],x['copy']) for x in out if x['cmd']=='access'],[(-2,0,1)]*2)
        self.assertEqual(self.find(out,'dlc')['dlc'],[41])
        self.assertEqual(self.find(out,'calls')['key'],1) # terminal simulated key refusal before any CDN
        self.assertEqual(self.find(out,'wait')['error'],ERR['NOT_OWNED'])
        env['DM_FAKE_LOST']='1'
        for op in ['update','verify']:
            out=self.run_dm(cfg,'seedinstall:20:201:1100','start','signin','access:20','dlc:20',op+':20','wait:20:5:10000','calls','end',env=env)
            self.assertEqual((self.find(out,'access')['rc'],self.find(out,'dlc')['rc']),(-20,-20))
            self.assertEqual(self.find(out,'wait')['error'],23)
            self.assertEqual(self.find(out,'calls')['key'],0)

    def test_unconfirmed_cached_family_install_stops_after_one_check(self):
        env={'DM_FAKE_FAMILY':'1'}
        cfg=self.config('unknown.txt',self.game20(),[],['fail access 10 -22 0'])
        self.run_dm(cfg,'start','login','end',env=env)
        out=self.run_dm(cfg,'start','signin','install:20:1','wait:20:5:5000','sleep:300','calls','end',env=env)
        self.assertEqual(self.find(out,'wait')['error'],24)
        self.assertEqual((self.find(out,'calls')['access'],self.find(out,'calls')['key']),(1,0))

    def test_family_copy_selects_only_its_dlc_and_revocation_stops_planning(self):
        apps = self.game20()
        apps[0][3].append((self.dlc401, 41, '-', ''))
        config = self.config('family.txt', apps, [], ['dlclist 20 40,41,42', 'ownsapp 42'])
        env = {'DM_FAKE_FAMILY': '1'}
        out = self.run_dm(config, 'start', 'login', 'appinfo:20', 'dlc:20', 'end', env=env)
        self.assertEqual(self.find(out, 'appinfo')['dlc'], [[40, 0], [41, 1]])
        self.assertEqual(self.find(out, 'dlc')['dlc'], [41])
        env['DM_FAKE_LOST'] = '1'
        out = self.run_dm(config, 'start', 'signin', 'appinfo:20', 'install:20:1', 'wait:20:5:10000', 'calls', 'end', env=env)
        self.assertEqual(self.find(out, 'appinfo')['rc'], -20)
        self.assertEqual(self.find(out, 'wait')['error'], 23)
        self.assertEqual(self.find(out, 'calls')['key'], 0)

    def test_family_install_update_verify_loss_and_uninstall(self):
        c = self.cdn(self.v1, self.v2, self.dlc401)
        env = {'DM_FAKE_FAMILY':'1'}
        for version,cmd in [(self.v1,'install:20:1'),(self.v2,'update:20')]:
            apps = self.game20(version)
            apps[0][3][1] = (self.dlc401,41,'-','')
            cfg = self.config('copy.txt',apps,[c.port])
            out = self.run_dm(cfg,'start','login',cmd,'wait:20:4:60000','end',env=env)
            self.assertEqual(self.find(out,'wait')['state'],DONE)
            self.assertEqual((self.game_dir()/'dlc/content.pak').read_bytes(),self.dlc)
        exe = self.game_dir() / 'game.exe'
        exe.write_bytes(b'broken')
        out = self.run_dm(cfg,'start','login','verify:20','wait:20:4:60000','end',env=env)
        self.assertEqual(exe.read_bytes(),self.exe_v2)
        save = self.work/'prospero'/'slot'
        save.write_bytes(b'save')
        env['DM_FAKE_LOST']='1'
        out = self.run_dm(cfg,'start','login','appinfo:20','end',env=env)
        self.assertEqual(self.find(out,'appinfo')['rc'],-20)
        self.assertEqual(exe.read_bytes(),self.exe_v2)
        out = self.run_dm(cfg,'start','uninstall:20','wait:20:4:60000','end',env=env)
        self.assertEqual(self.find(out,'wait')['state'],DONE)
        self.assertFalse(exe.exists())
        self.assertEqual(save.read_bytes(),b'save')

    def test_wave4_owned_dlc_list_includes_dlc_without_depots(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port], ['dlclist 20 40, 41,99,40,abc,30'])
        out = self.run_dm(cfg, 'start', 'dlc:20', 'login', 'dlc:20', 'dlc:999', 'calls', 'end')
        offline, online, unknown = self.find(out, 'dlc'), self.find(out, 'dlc', 1), self.find(out, 'dlc', 2)
        self.assertEqual((offline['rc'], offline['dlc']), (1, []))
        self.assertEqual((online['rc'], online['dlc']), (0, [40, 30]))    # owned only (catalog), duplicates and junk dropped
        self.assertNotEqual(unknown['rc'], 0)
        self.assertEqual(self.find(out, 'calls')['apptext'], 2)
        # ETS2 (2026-10-27): the library cache lists games, not DLC, and no longer syncs at start-up; a DLC
        # missing from it is checked against the account's packages (41), on a fresh sign-in as well.
        cfg = self.config('d.txt', self.game20(), [c.port], ['dlclist 20 40, 41,99,40,abc,30', 'ownsapp 41'])
        self.run_dm(cfg, 'start', 'login', 'end')
        out = self.run_dm(cfg, 'start', 'signin', 'dlc:20', 'end')
        self.assertEqual(self.find(out, 'signin')['from_disk'], 1)
        self.assertEqual(self.find(out, 'dlc')['dlc'], [40, 41, 30])
        texts = {'plain': '"appinfo"\n{\n"extended"\n{\n"listofdlc" "1,2,3"\n}\n}\n',
                 'common': '"appinfo" { "common" { "listofdlc" "7" } "extended" { "listofdlc" "8 , 7" } }',
                 'deep': '"appinfo" { "extended" { "x" { "listofdlc" "5" } } }',
                 'many': '"appinfo" { "extended" { "listofdlc" "%s" } }' % ','.join(str(i) for i in range(1, 12)),
                 'bad': '"appinfo" { "extended" { "listofdlc" "4,-5,6x,99999999999,7" } }',
                 'broken': '"appinfo" { "extended" { "listofdlc" "1"',
                 'none': '"appinfo" { "common" { "name" "x" } }'}
        for k, v in texts.items():
            (self.work / k).write_text(v)
        out = self.run_dm(cfg, *['parsedlc:%s' % (self.work / k) for k in texts], 'end')
        got = {k: (x['rc'], x['dlc']) for k, x in zip(texts, [x for x in out if x['cmd'] == 'parsedlc'])}
        self.assertEqual(got, {'plain': (0, [1, 2, 3]), 'common': (0, [7, 8]), 'deep': (0, []), 'many': (1, list(range(1, 9))),
                               'bad': (1, [4, 7]), 'broken': (-1, []), 'none': (0, [])})

    def test_wave4_pending_cloud_decision_is_dropped_when_the_game_moves(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port], ['cloud 4'])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'cloud:20:1', 'cloudwait:2:10000', 'move:20:16',
                          'wait:20:4:60000', 'cloudwait:4:10000', 'resolve:1:1', 'cloud:20:1', 'cloudwait:2:10000', 'calls', 'end')
        self.assertEqual(self.find(out, 'cloudwait')['state'], 2)
        dropped = self.find(out, 'cloudwait', 1)
        self.assertEqual((dropped['state'], dropped['failure']), (4, 9))           # STEAM_CLOUD_E_LOCAL_CHANGED: check again
        self.assertEqual(self.find(out, 'resolve')['errno'], errno.ENOENT)        # nothing left to apply to the old folder
        self.assertEqual(self.find(out, 'cloudwait', 2)['state'], 2)               # a new check works on the new folder
        self.assertEqual(self.find(out, 'calls')['cloud_apply'], 0)

    def test_refused_key_of_a_dlc_depot_is_skipped_with_a_note_and_remembered(self):
        """Console (Trine 2): Steam refused the key of one selected depot (EResult 15) and the whole install
        failed with "Steam odmówił dostępu". A non-base depot is skipped instead; the base install completes."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port], ['deny 401'])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'calls', 'check:20', 'sleep:500', 'app:20',
                          'update:20', 'wait:20:4:60000', 'calls', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error'], w['skipped']), (DONE, 0, 1))
        self.assertEqual((self.game_dir() / 'game.exe').read_bytes(), self.exe_v1)
        self.assertFalse((self.game_dir() / 'dlc').exists())
        self.assertEqual(c.chunk_requests(401), 0)
        skipped = (self.game_dir() / '.ps5steam/skipped.bin').read_bytes()
        self.assertEqual(skipped[:8], b'PS5SKIP1'); self.assertEqual(struct.unpack_from('<III', skipped, 8), (1, 1, 1001))
        self.assertEqual(struct.unpack_from('<I', skipped, 20)[0], 401)
        app = self.find(out, 'app')
        self.assertEqual((app['install_state'], app['update']), (INSTALLED_STATE, 1))   # DL_UPDATE_NONE: no endless "update available"
        first, again = self.find(out, 'calls'), self.find(out, 'calls', 1)
        self.assertEqual(first['key'], 2)
        self.assertEqual(again['key'], first['key'])                    # the same build never asks for the refused key again
        # A new build tries the refused depot once more (the licence may have been bought meanwhile).
        cfg2 = self.config('n.txt', [(20, 1003, 'Gra_20', [(self.v1, 0, '-', ''), (self.dlc401, 40, '-', '')])], [c.port], ['deny 401'])
        out = self.run_dm(cfg2, 'start', 'login', 'update:20', 'wait:20:4:60000', 'calls', 'end')
        self.assertEqual((self.find(out, 'wait')['state'], self.find(out, 'calls')['key']), (DONE, 1))
        self.assertEqual(struct.unpack_from('<I', (self.game_dir() / '.ps5steam/skipped.bin').read_bytes(), 16)[0], 1003)

    def test_refused_manifest_code_of_a_dlc_depot_is_skipped_like_a_refused_key(self):
        """Console (Marvel's Midnight Suns): Steam gave a depot's key but refused its manifest request code (EResult 15),
        and the whole install failed at the manifest. The code is asked before the plan: such a non-base depot is skipped."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port], ['codedeny 401'])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error'], w['skipped']), (DONE, 0, 1))
        self.assertEqual((self.game_dir() / 'game.exe').read_bytes(), self.exe_v1)
        self.assertEqual(c.chunk_requests(401), 0)

    def test_refused_base_depot_is_skipped_when_another_base_depot_is_keyed(self):
        """Console (DiRT Rally): keys of base depots 310561/310562 granted, 310563 refused (EResult 15) - the
        account's package leaves that depot out. The game installs without it, like the Steam client."""
        extra = Depot(self.crypt, 202, 2022, KEY201, [('bonus/extra.pak', payload(20 * 1024, 'bonus'))])
        c = self.cdn(self.v1, extra)
        apps = [(20, 1001, 'Gra_20', [(self.v1, 0, '-', ''), (extra, 0, '-', '')])]
        out = self.run_dm(self.config('c.txt', apps, [c.port], ['deny 202']), 'start', 'login', 'install:20:1', 'wait:20:4:60000',
                          'check:20', 'sleep:500', 'app:20', 'calls', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error'], w['skipped']), (DONE, 0, 1))
        self.assertEqual((self.game_dir() / 'game.exe').read_bytes(), self.exe_v1)
        self.assertFalse((self.game_dir() / 'bonus').exists())
        self.assertEqual(c.chunk_requests(202), 0)
        self.assertEqual(struct.unpack_from('<I', (self.game_dir() / '.ps5steam/skipped.bin').read_bytes(), 20)[0], 202)
        app = self.find(out, 'app')
        self.assertEqual((app['install_state'], app['update']), (INSTALLED_STATE, 1))   # no endless "update available"
        # Every base depot refused: still "not owned".
        shutil.rmtree(self.game_dir())
        out = self.run_dm(self.config('d.txt', apps, [c.port], ['deny 201', 'deny 202']), 'start', 'login', 'install:20:1', 'wait:20:5:30000', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (FAILED, ERR['NOT_OWNED']))
        self.assertFalse(self.game_dir().exists())

    def test_refused_key_of_an_installed_depot_fails_the_update_and_keeps_the_files(self):
        """Review: an update whose key for the installed base depot was refused counted that same depot as ownership
        proof, skipped it and install_begin deleted all of its files ("removed depot"). Now the update fails."""
        c = self.cdn(self.v1, self.v2, self.dlc401)
        self.run_dm(self.config('v1.txt', self.game20(self.v1), [c.port]), 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        self.assert_v1_files()
        out = self.run_dm(self.config('v2.txt', self.game20(self.v2), [c.port], ['deny 201']), 'start', 'login', 'update:20',
                          'wait:20:5:30000', 'app:20', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (FAILED, ERR['NOT_OWNED']))
        self.assert_v1_files()
        self.assertFalse((self.game_dir() / '.ps5steam/skipped.bin').exists())

    def test_depot_outside_the_owned_packages_is_dropped_before_the_key_request(self):
        other = Depot(self.crypt, 205, 2055, KEY201, [('edition/extra.pak', payload(20 * 1024, 'extra'))])
        c = self.cdn(self.v1, self.dlc401, other)
        apps = [(20, 1001, 'Gra_20', [(self.v1, 0, '-', ''), (self.dlc401, 40, '-', ''), (other, 0, '-', '', 21)])]
        # Package depot lists that cover the game (base depot 201 listed): 205 (another app's depot) is not licensed.
        out = self.run_dm(self.config('c.txt', apps, [c.port], ['owns 201']), 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'calls', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['skipped']), (DONE, 1))
        self.assertEqual(self.find(out, 'calls')['key'], 2)              # 201 and the owned DLC 401, never 205
        self.assertFalse((self.game_dir() / 'edition').exists())
        self.assertEqual(c.chunk_requests(205), 0)
        # Without package depot lists nothing is dropped: 205 is installed (its key is granted).
        shutil.rmtree(self.game_dir())
        out = self.run_dm(self.config('d.txt', apps, [c.port]), 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        self.assertEqual((self.find(out, 'wait')['state'], self.find(out, 'wait')['skipped']), (DONE, 0))
        self.assertEqual((self.game_dir() / 'edition/extra.pak').read_bytes(), other.files['edition/extra.pak'])

    # ---- console findings 2026-10-25 (ETS2): commit without re-hashing, verification progress, pause ----
    def test_commit_after_download_does_not_read_the_data_again(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'hashed', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        h = self.find(out, 'hashed')
        self.assertEqual((h['chunks'], h['runs']), (0, 2))       # two depots committed, no chunk read back (verified on download)
        self.assert_v1_files()

    def test_interleaved_small_files_install_without_rehashing(self):
        files = [(f"small/{i}.bin", payload(4096, f"small-{i}"), 2048) for i in range(40)]
        depot = Depot(self.crypt, 201, 1111, KEY201, files)
        c = self.cdn(depot)
        # Delay the first chunk of alternating files so ready results cross file boundaries.
        c.chunk_delays = {depot.refs[name][0][0]: 0.06 for name, *_ in files[::2]}
        cfg = self.config('small.txt', [(20, 1001, 'Small', [(depot, 0, '-', '')])], [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'hashed', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(self.find(out, 'hashed')['chunks'], 0)
        for name, data, _ in files:
            self.assertEqual((self.game_dir() / name).read_bytes(), data)

    def test_verification_progress_pause_within_a_second_and_resume_from_the_checkpoint(self):
        c = self.cdn(self.many); c.delay = 0.02
        cfg = self.config('c.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        n = self.many.chunk_count()
        one = {'DM_CONNECTIONS': '1'}
        self.run_dm(cfg, 'start', 'login', 'install:30:1', 'bytes:30:%d:60000' % (self.many.download // 2), 'pause:30', 'wait:30:2:20000', 'end', env=one)
        meta = self.game_dir(appid=30) / '.ps5steam'
        # Verified bits lost (as for chunks written without a SHA-1 check): the commit has to read them back.
        (meta / 'verified-301.bin').unlink()
        out = self.run_dm(cfg, 'start', 'login', 'slowread:40000', 'resume:30', 'phase:30:11:60000', 'pause:30', 'stoptime:30:2:5000',
                          'hashed', 'end')
        moving = self.find(out, 'phase')
        self.assertEqual(moving['rc'], 0, moving)
        self.assertGreater(moving['phase_total'], 0); self.assertLess(moving['phase_done'], moving['phase_total'])
        stop = self.find(out, 'stoptime')
        self.assertEqual(stop['rc'], 0); self.assertLess(stop['ms'], 1000)             # pause takes effect within ~1 s
        self.assertEqual(stop['stopping'], 2)                                          # the UI saw "Wstrzymywanie…"
        first = self.find(out, 'hashed')
        self.assertGreater(first['chunks'], 20); self.assertEqual(first['checkpoints'], 1)
        out = self.run_dm(cfg, 'start', 'login', 'slowread:60000', 'resume:30', 'wait:30:4:60000', 'hashed', 'end')
        w, info = self.find(out, 'wait'), self.find(out, 'waitinfo')
        self.assertEqual(w['state'], DONE)
        self.assertEqual((self.game_dir(appid=30) / 'big.bin').read_bytes(), self.big)
        self.assertTrue(info['phases'] & (1 << 11))                                    # "Weryfikacja" shown
        self.assertGreater(info['phase_total'][11], 0); self.assertEqual(info['phase_moved'][11], 1)
        self.assertEqual(info['phase_eta'][11], 1)                                     # speed and time left, not "nieznany"
        self.assertLess(self.find(out, 'hashed')['chunks'], first['chunks'])           # continued, not restarted
        self.assertLessEqual(c.chunk_requests(), n + 2)

    def test_eight_connection_pipeline_survives_errors_and_retries(self):
        a = self.cdn(self.many, self.v1, self.dlc401); a.corrupt_every = 7; a.close_every = 11
        b = self.cdn(self.many, self.v1, self.dlc401); b.busy_every = 9; b.close_every = 5
        apps = [(30, 7, 'Big', [(self.many, 0, '-', '')])] + self.game20()
        cfg = self.config('c.txt', apps, [a.port, b.port])
        env = {'DM_CONNECTIONS': '8', 'DM_PROCESSORS': '4'}
        out = self.run_dm(cfg, 'start', 'login', 'install:30:1', 'install:20:1', 'wait:30:4:120000', 'wait:20:4:120000', 'hashed', 'end', env=env)
        self.assertEqual((self.find(out, 'wait')['state'], self.find(out, 'wait', 1)['state']), (DONE, DONE))
        self.assertEqual((self.game_dir(appid=30) / 'big.bin').read_bytes(), self.big)
        self.assert_v1_files()
        total = a.chunk_requests() + b.chunk_requests()
        self.assertGreater(total, self.many.chunk_count() + self.v1.chunk_count() + self.dlc401.chunk_count())   # retries happened
        self.assertEqual(self.find(out, 'hashed')['chunks'], 0)

    def test_unowned_dlc_is_skipped_and_refused_key_fails_with_licence_hint(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(dlc_owned=False), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertFalse((self.game_dir() / 'dlc').exists())
        self.assertEqual(c.chunk_requests(401), 0)
        shutil.rmtree(self.game_dir())
        cfg = self.config('d.txt', self.game20(), [c.port], ['deny 201'])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:5:30000', 'resume:20', 'wait:20:5:30000', 'calls', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error'], w['hint']), (FAILED, ERR['NOT_OWNED'], 7))
        self.assertEqual(self.find(out, 'resume')['rc'], 0)              # "Ponów" re-queues a failed entry
        self.assertEqual(self.find(out, 'calls')['key'], 2)
        self.assertFalse(self.game_dir().exists())                      # no stub folder after a refusal

    def test_offline_install_waits_for_sign_in(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'install:20:1', 'wait:20:3:3000', 'login', 'wait:20:4:60000', 'end')
        first = self.find(out, 'wait')
        self.assertEqual((first['state'], first['error'], first['hint']), (WAITING, ERR['OFFLINE'], 1))
        self.assertEqual(self.find(out, 'wait', 1)['state'], DONE)
        self.assert_v1_files()

    def test_crash_mid_download_resumes_from_the_journal(self):
        c = self.cdn(self.many); c.delay = 0.05
        cfg = self.config('c.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        n = self.many.chunk_count()
        # One connection at 50 ms per chunk: 60 % takes ~3 s, so the 2 s journal flush (INSTALL_FLUSH_MS) has run.
        out = self.run_dm(cfg, 'start', 'login', 'install:30:1', 'bytes:30:%d:60000' % (self.many.download * 3 // 5), 'crash', check_end=False,
                          env={'DM_CONNECTIONS': '1'})
        self.assertEqual(self.find(out, 'bytes')['rc'], 0)
        first = c.chunk_requests()
        self.assertLess(first, n)
        c.delay = 0
        out = self.run_dm(cfg, 'start', 'status', 'login', 'wait:30:4:60000', 'end')
        self.assertIn([(e['appid'], e['state']) for e in self.find(out, 'status')['entries']], [[(30, QUEUED)], [(30, WAITING)]])
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual((self.game_dir(appid=30) / 'big.bin').read_bytes(), self.big)
        second = c.chunk_requests() - first
        self.assertGreaterEqual(first + second, n)
        self.assertLessEqual(second, n - 30, 'journal flushed at least every 2 s must be reused')
        # Keep-alive: one connection per fetcher (1, then up to DOWNLOAD_CONNECTIONS = 16) plus the manifest connection, per run.
        self.assertLessEqual(c.server.connections, (1 + 1) + (16 + 1))

    def test_pause_resume_and_persistence_across_restart(self):
        # 16 fetchers (DOWNLOAD_CONNECTIONS): a slower server keeps the pause ahead of the last chunk on a loaded host.
        c = self.cdn(self.many); c.delay = 0.06
        cfg = self.config('c.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:30:1', 'bytes:30:%d:60000' % (self.many.download // 3), 'pause:30',
                          'wait:30:2:20000', 'end')
        w = self.find(out, 'wait'); self.assertEqual(w['state'], PAUSED)
        paused_at = c.chunk_requests()
        c.delay = 0
        out = self.run_dm(cfg, 'start', 'status', 'login', 'sleep:500', 'status', 'resume:30', 'wait:30:4:60000', 'end')
        self.assertEqual([(e['appid'], e['state'], e['name']) for e in self.find(out, 'status')['entries']], [(30, PAUSED, 'Gra_testowa ąę')])
        self.assertEqual(self.find(out, 'status', 1)['entries'][0]['state'], PAUSED)  # stays paused after restart
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual((self.game_dir(appid=30) / 'big.bin').read_bytes(), self.big)
        # Pause flushes the journal: only missing chunks (+ in-flight ones: 17 fetch and 9 output buffers) are fetched again.
        self.assertLessEqual(c.chunk_requests(), self.many.chunk_count() + 26)

    def test_cancel_fresh_install_removes_staging_and_folder(self):
        c = self.cdn(self.many); c.delay = 0.03
        cfg = self.config('c.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:30:1', 'bytes:30:20000:60000', 'cancel:30', 'wait:30:6:20000', 'sleep:300',
                          'app:30', 'clear', 'status', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], CANCELLED)
        self.assertFalse(self.game_dir(appid=30).exists())
        self.assertEqual(self.find(out, 'app')['install_state'], 0)
        self.assertEqual(self.find(out, 'clear')['rc'], 1); self.assertEqual(self.find(out, 'status')['count'], 0)

    def test_cancel_of_a_paused_install_after_restart_cleans_up(self):
        c = self.cdn(self.many); c.delay = 0.03
        cfg = self.config('c.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        self.run_dm(cfg, 'start', 'login', 'install:30:1', 'bytes:30:20000:60000', 'pause:30', 'wait:30:2:20000', 'end')
        self.assertTrue((self.game_dir(appid=30) / '.ps5steam').is_dir())
        out = self.run_dm(cfg, 'start', 'cancel:30', 'sleep:500', 'status', 'app:30', 'clear', 'end')
        self.assertEqual(self.find(out, 'status')['entries'][0]['state'], CANCELLED)
        self.assertFalse(self.game_dir(appid=30).exists())
        self.assertEqual(self.find(out, 'app')['install_state'], 0)
        self.assertEqual(self.find(out, 'clear')['rc'], 1)

    def test_update_reuses_unchanged_data_and_cancelled_update_keeps_old_version(self):
        c = self.cdn(self.v1, self.v2, self.dlc401)
        cfg1 = self.config('v1.txt', self.game20(self.v1), [c.port])
        cfg2 = self.config('v2.txt', self.game20(self.v2), [c.port])
        self.run_dm(cfg1, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        self.assert_v1_files()
        c.reset(); c.delay = 0.3
        out = self.run_dm(cfg1, 'start', 'login', 'config:%s' % cfg2, 'check:20', 'sleep:1500', 'app:20', 'update:20', 'bytes:20:1:30000',
                          'cancel:20', 'wait:20:6:30000', 'sleep:300', 'app:20', 'end')
        self.assertEqual(self.find(out, 'app')['update'], 2)       # update available
        self.assertEqual(self.find(out, 'wait')['state'], CANCELLED)
        self.assert_v1_files()
        rec_state = self.find(out, 'app', 1)['install_state']; self.assertEqual(rec_state, INSTALLED_STATE)
        c.reset(); c.delay = 0
        out = self.run_dm(cfg2, 'start', 'login', 'update:20', 'wait:20:4:60000', 'app:20', 'calls', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        g = self.game_dir()
        self.assertEqual((g / 'game.exe').read_bytes(), self.exe_v2)
        self.assertEqual((g / 'data/level1.bin').read_bytes(), self.level1)
        self.assertEqual((g / 'data/level2.bin').read_bytes(), self.level2)
        self.assertFalse((g / 'data/empty.txt').exists())
        self.assertEqual((g / 'dlc/content.pak').read_bytes(), self.dlc)
        # Only the changed exe chunk and level2's chunks were downloaded; DLC depot untouched.
        changed = len(self.v2.refs['data/level2.bin']) + 1
        self.assertEqual(c.chunk_requests(201), changed)
        self.assertEqual(c.chunk_requests(401), 0)
        app = self.find(out, 'app'); self.assertEqual((app['build'], app['update']), (1002, 1))
        self.assertGreaterEqual(self.find(out, 'calls')['prepare'], 1)

    def test_verify_detects_corruption_and_repairs_only_damaged_chunks(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        exe = self.game_dir() / 'game.exe'
        data = bytearray(exe.read_bytes()); data[60000] ^= 0xFF; exe.write_bytes(bytes(data))
        c.reset()
        out = self.run_dm(cfg, 'start', 'verify:20', 'wait:20:3:20000', 'app:20', 'login', 'wait:20:4:60000', 'app:20', 'verify:20', 'wait:20:4:60000', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (WAITING, ERR['OFFLINE']))     # damage found, repair needs the account
        self.assertEqual(self.find(out, 'app')['install_state'], 6)              # BROKEN until repaired
        self.assertEqual(self.find(out, 'wait', 1)['state'], DONE)
        self.assertEqual(self.find(out, 'app', 1)['install_state'], INSTALLED_STATE)
        self.assert_v1_files()
        self.assertEqual(c.chunk_requests(), 1)
        self.assertEqual(self.find(out, 'wait', 2)['state'], DONE)

    def test_uninstall_and_move_between_targets(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'targets', 'move:20:16', 'wait:20:4:60000', 'app:20',
                          'uninstalln:20', 'status', 'wait:20:4:60000', 'app:20', 'move:20:1', 'end')
        self.assertIn({'id': USB0, 'status': 0}, self.find(out, 'targets')['list'])
        self.assertEqual(self.find(out, 'wait', 1)['op'], MOVE)
        moved = self.find(out, 'app'); self.assertEqual((moved['install_state'], moved['target']), (INSTALLED_STATE, USB0))
        self.assertEqual(self.find(out, 'app', 1)['install_state'], 0)
        self.assertFalse(self.game_dir('mnt/usb0').exists()); self.assertFalse(self.game_dir().exists())
        self.assertEqual(self.find(out, 'move', 1)['errno'], errno.ENOENT)  # not installed
        # 2026-12-12: the queued uninstall carries the game's title (Pobieranie showed "Untitled").
        self.assertIn('Named game', [e['name'] for e in self.find(out, 'status')['entries'] if e['op'] == UNINSTALL])

    def test_console_openat_einval_keeps_installs_listed_and_downloads_working(self):
        """1.4.3 console: _openat returned EINVAL, every target turned NOT_WRITABLE (storage.target 23/121 error 22), the
        installed games vanished and downloads failed. With openat (and the O_DIRECTORY open of a mount) refused the path
        fallback keeps /data and USB READY: install, list after a restart, move between drives."""
        fault = {'DM_TEST_OPENAT_ERRNO': str(errno.EINVAL)}
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'targets', 'install:20:1', 'wait:20:4:60000', 'app:20', 'end', env=fault)
        listed = self.find(out, 'targets')['list']
        self.assertIn({'id': INTERNAL, 'status': 0}, listed); self.assertIn({'id': USB0, 'status': 0}, listed)
        self.assertEqual(self.find(out, 'install')['rc'], 0)
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assert_v1_files()
        both = {**fault, 'DM_TEST_OPENDIR_ERRNO': str(errno.EINVAL)}
        out = self.run_dm(cfg, 'start', 'app:20', f'move:20:{USB0}', 'wait:20:4:60000', 'app:20', 'end', env=both)
        self.assertEqual((self.find(out, 'app')['install_state'], self.find(out, 'app')['target']), (INSTALLED_STATE, INTERNAL))
        self.assertEqual((self.find(out, 'app', 1)['install_state'], self.find(out, 'app', 1)['target']), (INSTALLED_STATE, USB0))
        self.assertEqual((self.game_dir('mnt/usb0') / 'game.exe').read_bytes(), self.exe_v1)

    def test_install_waiting_for_its_drive_is_retried_when_requested_again(self):
        """1.4.3 console: an install waiting for a drive the probe refused (DL_ERR_STORAGE) answered a new request with
        "another operation is running". The same request again is a retry now; another target or operation stays EEXIST.
        The retry delay is long (60 s) and the drive turns writable in the same process: the install has to finish well
        before the original retry deadline and before the idle hot-plug refresh (10 s) would wake it."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        usb = self.work / 'mnt' / 'usb0'
        usb.chmod(0o555)
        try:
            out = self.run_dm(cfg, 'start', 'login', 'install:20:16', 'wait:20:3:30000', 'chmod:755:mnt/usb0', 'install:20:16',
                              'install:20:1', 'wait:20:4:6000', 'app:20', 'end', retry=60000)
        finally:
            usb.chmod(0o755)
        w = self.find(out, 'wait'); self.assertEqual((w['state'], w['error']), (WAITING, ERR['STORAGE']))
        self.assertGreaterEqual(w['retry'], 30)   # the original deadline is far away
        self.assertEqual(self.find(out, 'install', 1)['rc'], 0)
        self.assertEqual(self.find(out, 'install', 2)['errno'], errno.EEXIST)
        self.assertEqual([x for x in out if x['cmd'] == 'wait'][-1]['state'], DONE)
        self.assertEqual((self.find(out, 'app')['install_state'], self.find(out, 'app')['target']), (INSTALLED_STATE, USB0))

    def test_install_on_a_not_writable_drive_never_replaces_the_verified_one(self):
        """Codex review of 1.4.3: the same game on /data (READY) and on a USB drive whose write probe fails (NOT_WRITABLE,
        listed through the read checks): details and launch (download_app_state) keep the /data copy, the USB duplicate is
        not in the install table; with only the USB copy the game stays listed there."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:16', 'wait:20:4:60000', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        app = self.work / 'mnt' / 'usb0' / 'ps5pcgamelauncher'
        app.chmod(0o555)
        try:
            out = self.run_dm(cfg, 'start', 'targets', 'app:20', 'table', 'end')
            self.assertIn({'id': USB0, 'status': 2}, self.find(out, 'targets')['list'])
            self.assertEqual((self.find(out, 'app')['install_state'], self.find(out, 'app')['target']), (INSTALLED_STATE, USB0))
            shutil.copytree(self.game_dir('mnt/usb0'), self.game_dir('data'), symlinks=True)
            out = self.run_dm(cfg, 'start', 'app:20', 'table', 'end')
            self.assertEqual((self.find(out, 'app')['install_state'], self.find(out, 'app')['target']), (INSTALLED_STATE, INTERNAL))
            self.assertEqual([(e[0], e[1]) for e in self.find(out, 'table')['entries'] if e[0] == 20], [(20, INTERNAL)])
        finally:
            app.chmod(0o755)

    def test_waiting_move_is_retried_only_for_the_same_destination(self):
        """Codex review of 1.4.3: a move waiting for its destination must not be woken by a move to another drive (the worker
        keeps the queued dest_id): EEXIST, the entry keeps waiting; the identical move is the retry."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        (self.work / 'mnt' / 'usb1').mkdir()
        usb = self.work / 'mnt' / 'usb0'
        usb.chmod(0o555)
        try:
            out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'move:20:16', 'wait:20:3:30000',
                              'move:20:17', 'status', 'chmod:755:mnt/usb0', 'move:20:16', 'wait:20:4:6000', 'app:20', 'end', retry=60000)
        finally:
            usb.chmod(0o755)
        self.assertEqual(self.find(out, 'wait', 1)['error'], ERR['STORAGE'])
        moves = [(x['rc'], x['errno']) for x in out if x['cmd'] == 'move']
        self.assertEqual(moves, [(0, 0), (-1, errno.EEXIST), (0, 0)])
        mv = [e for e in self.find(out, 'status')['entries'] if e['op'] == MOVE]
        self.assertEqual([(e['state'], e['error']) for e in mv], [(WAITING, ERR['STORAGE'])])
        self.assertEqual([x for x in out if x['cmd'] == 'wait'][-1]['state'], DONE)
        self.assertEqual((self.find(out, 'app')['install_state'], self.find(out, 'app')['target']), (INSTALLED_STATE, USB0))
        self.assertFalse(self.game_dir('mnt/usb1').exists())

    def test_waiting_uninstall_is_retried_only_with_the_same_data_choice(self):
        """Codex review of 1.4.3: an uninstall "Usuń grę i dane" (purge) waiting for its drive must not be woken by a plain
        uninstall that keeps the saves (and the other way round): EEXIST; the identical request is the retry."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        app = self.work / 'mnt' / 'usb0' / 'ps5pcgamelauncher'
        for first, second, purged in (('uninstallp:20', 'uninstall:20', 1), ('uninstall:20', 'uninstallp:20', 0)):
            with self.subTest(first=first):
                out = self.run_dm(cfg, 'start', 'login', 'install:20:16', 'wait:20:4:60000', 'end')
                self.assertEqual(self.find(out, 'wait')['state'], DONE)
                app.chmod(0o555)
                try:
                    out = self.run_dm(cfg, 'start', 'login', first, 'wait:20:3:30000', second, 'chmod:755:mnt/usb0/ps5pcgamelauncher',
                                      first, f'wait:20:{DONE}:6000', 'purgecalls', 'app:20', 'end', retry=60000)
                finally:
                    app.chmod(0o755)
                w = self.find(out, 'wait'); self.assertEqual((w['state'], w['error']), (WAITING, ERR['STORAGE']))
                name = first.split(':')[0]; other = second.split(':')[0]
                self.assertEqual(self.find(out, other)['errno'], errno.EEXIST)
                self.assertEqual(self.find(out, name, 1)['rc'], 0)
                self.assertEqual([x for x in out if x['cmd'] == 'wait'][-1]['state'], DONE)
                self.assertEqual(self.find(out, 'purgecalls')['calls'], purged)
                self.assertEqual(self.find(out, 'app')['install_state'], 0)
                self.assertFalse(self.game_dir('mnt/usb0').exists())

    def test_extended_storage_install_move_uninstall_and_reserve(self):
        """docs/EXTENDED_STORAGE.md: /mnt/ext1 (M.2, id 33) and /mnt/ext0 (id 32) are ordinary install targets - install,
        move to USB and back, uninstall - and their reserve (STORAGE_EXT_RESERVE on the console) counts in the space check."""
        (self.work / 'mnt' / 'ext1').mkdir(); (self.work / 'mnt' / 'ext0').mkdir()
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'targets', f'install:20:{M2}', 'wait:20:4:60000', 'app:20', 'end')
        listed = self.find(out, 'targets')['list']
        self.assertIn({'id': M2, 'status': 0}, listed); self.assertIn({'id': EXT0, 'status': 0}, listed)
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual((self.find(out, 'app')['install_state'], self.find(out, 'app')['target']), (INSTALLED_STATE, M2))
        self.assert_v1_files('mnt/ext1')
        out = self.run_dm(cfg, 'start', f'move:20:{USB0}', 'wait:20:4:60000', 'app:20', f'move:20:{EXT0}', 'wait:20:4:60000', 'app:20', 'end')
        self.assertEqual(self.find(out, 'app')['target'], USB0); self.assertEqual(self.find(out, 'app', 1)['target'], EXT0)
        exe = self.game_dir('mnt/ext0') / 'game.exe'; self.assertEqual(exe.read_bytes(), self.exe_v1)
        self.assertFalse(self.game_dir('mnt/ext1').exists()); self.assertFalse(self.game_dir('mnt/usb0').exists())
        # A reserve larger than the drive: a move to the M.2 pauses with "no space", the game stays where it is.
        out = self.run_dm(cfg, 'start', 'extreserve:100000000', f'move:20:{M2}', 'wait:20:2:30000', 'app:20', 'extreserve:0', 'end')
        w = self.find(out, 'wait'); self.assertEqual((w['state'], w['error']), (PAUSED, ERR['SPACE']))
        self.assertEqual(exe.read_bytes(), self.exe_v1); self.assertEqual(self.find(out, 'app')['target'], EXT0)
        out = self.run_dm(cfg, 'start', 'cancel:20', 'uninstalln:20', 'wait:20:4:60000', 'app:20', 'end')
        self.assertEqual(self.find(out, 'app')['install_state'], 0)
        self.assertFalse(self.game_dir('mnt/ext0').exists()); self.assertFalse(self.game_dir('mnt/ext1').exists())

    def test_move_off_a_full_drive_works_and_a_full_destination_reports_no_space(self):
        """Review: a game on a FULL /data could not be moved to USB (probe_target and install_move_ex wanted READY), and
        a destination that turned FULL retried forever as DL_ERR_STORAGE. The write probe is forced to ENOSPC here."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        full_data = {'DM_TEST_FULL_MOUNT': str(self.work / 'data')}
        out = self.run_dm(cfg, 'start', 'move:20:16', 'wait:20:4:60000', 'app:20', 'end', env=full_data)
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        moved = self.find(out, 'app'); self.assertEqual((moved['install_state'], moved['target']), (INSTALLED_STATE, USB0))
        self.assertFalse(self.game_dir().exists())
        exe = self.game_dir('mnt/usb0') / 'game.exe'
        self.assertEqual(exe.read_bytes(), self.exe_v1)
        out = self.run_dm(cfg, 'start', 'move:20:1', 'wait:20:2:30000', 'end', env=full_data)
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (PAUSED, ERR['SPACE']))
        self.assertEqual(exe.read_bytes(), self.exe_v1)

    def test_cdn_failover_retry_after_and_network_loss_backoff(self):
        bad = self.cdn(); bad.status_all = (503, ['Retry-After: 30'])
        good = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [bad.port, good.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertLessEqual(bad.chunk_requests() + bad.manifest_requests(), 2)   # Retry-After keeps it out of rotation
        self.assert_v1_files()
        shutil.rmtree(self.game_dir())
        # Network loss: the only server drops the first 40 connections -> WAITING, backoff, then done.
        flaky = self.cdn(self.v1, self.dlc401); flaky.fail_requests = 20
        cfg = self.config('d.txt', self.game20(), [flaky.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:3:60000', 'wait:20:4:120000', 'end')
        self.assertEqual(self.find(out, 'wait')['error'], ERR['NETWORK'])
        self.assertGreater(self.find(out, 'wait')['retry'], 0)
        self.assertEqual(self.find(out, 'wait', 1)['state'], DONE)
        self.assert_v1_files()

    def test_manifest_request_code_is_refreshed_when_refused(self):
        c = self.cdn(self.v1, self.dlc401, require_code_from=5001)
        cfg = self.config('c.txt', self.game20(), [c.port], ['code 5000'])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'calls', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(self.find(out, 'calls')['code'], 4)   # before the plan 5000 (201), 5001 (401); refused 5002, then 5003

    def test_no_space_pauses_with_hint(self):
        huge = Depot.__new__(Depot)
        body = b(1, mapping('huge.bin', 1 << 44, (), 0, None, hashlib.sha1(b'').digest()))
        huge.depot, huge.gid, huge.key, huge.bodies, huge.size, huge.download = 302, 6666, KEY201, {}, 1 << 44, 0
        huge.manifest = zipped(sections(body, metadata(body, depot=302, gid=6666, original=1 << 44, compressed=0)))
        c = self.cdn(huge, self.many)
        cfg = self.config('c.txt', [(30, 7, 'Huge', [(huge, 0, '-', '')])], [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:30:1', 'wait:30:2:30000', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error'], w['hint']), (PAUSED, ERR['SPACE'], 4))
        # ENOSPC while writing chunks (injected): paused, resumable.
        cfg = self.config('d.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        shutil.rmtree(self.game_dir(appid=30), ignore_errors=True)
        out = self.run_dm(cfg, 'start', 'login', 'cancel:30', 'clear', 'fault:%d:10:%d' % (FAULT_WRITE, errno.ENOSPC), 'install:30:1', 'wait:30:2:60000',
                          'fault:0:0:0', 'resume:30', 'wait:30:4:60000', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (PAUSED, ERR['SPACE']))
        self.assertEqual(self.find(out, 'wait', 1)['state'], DONE)
        self.assertEqual((self.game_dir(appid=30) / 'big.bin').read_bytes(), self.big)

    def test_games_of_other_providers_are_refused_until_their_installer_exists(self):
        # Item 65: provider in the top 4 bits of the game id (src/game_id.h); Steam's depot pipeline never sees them.
        c = self.cdn(self.v1)
        cfg = self.config('c.txt', self.game20(), [c.port])
        epic = (1 << 28) | 20
        out = self.run_dm(cfg, 'start', f'install:{epic}:1', f'update:{epic}', 'install:20:1', 'status', 'end')
        self.assertEqual([x['errno'] for x in out if x['cmd'] == 'install'], [errno.ENOTSUP, 0])
        self.assertEqual(self.find(out, 'update')['errno'], errno.ENOTSUP)
        self.assertEqual([e['appid'] for e in self.find(out, 'status')['entries']], [20])

    def test_local_games_are_never_queued(self):
        # docs/LOCAL_GAMES.md: a local game runs in place; every queue operation is refused (ENOTSUP), nothing is touched.
        c = self.cdn(self.v1)
        cfg = self.config('c.txt', self.game20(), [c.port])
        local = (3 << 28) | 20
        out = self.run_dm(cfg, 'start', f'install:{local}:1', f'update:{local}', f'verify:{local}', f'uninstall:{local}', f'move:{local}:16',
                          'status', 'end')
        for cmd in ('install', 'update', 'verify', 'uninstall', 'move'):
            self.assertEqual(self.find(out, cmd)['errno'], errno.ENOTSUP, cmd)
        self.assertEqual(self.find(out, 'status')['entries'], [])

    # ---- local games, stage 2 (docs/LOCAL_GAMES.md section 11): copy / move / delete only on the player's action ----
    LOCAL_ID = (3 << 28) | 77
    L_COPY, L_MOVE, L_DELETE = 6, 7, 8

    def local_tree(self, root):
        files = {'Game.exe': os.urandom(300 * 1024), 'data/level.pak': os.urandom(2 * 1024 * 1024 + 17), 'data/empty.txt': b'',
                 'deep/a/b/c/d/e/f/g/x.bin': b'deep', 'saves/readme.txt': 'zażółć'.encode()}
        for name, data in files.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True); (root / name).write_bytes(data)
        return files

    def tree_of(self, root):
        return {str(p.relative_to(root)): p.read_bytes() for p in sorted(root.rglob('*')) if p.is_file()}

    def local_run(self, src, kind, *cmds, extra_env=None, target=None):
        cfg = self.config('c.txt', self.game20(), [])  # local file jobs need no CDN
        target = target or (1 if kind == 0 else 16)
        env = {'DM_LOCAL': '%d:%s:%d:%d' % (self.LOCAL_ID, src, target, kind), 'DM_LOCAL_DIR': str(self.work / 'state' / 'local')}
        env.update(extra_env or {})
        return self.run_dm(cfg, 'localon', 'start', *cmds, 'localcalls', 'status', 'end', env=env, timeout=20000)

    def test_local_copy_to_console_verifies_and_keeps_source(self):
        src = self.work / 'mnt' / 'usb0' / 'Games' / 'Foo'; files = self.local_tree(src)
        out = self.local_run(src, 1, f'local:{self.LOCAL_ID}:{self.L_COPY}:1', f'wait:{self.LOCAL_ID}:{DONE}:30000')
        w = self.find(out, 'wait'); self.assertEqual((w['state'], w['error'], w['op']), (DONE, 0, self.L_COPY))
        info = self.find(out, 'waitinfo'); self.assertEqual(info['phase_total'][10], sum(len(v) for v in files.values()))
        dest = self.work / 'state' / 'local' / 'Foo'
        self.assertEqual(self.tree_of(dest), files)
        self.assertEqual(self.tree_of(src), files)                       # the source is only read
        calls = self.find(out, 'localcalls'); self.assertEqual((calls['placed'], calls['moved']), (1, 0))
        self.assertTrue(calls['dir'].endswith('/state/local/Foo')); self.assertGreaterEqual(calls['rescan'], 1)
        self.assertEqual([p.name for p in (self.work / 'state' / 'local').iterdir()], ['Foo'])   # no staging left
        # never persisted: a restart finds no local entry in downloads.bin
        c = self.cdn(self.v1); cfg = self.config('c2.txt', self.game20(), [c.port])
        again = self.run_dm(cfg, 'start', 'status', 'end')
        self.assertEqual(self.find(again, 'status')['entries'], [])

    def test_local_move_to_usb_removes_source_after_verified_copy(self):
        src = self.work / 'state' / 'local' / 'Bar'; files = self.local_tree(src)
        out = self.local_run(src, 0, f'local:{self.LOCAL_ID}:{self.L_MOVE}:16', f'wait:{self.LOCAL_ID}:{DONE}:30000')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(self.tree_of(self.work / 'mnt' / 'usb0' / 'Games' / 'Bar'), files)   # Games created on the drive
        self.assertFalse(src.exists())
        self.assertEqual([p.name for p in (self.work / 'state' / 'local').iterdir()], [])        # no trash left
        calls = self.find(out, 'localcalls'); self.assertEqual((calls['placed'], calls['moved']), (1, 1))

    @staticmethod
    def alias_ini(root):
        win = ("Z:" + str(root).replace("/", "\\")).encode()
        return (b"; player\r\n[Alias]\r\nHD0:=" + win + b"\r\nCD1:=" + win + b"\\Data\\\r\nCD2:=" +
                win + b"\\CD2\\;G:\\CD2\\\r\n[Options]\r\nHD0:=keep")

    def move_aliases(self, src, kind, dest, skips):
        out = self.local_run(src, kind, f'local:{self.LOCAL_ID}:{self.L_MOVE}:{1 if kind else 16}',
                             f'wait:{self.LOCAL_ID}:{DONE}:30000')
        self.assertEqual(self.find(out, 'wait')['state'], DONE, out)
        self.assertEqual(self.find(out, 'localcalls')['alias_skips'], skips)
        self.assertFalse(src.exists())
        self.assertFalse((dest / '.ps5pcgl-offline-ini').exists())
        return (dest / 'icewind2.ini').read_bytes()

    def test_offline_move_updates_aliases_twice_preserving_crlf(self):
        from tests.make_test_inno import make_installer
        setup = self.work / 'mnt/usb0/gameinstall/setup_fixture.exe'
        make_installer(setup, [('{app}/goggame-1207658891.info', b'{}'), ('{app}/IWD2.exe', b'game'),
                               ('{app}/icewind2.ini', self.alias_ini('/original'))])
        job = (0xf << 28) + 1
        out = self.run_dm(self.config('offline.txt', [], []), 'localon', 'start', 'offline:1', f'wait:{job}:{DONE}:30000',
                          'end', env={'DM_TEST_OFFLINE_USB': '1'})
        self.assertEqual(self.find(out, 'wait')['state'], DONE, out)
        src = self.work / 'data/ps5pcgamelauncher/games' / setup.stem
        usb = self.work / 'mnt/usb0/Games' / setup.stem
        local = self.work / 'state/local' / setup.stem
        local.parent.mkdir(exist_ok=True)  # local_library_create prepares the internal trash parent
        self.assertEqual((src / 'icewind2.ini').read_bytes(), self.alias_ini(src))
        self.assertEqual(self.move_aliases(src, 0, usb, 0), self.alias_ini(usb))
        self.assertEqual(self.move_aliases(usb, 1, local, 0), self.alias_ini(local))

    def test_offline_copy_updates_only_matching_destination_aliases(self):
        for case in ('original', 'edited'):
            with self.subTest(case=case):
                src = self.work / 'state/local' / case
                dest = self.work / 'mnt/usb0/Games' / case
                src.mkdir(parents=True)
                (src / 'goggame-1207658891.info').write_bytes(b'{}')
                (src / 'IWD2.exe').write_bytes(b'game')
                (src / '.ps5pcgl-offline').write_bytes(b'PCGL-INNO\nFixture')
                ini = self.alias_ini(src)
                if case == 'edited': ini = ini.replace(b';G:', b';H:')
                (src / 'icewind2.ini').write_bytes(ini)
                out = self.local_run(src, 0, f'local:{self.LOCAL_ID}:{self.L_COPY}:16', f'wait:{self.LOCAL_ID}:{DONE}:30000')
                self.assertEqual(self.find(out, 'wait')['state'], DONE, out)
                self.assertEqual(self.find(out, 'localcalls')['alias_skips'], int(case == 'edited'))
                self.assertEqual((src / 'icewind2.ini').read_bytes(), ini)
                self.assertEqual((dest / 'icewind2.ini').read_bytes(), ini if case == 'edited' else self.alias_ini(dest))
                self.assertFalse((dest / '.ps5pcgl-offline-ini').exists())

    def test_local_move_leaves_unmarked_or_changed_aliases_intact(self):
        for case in ('unmarked', 'bad-marker', 'hd0', 'cd1', 'cd2', 'missing', 'duplicate', 'oversize'):
            with self.subTest(case=case):
                src = self.work / 'state/local' / case
                dest = self.work / 'mnt/usb0/Games' / case
                src.mkdir(parents=True)
                (src / 'goggame-1207658891.info').write_bytes(b'{}')
                (src / 'IWD2.exe').write_bytes(b'game')
                if case != 'unmarked':
                    (src / '.ps5pcgl-offline').write_bytes(b'bad' if case == 'bad-marker' else b'PCGL-INNO\nFixture')
                ini = self.alias_ini(src)
                if case == 'hd0': ini = ini.replace(b'HD0:=Z:', b'HD0:=Y:')
                if case == 'cd1': ini = ini.replace(b'\\Data\\', b'\\data\\')
                if case == 'cd2': ini = ini.replace(b';G:', b';H:')
                if case == 'missing': ini = ini.replace(b'CD1:=', b';CD1:=')
                if case == 'duplicate': ini += b'\r\n[Alias]\r\n' + ini.splitlines()[2]
                if case == 'oversize': ini = ini.ljust(65537, b' ')
                (src / 'icewind2.ini').write_bytes(ini)
                self.assertEqual(self.move_aliases(src, 0, dest, 1), ini)

    def test_local_move_to_and_from_extended_storage(self):
        """Extended storage (docs/EXTENDED_STORAGE.md): <mount>/Games of /mnt/ext1 (M.2) is a local-games root like a USB
        drive's - a move from USB lands there, a copy from there to the console verifies and keeps the source."""
        (self.work / 'mnt' / 'ext1').mkdir()
        src = self.work / 'mnt' / 'usb0' / 'Games' / 'Baz'; files = self.local_tree(src)
        out = self.local_run(src, 1, f'local:{self.LOCAL_ID}:{self.L_MOVE}:{M2}', f'wait:{self.LOCAL_ID}:{DONE}:30000')
        self.assertEqual(self.find(out, 'wait')['state'], DONE, out)
        dest = self.work / 'mnt' / 'ext1' / 'Games' / 'Baz'
        self.assertEqual(self.tree_of(dest), files); self.assertFalse(src.exists())
        out = self.local_run(dest, 1, f'local:{self.LOCAL_ID}:{self.L_COPY}:1', f'wait:{self.LOCAL_ID}:{DONE}:30000', target=M2)
        self.assertEqual(self.find(out, 'wait')['state'], DONE, out)
        self.assertEqual(self.tree_of(self.work / 'state' / 'local' / 'Baz'), files); self.assertEqual(self.tree_of(dest), files)
        # Delete on extended storage: inside a recognised root, so allowed.
        out = self.local_run(dest, 1, f'local:{self.LOCAL_ID}:{self.L_DELETE}', f'wait:{self.LOCAL_ID}:{DONE}:30000', target=M2)
        self.assertEqual(self.find(out, 'wait')['state'], DONE, out); self.assertFalse(dest.exists())

    def test_local_staging_and_trash_only_in_the_launcher_folder(self):
        """1.4.2 review: staging and trash lived in the drive's shared <mount>/Games and the cleanup removed anything with
        our prefix there. Now both live in <mount>/ps5pcgamelauncher (the private local folder on /data) and the cleanup
        removes only names we make, only there: look-alike folders in Games stay."""
        (self.work / 'mnt' / 'ext1' / 'Games').mkdir(parents=True)
        tag = '%08x' % self.LOCAL_ID
        foreign = [self.work / 'mnt' / 'ext1' / 'Games' / ('.ps5pcgl-copy-' + tag), self.work / 'mnt' / 'ext1' / 'Games' / ('.ps5pcgl-trash-' + tag)]
        for f in foreign:
            (f / 'theirs').mkdir(parents=True); (f / 'theirs' / 'keep.txt').write_bytes(b'k')
        own = self.work / 'mnt' / 'ext1' / 'ps5pcgamelauncher'
        (own / ('.ps5pcgl-copy-' + tag) / 'stale').mkdir(parents=True)   # a leftover of ours: removed
        (own / '.ps5pcgl-copy-mine').mkdir()                              # not a name we make: kept
        src = self.work / 'mnt' / 'usb0' / 'Games' / 'Qux'; files = self.local_tree(src)
        out = self.local_run(src, 1, f'local:{self.LOCAL_ID}:{self.L_MOVE}:{M2}', f'wait:{self.LOCAL_ID}:{DONE}:30000')
        self.assertEqual(self.find(out, 'wait')['state'], DONE, out)
        dest = self.work / 'mnt' / 'ext1' / 'Games' / 'Qux'
        self.assertEqual(self.tree_of(dest), files); self.assertFalse(src.exists())
        for f in foreign:
            self.assertEqual((f / 'theirs' / 'keep.txt').read_bytes(), b'k')
        self.assertEqual(sorted(p.name for p in own.iterdir()), ['.ps5pcgl-copy-mine'])
        # The source's trash went to usb0's launcher folder, not to its Games folder.
        self.assertEqual(list((self.work / 'mnt' / 'usb0' / 'Games').iterdir()), [])
        out = self.local_run(dest, 1, f'local:{self.LOCAL_ID}:{self.L_DELETE}', f'wait:{self.LOCAL_ID}:{DONE}:30000', target=M2)
        self.assertEqual(self.find(out, 'wait')['state'], DONE, out); self.assertFalse(dest.exists())
        self.assertEqual(sorted(p.name for p in (self.work / 'mnt' / 'ext1' / 'Games').iterdir()), sorted(f.name for f in foreign))

    def test_local_source_on_a_drive_whose_launcher_folder_is_not_writable(self):
        """1.4.2 review (P2): <mount>/Games is read where it is - a copy from it does not depend on the install probe of the
        drive's launcher folder (here a file: the drive is NOT_WRITABLE as an install target)."""
        (self.work / 'mnt' / 'ext1').mkdir()
        (self.work / 'mnt' / 'ext1' / 'ps5pcgamelauncher').write_bytes(b'not a folder')
        src = self.work / 'mnt' / 'ext1' / 'Games' / 'Ro'; files = self.local_tree(src)
        out = self.local_run(src, 1, f'local:{self.LOCAL_ID}:{self.L_COPY}:1', f'wait:{self.LOCAL_ID}:{DONE}:30000', target=M2)
        self.assertEqual(self.find(out, 'wait')['state'], DONE, out)
        self.assertEqual(self.tree_of(self.work / 'state' / 'local' / 'Ro'), files); self.assertEqual(self.tree_of(src), files)

    def test_local_space_preflight_never_wraps(self):
        """1.4.2 review: logical sizes on a drive are untrusted - 16385 sparse files of 1 PiB sum past 2^64. The sum
        saturates and the job fails with no space at once instead of starting a copy that wrapped past the check."""
        src = self.work / 'mnt' / 'usb0' / 'Games' / 'Huge'; src.mkdir(parents=True)
        for i in range(16385):
            with open(src / ('f%05d.bin' % i), 'wb') as f:
                f.truncate(1 << 50 if i < 16384 else 4096)
        out = self.local_run(src, 1, f'local:{self.LOCAL_ID}:{self.L_COPY}:1', f'wait:{self.LOCAL_ID}:{FAILED}:30000')
        self.assertEqual(self.find(out, 'wait')['error'], ERR['SPACE'], out)
        self.assertFalse((self.work / 'state' / 'local' / 'Huge').exists())

    def test_local_name_conflict_is_never_overwritten(self):
        src = self.work / 'mnt' / 'usb0' / 'Games' / 'Foo'; files = self.local_tree(src)
        other = self.work / 'state' / 'local' / 'FOO'; other.mkdir(parents=True); (other / 'mine.txt').write_bytes(b'keep')
        out = self.local_run(src, 1, f'local:{self.LOCAL_ID}:{self.L_MOVE}:1', f'wait:{self.LOCAL_ID}:{FAILED}:30000')
        w = self.find(out, 'wait'); self.assertEqual((w['state'], w['error']), (FAILED, 16))
        self.assertEqual(self.tree_of(other), {'mine.txt': b'keep'}); self.assertEqual(self.tree_of(src), files)
        self.assertEqual(self.find(out, 'localcalls')['placed'], 0)

    def test_local_copy_refuses_links_space_and_outside_roots(self):
        src = self.work / 'mnt' / 'usb0' / 'Games' / 'Linked'; self.local_tree(src)
        (src / 'link').symlink_to(self.work)
        out = self.local_run(src, 1, f'local:{self.LOCAL_ID}:{self.L_COPY}:1', f'wait:{self.LOCAL_ID}:{FAILED}:30000')
        self.assertEqual(self.find(out, 'wait')['error'], ERR['PLAN'])
        self.assertFalse((self.work / 'state' / 'local' / 'Linked').exists())
        (src / 'link').unlink()
        out = self.local_run(src, 1, 'faults:0:0:100000000', f'local:{self.LOCAL_ID}:{self.L_COPY}:1', f'wait:{self.LOCAL_ID}:{FAILED}:30000')
        self.assertEqual(self.find(out, 'wait')['error'], ERR['SPACE'])                     # the /data reserve counts
        outside = self.work / 'elsewhere' / 'Game'; self.local_tree(outside)
        out = self.local_run(outside, 1, f'local:{self.LOCAL_ID}:{self.L_DELETE}', f'wait:{self.LOCAL_ID}:{FAILED}:30000')
        self.assertEqual(self.find(out, 'wait')['error'], 15)
        self.assertTrue((outside / 'Game.exe').exists())                                     # never touched

    def test_local_delete_never_follows_links(self):
        keep = self.work / 'keep'; keep.mkdir(); (keep / 'precious.txt').write_bytes(b'x')
        src = self.work / 'mnt' / 'usb0' / 'Games' / 'Old'; self.local_tree(src)
        (src / 'outside').symlink_to(keep); (src / 'file-link').symlink_to(keep / 'precious.txt')
        out = self.local_run(src, 1, f'local:{self.LOCAL_ID}:{self.L_DELETE}', f'wait:{self.LOCAL_ID}:{DONE}:30000')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertFalse(src.exists()); self.assertEqual((keep / 'precious.txt').read_bytes(), b'x')
        self.assertEqual(list((self.work / 'mnt' / 'usb0' / 'Games').iterdir()), [])
        self.assertGreaterEqual(self.find(out, 'localcalls')['rescan'], 1)

    def test_offline_installer_uses_the_queue_without_an_account(self):
        from tests.make_test_inno import make_installer
        usb = self.work / 'mnt' / 'usb0' / 'gameinstall'
        game = b'synthetic data' * 16384
        make_installer(usb / 'setup_fixture.exe', [(r'{app}\game.exe', game)], codec=4, split=True)
        job = (0xf << 28) + 1
        out = self.run_dm(self.config('offline.txt', [], []), 'localon', 'start', 'offline:1', f'wait:{job}:{DONE}:30000',
                          'localcalls', 'end', env={'DM_TEST_OFFLINE_USB': '1'})
        self.assertEqual(self.find(out, 'offline'), {'cmd': 'offline', 'count': 1, 'id': job, 'rc': 0})
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertGreaterEqual(self.find(out, 'localcalls')['rescan'], 1)
        self.assertEqual((self.work / 'data/ps5pcgamelauncher/games/setup_fixture/game.exe').read_bytes(), game)

    def test_zip_queue_pause_resume_cancel_and_delete_preserve_archive(self):
        import zipfile
        from tests.make_test_pe import make_game
        src = self.work / 'mnt/usb0/Trial.zip'
        pe = make_game().build()
        with zipfile.ZipFile(src, 'w', compression=zipfile.ZIP_DEFLATED) as z:
            z.writestr('Wrapper/Trial.exe', pe)
            with z.open('Wrapper/level.bin', 'w') as f:
                block = os.urandom(4096) * 256
                for _ in range(32):
                    f.write(block)
        original = src.read_bytes()
        job = (0xf << 28) + 1
        dest = self.work / 'data/ps5pcgamelauncher/games/Trial'
        cfg = self.config('zip.txt', [], [])
        env = {'DM_TEST_OFFLINE_USB': '1'}
        out = self.run_dm(cfg, 'localon', 'start', 'offline:1', f'wait:{job}:{RUNNING}:5000',
                          f'cancel:{job}', f'wait:{job}:{CANCELLED}:5000', 'end', env=env)
        self.assertEqual(self.find(out, 'wait', 1)['state'], CANCELLED, out)
        self.assertFalse(dest.exists())
        self.assertEqual(src.read_bytes(), original)
        out = self.run_dm(cfg, 'localon', 'start', 'offline:1', f'wait:{job}:{RUNNING}:5000',
                          f'pause:{job}', f'wait:{job}:{PAUSED}:5000', f'resume:{job}', f'wait:{job}:{DONE}:30000',
                          'localcalls', 'end', env=env)
        self.assertEqual(self.find(out, 'wait', 1)['state'], PAUSED, out)
        done = self.find(out, 'wait', 2)
        self.assertEqual((done['state'], done['write_done'], done['write_total']), (DONE, len(pe)+(32<<20), len(pe)+(32<<20)))
        self.assertGreaterEqual(self.find(out, 'localcalls')['rescan'], 1)
        self.assertEqual((dest / 'Trial.exe').read_bytes(), pe)
        (self.work / 'state/local').mkdir(exist_ok=True)
        out = self.local_run(dest, 0, f'local:{self.LOCAL_ID}:{self.L_DELETE}', f'wait:{self.LOCAL_ID}:{DONE}:5000')
        self.assertEqual(self.find(out, 'wait')['state'], DONE, out)
        self.assertFalse(dest.exists())
        self.assertEqual(src.read_bytes(), original)

    def test_local_jobs_refused_without_ops_and_for_other_games(self):
        c = self.cdn(self.v1); cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', f'local:{self.LOCAL_ID}:{self.L_COPY}:1', 'end')
        self.assertEqual(self.find(out, 'local')['errno'], errno.ENOTSUP)
        out = self.run_dm(cfg, 'localon', 'start', f'local:20:{self.L_COPY}:1', f'local:{self.LOCAL_ID}:5:1', f'local:{self.LOCAL_ID}:{self.L_COPY}:99',
                          f'local:{self.LOCAL_ID}:{self.L_DELETE}', f'local:{self.LOCAL_ID}:{self.L_DELETE}', 'end',
                          env={'DM_LOCAL': '%d:/nonexistent:16:1' % self.LOCAL_ID})
        self.assertEqual([x['errno'] for x in out if x['cmd'] == 'local'], [errno.ENOTSUP, errno.ENOTSUP, errno.ENODEV, 0, errno.EEXIST])

    # ---- "Usuń grę i dane" (docs/GAME_DATA_CLEANUP.md): the purge flag lives only in memory, runs after a successful removal ----
    def game_data(self, stem, cloud):
        prefix = self.work / 'prospero' / 'prefixes' / stem
        (prefix / 'drive_c' / 'saves').mkdir(parents=True); (prefix / 'drive_c' / 'saves' / 's.dat').write_bytes(b's' * 100)
        (prefix / 'user.reg').write_bytes(b'r' * 10)
        (self.work / 'prospero' / 'profiles').mkdir(parents=True, exist_ok=True)
        (self.work / 'prospero' / 'profiles' / (stem + '.profile')).write_bytes(b'p')
        (self.work / 'state' / 'profiles').mkdir(parents=True, exist_ok=True); (self.work / 'state' / 'profiles' / (stem + '.bin')).write_bytes(b'b')
        (self.work / 'state' / 'cloud' / cloud).mkdir(parents=True); (self.work / 'state' / 'cloud' / cloud / 'baseline.txt').write_bytes(b'c')
        return [prefix, self.work / 'prospero' / 'profiles' / (stem + '.profile'), self.work / 'state' / 'profiles' / (stem + '.bin'),
                self.work / 'state' / 'cloud' / cloud]

    def test_uninstall_with_purge_removes_the_games_data_only_after_success(self):
        mine, other = self.game_data('steam-20', '20'), self.game_data('steam-200', '200')
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'uninstallp:20:2', 'uninstallp:20',
                          f'wait:20:{DONE}:60000', 'purgecalls', 'app:20', 'end')
        self.assertEqual([(x['rc'], x['errno']) for x in out if x['cmd'] == 'uninstallp'], [(-1, errno.EINVAL), (0, 0)])
        calls = self.find(out, 'purgecalls'); self.assertEqual((calls['calls'], calls['last'], calls['not_running']), (1, 20, 0))
        self.assertFalse(self.game_dir().exists())
        for p in mine: self.assertFalse(p.exists(), p)
        for p in other: self.assertTrue(p.exists(), p)                     # another game's data stays
        # without the flag ("Usuń grę"): the data stays; the flag is never written to downloads.bin
        mine = self.game_data('steam-20', '20') if not mine[0].exists() else mine
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'uninstall:20', f'wait:20:{DONE}:60000', 'purgecalls', 'end')
        self.assertEqual(self.find(out, 'purgecalls')['calls'], 0)
        for p in mine: self.assertTrue(p.exists(), p)

    def test_cancelled_or_failed_removal_never_purges(self):
        mine = self.game_data('steam-20', '20')
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'faults:0:1500:0', 'uninstallp:20', 'cancel:20',
                          f'wait:20:{CANCELLED}:60000', 'faults:0:0:0', 'purgecalls', 'app:20', 'end')
        self.assertEqual(self.find(out, 'wait', 1)['state'], CANCELLED)
        self.assertEqual(self.find(out, 'purgecalls')['calls'], 0)
        self.assertEqual(self.find(out, 'app')['install_state'], INSTALLED_STATE)
        for p in mine: self.assertTrue(p.exists(), p)
        # a local removal that fails (folder outside the recognised roots) never purges either
        local = self.game_data('local-77', 'local-77')
        outside = self.work / 'elsewhere' / 'Game'; self.local_tree(outside)
        out = self.local_run(outside, 1, f'localp:{self.LOCAL_ID}:{self.L_DELETE}', f'wait:{self.LOCAL_ID}:{FAILED}:30000', 'purgecalls')
        self.assertEqual(self.find(out, 'wait')['state'], FAILED); self.assertEqual(self.find(out, 'purgecalls')['calls'], 0)
        for p in local: self.assertTrue(p.exists(), p)

    def test_delete_all_offline_install_keeps_usb_setup_and_store_games(self):
        usb = self.work / 'mnt/usb0'
        setup = usb / 'gameinstall/setup_fixture.exe'
        setup.parent.mkdir(parents=True, exist_ok=True)
        setup.write_bytes(b'original')
        (self.work / 'state/local').mkdir(parents=True, exist_ok=True)
        for mount, kind in ((usb, 1), (self.work / 'data', 0)):
            with self.subTest(kind=kind):
                games = mount / 'ps5pcgamelauncher/games'
                src = games / 'setup_fixture'
                self.local_tree(src)
                (src / '.ps5pcgl-offline').write_bytes(b'PCGL-INNO\nFixture')
                other = games / 'gog-123'
                self.local_tree(other)
                out = self.local_run(src, kind, f'localp:{self.LOCAL_ID}:{self.L_DELETE}',
                                     f'wait:{self.LOCAL_ID}:{DONE}:30000', 'purgecalls')
                self.assertEqual(self.find(out, 'wait')['state'], DONE, out)
                self.assertEqual(self.find(out, 'purgecalls')['calls'], 1)
                self.assertFalse(src.exists())
                self.assertEqual(setup.read_bytes(), b'original')
                out = self.local_run(other, kind, f'localp:{self.LOCAL_ID}:{self.L_DELETE}',
                                     f'wait:{self.LOCAL_ID}:{FAILED}:30000', 'purgecalls')
                self.assertEqual(self.find(out, 'purgecalls')['calls'], 0)
                self.assertTrue(other.is_dir())

    def test_local_delete_with_purge_removes_the_local_games_data(self):
        local, other = self.game_data('local-77', 'local-77'), self.game_data('local-78', 'local-78')
        src = self.work / 'mnt' / 'usb0' / 'Games' / 'Old'; self.local_tree(src)
        out = self.local_run(src, 1, f'localp:{self.LOCAL_ID}:{self.L_COPY}:1', f'localp:{self.LOCAL_ID}:{self.L_DELETE}',
                             f'wait:{self.LOCAL_ID}:{DONE}:30000', 'purgecalls')
        self.assertEqual([(x['rc'], x['errno']) for x in out if x['cmd'] == 'localp'], [(-1, errno.EINVAL), (0, 0)])   # purge: removals only
        self.assertEqual(self.find(out, 'wait')['state'], DONE); self.assertFalse(src.exists())
        calls = self.find(out, 'purgecalls'); self.assertEqual((calls['calls'], calls['last'], calls['not_running']), (1, self.LOCAL_ID, 0))
        for p in local: self.assertFalse(p.exists(), p)
        for p in other: self.assertTrue(p.exists(), p)

    def test_scanned_games_of_other_providers_never_reach_steam_pics_or_cloud(self):
        # Review of item 65: install_scan reports "<key>-<n>" folders of every provider (epic-20 here, a valid
        # installed record). Steam's update check, size/DLC/app-info queries and Steam Cloud must not send such an id
        # to the Steam CM (it is no Steam AppID); the Steam game keeps working.
        import zlib
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        epic = (1 << 28) | 20
        foreign = self.work / 'data/ps5pcgamelauncher/games' / 'epic-20'
        shutil.copytree(self.game_dir(), foreign, symlinks=True)
        rec = bytearray((foreign / '.ps5steam/install.rec').read_bytes())
        body = len(rec) - 4
        self.assertEqual(struct.unpack_from('<I', rec, body)[0], zlib.crc32(bytes(rec[:body])))   # record layout as expected
        struct.pack_into('<I', rec, 16, epic); struct.pack_into('<I', rec, body, zlib.crc32(bytes(rec[:body])))
        (foreign / '.ps5steam/install.rec').write_bytes(bytes(rec))
        # Both sessions start without a saved update-check time (1.4.2: the start-up check is throttled per provider) and wait
        # for it; Check now then always checks again (a manual check repeats one that was running), so the counts are exact.
        (self.work / 'state/game-updates.bin').unlink(missing_ok=True)
        out = self.run_dm(cfg, 'start', 'login', 'sleep:300', 'waitcheck', 'table', f'check:{epic}', f'size:{epic}', f'dlc:{epic}', f'appinfo:{epic}',
                          f'cloud:{epic}:1', f'pendadd:{epic}', 'pending', 'check:0', 'waitcheck', 'sleep:300', 'calls', 'end')
        self.assertIn(epic, [e[0] for e in self.find(out, 'table')['entries']])          # the scan sees it (shared record format)
        self.assertEqual(self.find(out, 'check')['errno'], errno.ENOTSUP)
        self.assertEqual(self.find(out, 'size')['rc'], -1)
        self.assertEqual(self.find(out, 'dlc')['rc'], -1)
        self.assertEqual(self.find(out, 'appinfo')['rc'], -1)
        self.assertEqual(self.find(out, 'cloud')['errno'], errno.ENOTSUP)
        self.assertEqual(self.find(out, 'pendadd')['rc'], -1)
        self.assertNotIn(epic, self.find(out, 'pending')['appids'])
        calls = self.find(out, 'calls')
        # Baseline: the same session without the foreign folder makes exactly as many Steam PICS requests.
        shutil.rmtree(foreign)
        (self.work / 'state/game-updates.bin').unlink(missing_ok=True)
        base = self.find(self.run_dm(cfg, 'start', 'login', 'sleep:300', 'waitcheck', 'check:0', 'waitcheck', 'sleep:300', 'calls', 'end'), 'calls')
        self.assertEqual((calls['appinfo'], calls['apptext']), (base['appinfo'], base['apptext']))
        self.assertEqual(base['appinfo'], 2)                     # the start-up check and Check now: one PICS request each
        self.assertEqual(c.chunk_requests(), self.v1.chunk_count() + self.dlc401.chunk_count())   # nothing downloaded again

    def test_queue_operations_and_corrupt_or_newer_queue_file(self):
        c = self.cdn(self.v1, self.dlc401, self.many); c.delay = 0.05
        cfg = self.config('c.txt', self.game20() + [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        out = self.run_dm(cfg, 'start', 'install:20:1', 'install:30:1', 'install:30:1', 'install:31:9', 'up:30', 'up:30', 'status',
                          'update:31', 'pause:20', 'cancel:20', 'sleep:400', 'status', 'end')
        self.assertEqual([x['errno'] for x in out if x['cmd'] == 'install'], [0, 0, errno.EEXIST, errno.ENODEV])
        self.assertEqual([x['errno'] for x in out if x['cmd'] == 'up'], [0, errno.ERANGE])
        self.assertEqual([e['appid'] for e in self.find(out, 'status')['entries']], [30, 20])
        self.assertEqual(self.find(out, 'update')['errno'], errno.ENOENT)
        self.assertEqual([(e['appid'], e['state']) for e in self.find(out, 'status', 1)['entries']], [(30, WAITING), (20, CANCELLED)])
        (self.work / 'state/downloads.bin').write_bytes(b'garbage'); os.chmod(self.work / 'state/downloads.bin', 0o600)
        out = self.run_dm(cfg, 'start', 'status', 'end')
        self.assertEqual((self.find(out, 'start')['count'], self.find(out, 'start')['persist_error']), (0, errno.EBADMSG))
        newer = bytearray(b'PS5DLQ1\0' + struct.pack('<I', 3) + bytes(20))
        (self.work / 'state/downloads.bin').write_bytes(bytes(newer)); os.chmod(self.work / 'state/downloads.bin', 0o600)
        out = self.run_dm(cfg, 'start', 'install:20:1', 'sleep:200', 'end')
        self.assertEqual(self.find(out, 'start')['persist_error'], errno.ENOTSUP)     # never overwritten
        self.assertEqual((self.work / 'state/downloads.bin').read_bytes(), bytes(newer))

    def test_cloud_hooks_decision_and_automatic_apply(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port], ['cloud 4'])
        out = self.run_dm(cfg, 'start', 'login', 'cloud:20:1', 'install:20:1', 'wait:20:4:60000', 'cloud:20:1', 'cloudwait:2:10000',
                          'cloud:20:2', 'resolve:1:1', 'cloudwait:3:10000', 'calls', 'end')
        self.assertEqual(self.find(out, 'cloud')['errno'], errno.ENOENT)          # not installed yet
        d = self.find(out, 'cloudwait')
        self.assertEqual((d['state'], d['status'], d['pending'], d['phase']), (2, 4, 2, 1))
        self.assertEqual(self.find(out, 'cloud', 2)['rc'], 1)          # decision pending: busy
        done = self.find(out, 'cloudwait', 1)
        self.assertEqual((done['state'], done['downloaded'], done['uploaded'], done['done'], done['total']), (3, 1, 1, 10, 10))
        marker = (self.work / 'state/cloud/20/applied-1').read_text().splitlines()
        self.assertEqual(marker, ['20', '76561198000000001', str(self.game_dir()), str(self.work / 'prospero/prefixes/steam-20'), str(self.work / 'state/cloud/20')])
        cfg = self.config('d.txt', self.game20(), [c.port], ['cloud 3'])
        out = self.run_dm(cfg, 'start', 'login', 'cloud:20:2', 'cloudwait:3:10000', 'calls', 'end')
        self.assertEqual(self.find(out, 'cloudwait')['state'], 3)
        calls = self.find(out, 'calls'); self.assertEqual((calls['cloud_apply'], calls['cloud_intent']), (1, 0))

    def test_failed_upload_after_a_session_stays_pending_across_restarts_until_a_sync_applies(self):
        """Console (Car Mechanic Simulator 2021): the upload after a session failed on DNS and was lost. Now an
        AFTER_SESSION sync records the game in cloud-pending.bin (AppID + account hash, 0600) before it starts; a failure
        keeps it, the next start lists it (for the same account), and a sync that applies - also the one before the
        game's next launch - removes it. A session recorded before sign-in (account unknown) shows for any account."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('p.txt', self.game20(), [c.port], ['cloud 3', 'fail cloud_apply 1 -4 0'])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'cloud:20:2', 'cloudwait:4:10000', 'pending', 'end')
        self.assertEqual(self.find(out, 'cloudwait')['state'], 4)
        self.assertEqual(self.find(out, 'pending')['appids'], [20])
        stored = self.work / 'state' / 'cloud-pending.bin'
        self.assertEqual(stored.stat().st_mode & 0o777, 0o600)
        text = stored.read_text()
        self.assertTrue(text.startswith('PS5CLDP1\n') and text.splitlines()[1].startswith('20 '), text)
        self.assertNotIn('76561198000000001', text)   # never the SteamID itself
        cfg = self.config('q.txt', self.game20(), [c.port], ['cloud 3'])
        out = self.run_dm(cfg, 'start', 'pending', 'login', 'sleep:300', 'pending', 'cloud:20:1', 'cloudwait:3:10000', 'pending', 'end')
        self.assertEqual(self.find(out, 'pending')['appids'], [])           # another account / nobody signed in: not listed
        self.assertEqual(self.find(out, 'pending', 1)['appids'], [20])
        self.assertEqual(self.find(out, 'cloudwait')['state'], 3)
        self.assertEqual(self.find(out, 'pending', 2)['appids'], [])        # the sync before the launch uploaded it
        self.assertFalse(stored.exists())
        out = self.run_dm(cfg, 'start', 'pendadd:30', 'pending', 'end')
        self.assertEqual((self.find(out, 'pendadd')['rc'], self.find(out, 'pending')['appids']), (0, [30]))
        out = self.run_dm(cfg, 'start', 'login', 'sleep:300', 'pending', 'cloud:30:2', 'cloudwait:3:10000', 'pending', 'end')
        self.assertEqual(self.find(out, 'pending')['appids'], [30])
        self.assertEqual(self.find(out, 'pending', 1)['appids'], [] if self.find(out, 'cloudwait')['state'] == 3 else [30])

    def test_unreadable_or_full_pending_list_is_never_overwritten_and_fails_visibly(self):
        """Review: a pending list that could not be read (here EPERM: mode 0644) was taken as empty and the next add
        replaced the file, dropping earlier uploads. Now the add fails and the file stays; once readable it is merged.
        A full list (32 entries of the same account) refuses a new game with ENOSPC instead of a silent success."""
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('pl.txt', self.game20(), [c.port], ['cloud 3'])
        state = self.work / 'state'
        state.mkdir(mode=0o700, parents=True, exist_ok=True)
        stored = state / 'cloud-pending.bin'
        stored.write_text('PS5CLDP1\n20 0000000000000000\n')
        stored.chmod(0o644)
        out = self.run_dm(cfg, 'start', 'pendadd:30', 'pending', 'end')
        self.assertEqual((self.find(out, 'pendadd')['rc'], self.find(out, 'pending')['appids']), (-1, []))
        self.assertEqual(stored.read_text(), 'PS5CLDP1\n20 0000000000000000\n')
        stored.chmod(0o600)
        out = self.run_dm(cfg, 'start', 'pendadd:30', 'pending', 'end')
        self.assertEqual((self.find(out, 'pendadd')['rc'], self.find(out, 'pending')['appids']), (0, [20, 30]))
        stored.write_text('PS5CLDP1\n' + ''.join('%d 0000000000000000\n' % (100 + i) for i in range(32)))
        out = self.run_dm(cfg, 'start', 'pendadd:99', 'pendadd:100', 'pending', 'end')
        self.assertEqual((self.find(out, 'pendadd')['rc'], self.find(out, 'pendadd', 1)['rc']), (-1, 0))
        self.assertEqual(sorted(self.find(out, 'pending')['appids']), list(range(100, 132)))

    def test_cloud_http_transport(self):
        seen = []
        def handler(server, tls, request, conn_no, req_no):
            head = request.decode()
            length = 0
            for line in head.split('\r\n'):
                if line.lower().startswith('content-length:'): length = int(line.split(':')[1])
            body = b''
            while len(body) < length: body += tls.recv(length - len(body))
            seen.append((head, body))
            path = head.split(' ')[1]
            if path.startswith('/get'):
                data = b'save-data' * 5000
                parts = b''.join(b'%x\r\n' % len(data[i:i + 7000]) + data[i:i + 7000] + b'\r\n' for i in range(0, len(data), 7000)) + b'0\r\n\r\n'
                tls.sendall(b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n' + parts)
            elif path.startswith('/missing'):
                tls.sendall(response(404, b'<html>not found</html>'))
            elif path.startswith('/bigerr'):
                tls.sendall(response(500, b'e' * 300000))
            elif path.startswith('/close'):
                tls.sendall(b'HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n' + b'z' * 3000)
                try: tls.unwrap()   # close_notify: a body framed by the close must end cleanly
                except (OSError, ValueError): pass
            else:
                tls.sendall(response(200, b''))
            return False
        server = FakeCdn(handler)
        try:
            upload = self.work / 'up.bin'; upload.write_bytes(os.urandom(150000))
            specs = {
                'put': ['method 4', 'host 127.0.0.1', 'path /put?sig=abc', 'header x-amz-acl private', 'header Content-Type application/octet-stream', 'body %s' % upload],
                'get': ['method 1', 'host 127.0.0.1', 'path /get/file', 'sink %s' % (self.work / 'get.out')],
                'missing': ['method 1', 'host 127.0.0.1', 'path /missing', 'sink %s' % (self.work / 'missing.out')],
                'limit': ['method 1', 'host 127.0.0.1', 'path /get/file', 'limit 1000', 'sink %s' % (self.work / 'limit.out')],
                'close': ['method 1', 'host 127.0.0.1', 'path /close', 'sink %s' % (self.work / 'close.out')],
                'inject': ['method 1', 'host 127.0.0.1', 'path /x', 'header X-Bad a~Injected: 1'],
                'badhost': ['method 1', 'host bad_host', 'path /x'],
                'bigerr': ['method 1', 'host 127.0.0.1', 'path /bigerr', 'sink %s' % (self.work / 'bigerr.out')],
            }
            cmds = []
            for name, lines in specs.items():
                p = self.work / ('%s.spec' % name); p.write_text('\n'.join(lines) + '\n'); cmds.append('http:%s' % p)
            out = self.run_dm(self.config('c.txt', [], []), *cmds, 'end', cloud_port=server.port)
        finally:
            server.close()
        res = {name: x for name, x in zip(specs, [x for x in out if x['cmd'] == 'http'])}
        self.assertEqual((res['put']['rc'], res['put']['status']), (0, 200))
        head, body = seen[0]
        self.assertEqual(body, upload.read_bytes())
        self.assertTrue(head.startswith('PUT /put?sig=abc HTTP/1.1\r\nHost: 127.0.0.1\r\n'))
        self.assertIn('x-amz-acl: private\r\n', head); self.assertIn('Content-Length: 150000\r\n', head)
        self.assertEqual((res['get']['rc'], res['get']['status']), (0, 200))
        self.assertEqual((self.work / 'get.out').read_bytes(), b'save-data' * 5000)
        self.assertEqual((res['missing']['rc'], res['missing']['status']), (0, 404))
        self.assertEqual((self.work / 'missing.out').read_bytes(), b'')
        self.assertEqual(res['limit']['rc'], -7)
        self.assertEqual((res['close']['rc'], (self.work / 'close.out').read_bytes()), (0, b'z' * 3000))
        self.assertEqual(res['inject']['rc'], -6); self.assertEqual(res['badhost']['rc'], -6)
        # Verifier: an error page larger than any limit is still its status, never a transport error.
        self.assertEqual((res['bigerr']['rc'], res['bigerr']['status']), (0, 500))
        self.assertEqual((self.work / 'bigerr.out').read_bytes(), b'')
        self.assertEqual(len(seen), 6)
        self.assertTrue(all(x['memory_current'] == 0 for x in res.values()))

    def test_cloud_upload_reply_variants_are_not_transport_failures(self):
        """Console (Trine 4): cloud.failed 7/12 on the first sync, fine on the next launch. An upload's 2xx
        reply without a length followed by a connection reset (no close_notify), or an interim 100 Continue head,
        failed the block although the storage had accepted it."""
        def handler(server, tls, request, conn_no, req_no):
            head = request.decode(); length = 0
            for line in head.split('\r\n'):
                if line.lower().startswith('content-length:'): length = int(line.split(':')[1])
            body = b''
            while len(body) < length: body += tls.recv(length - len(body))
            path = head.split(' ')[1]
            if path.startswith('/upclose'):
                tls.sendall(b'HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n')
                time.sleep(0.2); tls.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))   # then reset: no close_notify
            elif path.startswith('/continue'):
                tls.sendall(b'HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nLink: </x>\r\n\r\nHTTP/1.1 201 Created\r\nContent-Length: 0\r\n\r\n')
            elif path.startswith('/switch'):
                tls.sendall(b'HTTP/1.1 101 Switching Protocols\r\n\r\n')
            elif path.startswith('/endless'):
                tls.sendall(b'HTTP/1.1 100 Continue\r\n\r\n' * 9 + b'HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n')
            return False
        server = FakeCdn(handler)
        try:
            upload = self.work / 'up.bin'; upload.write_bytes(os.urandom(70000))
            specs = {name: ['method %d' % method, 'host 127.0.0.1', 'path /%s?sig=1' % name, 'body %s' % upload]
                     for name, method in (('upclose', 4), ('continue', 3), ('switch', 4), ('endless', 4))}
            cmds = []
            for name, lines in specs.items():
                p = self.work / ('%s.spec' % name); p.write_text('\n'.join(lines) + '\n'); cmds.append('http:%s' % p)
            out = self.run_dm(self.config('c.txt', [], []), *cmds, 'end', cloud_port=server.port)
        finally:
            server.close()
        res = {name: x for name, x in zip(specs, [x for x in out if x['cmd'] == 'http'])}
        self.assertEqual((res['upclose']['rc'], res['upclose']['status']), (0, 200))
        self.assertEqual((res['continue']['rc'], res['continue']['status']), (0, 201))
        self.assertEqual(res['switch']['rc'], -6)
        self.assertEqual(res['endless']['rc'], -6)    # at most 8 interim heads
        self.assertTrue(all(x['memory_current'] == 0 for x in res.values()))

    # ------------------------------------------------------------------ verifier regressions
    def test_failed_or_disabled_queue_save_does_not_busy_loop(self):
        cfg = self.config('c.txt', self.game20(), [])
        # A newer queue file is never written: the pending change must not spin the download thread.
        newer = b'PS5DLQ1\0' + struct.pack('<I', 3) + bytes(20)
        (self.work / 'state/downloads.bin').write_bytes(newer); os.chmod(self.work / 'state/downloads.bin', 0o600)
        out = self.run_dm(cfg, 'start', 'install:20:1', 'cpu', 'sleep:1500', 'cpu', 'end')
        cpu = [x['ms'] for x in out if x['cmd'] == 'cpu']
        self.assertLess(cpu[1] - cpu[0], 600, 'download thread spins while the queue cannot be saved')
        self.assertEqual((self.work / 'state/downloads.bin').read_bytes(), newer)
        # A save that keeps failing (the record path is a directory) is retried with a pause.
        (self.work / 'state/downloads.bin').unlink(); (self.work / 'state/downloads.bin').mkdir(mode=0o700)
        out = self.run_dm(cfg, 'start', 'install:20:1', 'cpu', 'sleep:1500', 'cpu', 'status', 'end')
        cpu = [x['ms'] for x in out if x['cmd'] == 'cpu']
        self.assertLess(cpu[1] - cpu[0], 600)
        self.assertNotEqual(self.find(out, 'status')['persist_error'], 0)
        self.assertLessEqual(out[-1]['save_failures'], 3)

    def test_failure_after_restart_keeps_downloaded_data(self):
        c = self.cdn(self.many); c.delay = 0.05
        good = self.config('c.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        denied = self.config('d.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port], ['deny 301'])
        n = self.many.chunk_count()
        self.run_dm(good, 'start', 'login', 'install:30:1', 'bytes:30:%d:60000' % (self.many.download * 3 // 5), 'crash', check_end=False,
                    env={'DM_CONNECTIONS': '1'})   # ~3 s: the 2 s journal flush has run
        first = c.chunk_requests()
        # A refusal of an install resumed from the journal fails without deleting the downloaded data.
        out = self.run_dm(denied, 'start', 'login', 'wait:30:5:30000', 'end')
        self.assertEqual((self.find(out, 'wait')['state'], self.find(out, 'wait')['error']), (FAILED, ERR['NOT_OWNED']))
        self.assertTrue((self.game_dir(appid=30) / '.ps5steam').is_dir())
        c.delay = 0
        out = self.run_dm(good, 'start', 'login', 'resume:30', 'wait:30:4:60000', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual((self.game_dir(appid=30) / 'big.bin').read_bytes(), self.big)
        self.assertLessEqual(c.chunk_requests() - first, n - 30)

    def test_signed_out_repair_waits_for_the_account_without_reverifying(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        exe = self.game_dir() / 'game.exe'
        data = bytearray(exe.read_bytes()); data[100] ^= 0xFF; exe.write_bytes(bytes(data))
        out = self.run_dm(cfg, 'start', 'verify:20', 'wait:20:3:20000', 'sleep:1500', 'calls', 'login', 'wait:20:4:60000', 'end')
        self.assertEqual(self.find(out, 'wait')['error'], ERR['OFFLINE'])
        self.assertEqual(self.find(out, 'calls')['prepare'], 1, 'whole game verified again while signed out')
        self.assertEqual(self.find(out, 'wait', 1)['state'], DONE)
        self.assert_v1_files()

    def test_resume_right_after_pause_keeps_downloading(self):
        # The pause must land while chunks are still missing: the pipeline of the original test (8 fetchers, 4 processors)
        # and a slower server, so the 16-connection default cannot finish the depot between the byte mark and the pause.
        c = self.cdn(self.many); c.delay = 0.05
        cfg = self.config('c.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:30:1', 'bytes:30:%d:60000' % (self.many.download // 8), 'pause:30', 'resume:30',
                          'wait:30:4:60000', 'end', env={'DM_CONNECTIONS': '8', 'DM_PROCESSORS': '4'})
        self.assertEqual([x['rc'] for x in out if x['cmd'] in ('pause', 'resume')], [0, 0])
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual((self.game_dir(appid=30) / 'big.bin').read_bytes(), self.big)

    def test_queue_entry_waits_while_cloud_sync_of_the_same_game_runs(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        slow = self.config('d.txt', self.game20(), [c.port], ['cloud 3', 'delay cloud_check 1500'])
        # sleep: the update check after sign-in finishes first (it would hold the download thread anyway).
        out = self.run_dm(slow, 'start', 'login', 'sleep:1000', 'cloud:20:2', 'verify:20', 'sleep:700', 'status', 'calls', 'cloudwait:3:10000',
                          'wait:20:4:30000', 'end')
        self.assertEqual(self.find(out, 'cloud')['rc'], 0)
        self.assertEqual(self.find(out, 'status')['entries'][-1]['state'], QUEUED)
        self.assertEqual(self.find(out, 'calls')['prepare'], 0)
        self.assertEqual(self.find(out, 'cloudwait')['state'], 3)
        self.assertEqual(self.find(out, 'wait')['state'], DONE)

    # ------------------------------------------------------------------ wave 4 review fixes
    def test_converted_reuse_chunk_is_downloaded_with_buffers_sized_for_it(self):
        """A rename-only update plans no download; a reuse source the game changed becomes a download
        and used to fail permanently with 'Błąd wewnętrzny' (fetch buffers of 16 bytes)."""
        c = self.cdn(self.v1, self.dlc401)
        cfg1 = self.config('v1.txt', self.game20(self.v1), [c.port])
        self.run_dm(cfg1, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        # Every file renamed (the data folder moved): every chunk of the plan is a local copy.
        moved = Depot(self.crypt, 201, 1113, KEY201, [('bin/game.exe', self.exe_v1), ('data/level1_moved.bin', self.level1),
                                                      ('data/empty2.txt', b''), ('saves', None)])
        c.add(moved)
        lvl = self.game_dir() / 'data/level1.bin'
        data = bytearray(lvl.read_bytes()); data[10] ^= 0xFF; lvl.write_bytes(bytes(data))
        cfg2 = self.config('v2.txt', [(20, 1003, 'Gra_20', [(moved, 0, '-', ''), (self.dlc401, 40, '-', '')])], [c.port])
        c.reset()
        out = self.run_dm(cfg2, 'start', 'login', 'update:20', 'wait:20:4:30000', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (DONE, 0), w)
        self.assertEqual((self.game_dir() / 'data/level1_moved.bin').read_bytes(), self.level1)
        self.assertEqual((self.game_dir() / 'bin/game.exe').read_bytes(), self.exe_v1)
        self.assertFalse(lvl.exists()); self.assertFalse((self.game_dir() / 'game.exe').exists())
        self.assertEqual(c.chunk_requests(201), 1)

    def test_job_allocation_failure_waits_with_backoff_instead_of_spinning(self):
        cfg = self.config('c.txt', self.game20(), [])
        out = self.run_dm(cfg, 'start', 'login', 'faults:1000000:0:0', 'install:20:1', 'cpu', 'sleep:1500', 'cpu', 'status',
                          'faults:0:0:0', 'end')
        cpu = [x['ms'] for x in out if x['cmd'] == 'cpu']
        self.assertLess(cpu[1] - cpu[0], 600, 'download thread spins on a failed Job allocation')
        e = self.find(out, 'status')['entries'][0]
        self.assertIn((e['state'], e['error']), [(WAITING, ERR['MEMORY']), (FAILED, ERR['MEMORY'])])

    def test_shutdown_while_a_job_is_being_picked_does_not_run_it(self):
        c = self.cdn(self.many); c.delay = 0.05
        cfg = self.config('c.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'faults:0:800:0', 'install:30:1', 'sleep:300', 'stop', 'end')
        self.assertEqual(c.chunk_requests(), 0, 'the job started after download_manager_destroy')
        out = self.run_dm(cfg, 'start', 'status', 'end')
        self.assertIn(self.find(out, 'status')['entries'][0]['state'], (QUEUED, WAITING))
        self.assertFalse((self.game_dir(appid=30) / 'big.bin').exists())

    def test_cloud_sync_submitted_while_a_job_is_picked_keeps_the_job_waiting(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        slow = self.config('d.txt', self.game20(), [c.port], ['cloud 3', 'delay cloud_check 1500'])
        out = self.run_dm(slow, 'start', 'login', 'sleep:1000', 'faults:0:500:0', 'verify:20', 'sleep:150', 'cloud:20:2', 'sleep:700',
                          'status', 'calls', 'cloudwait:3:10000', 'faults:0:0:0', 'wait:20:4:30000', 'end')
        self.assertEqual(self.find(out, 'cloud')['rc'], 0)
        self.assertEqual(self.find(out, 'status')['entries'][-1]['state'], QUEUED)
        self.assertEqual(self.find(out, 'calls')['prepare'], 0)
        self.assertEqual(self.find(out, 'wait')['state'], DONE)

    def test_hosts_without_declared_https_are_used_only_as_a_last_resort(self):
        plain = self.cdn()
        good = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [], ['server 127.0.0.1 %d nohttps' % plain.port, 'server 127.0.0.1 %d' % good.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(plain.chunk_requests() + plain.manifest_requests(), 0)
        self.assert_v1_files()

    def test_repair_asks_the_manifest_code_for_the_depot_owning_app(self):
        c = self.cdn(self.v1)
        cfg = self.work / 'c.txt'
        cfg.write_text('app 20 1001 Gra_20 cloud\ndepot 20 201 %d %d %d 0 21 - 64\nkey 201 %s\nserver 127.0.0.1 %d\ncodeapp 201 21\n'
                       % (self.v1.gid, self.v1.size, self.v1.download, KEY201.hex(), c.port))
        self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        (self.game_dir() / '.ps5steam/manifest-201.bin').unlink()
        out = self.run_dm(cfg, 'start', 'login', 'verify:20', 'wait:20:4:60000', 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (DONE, 0), w)
        self.assertTrue((self.game_dir() / '.ps5steam/manifest-201.bin').is_file())

    def test_cancelled_first_install_with_a_committed_depot_is_removed(self):
        c = self.cdn(self.v1, self.many); c.delay = 0.03
        cfg = self.config('c.txt', [(50, 9, 'Gra_50', [(self.v1, 0, '-', ''), (self.many, 0, '-', '')])], [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:50:1', 'bytes:50:%d:60000' % (self.v1.download + 20000), 'cancel:50',
                          'wait:50:6:30000', 'sleep:300', 'app:50', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], CANCELLED)
        self.assertEqual(self.find(out, 'app')['install_state'], 0, 'a half installed game must not look installed')
        self.assertFalse(self.game_dir(appid=50).exists())

    def run_raw(self, config, *cmds):
        args = [str(self.exe), str(self.work), 'testcfg:100:2000:0', 'config:%s' % config, *cmds]
        r = subprocess.run(args, capture_output=True, text=True, env={**ENV, 'DM_FAKE_CONFIG': str(config)}, timeout=300)
        self.assertNotIn('runtime error', r.stderr)
        return r.returncode

    def interrupted_update_commit(self):
        """Installs v1, then crashes the v2 update inside its commit (game.exe already replaced, empty.txt removed)."""
        c = self.cdn(self.v1, self.v2, self.dlc401)
        cfg1 = self.config('v1.txt', self.game20(self.v1), [c.port])
        cfg2 = self.config('v2.txt', self.game20(self.v2), [c.port])
        self.run_dm(cfg1, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        snapshot = Path(tempfile.mkdtemp(dir=self.tmp.name)) / 'snap'
        shutil.copytree(self.work, snapshot, symlinks=True)
        for k in range(1, 80):
            shutil.rmtree(self.work); shutil.copytree(snapshot, self.work, symlinks=True)
            rc = self.run_raw(cfg2, 'start', 'login', 'fault:3:%d:0' % k, 'update:20', 'wait:20:4:20000', 'end')
            self.assertIn(rc, (0, 86))
            if rc == 0: break   # the whole update ran before the k-th rename
            g = self.game_dir()
            if rc == 86 and (g / 'game.exe').read_bytes() == self.exe_v2 and not (g / 'data/empty.txt').exists() and \
               (g / '.ps5steam/manifest-201.bin').is_file():
                return c, cfg1, cfg2
        self.fail('no crash point inside the commit')

    def test_cancel_after_an_interrupted_commit_marks_the_game_damaged_and_keeps_staged_data(self):
        c, cfg1, cfg2 = self.interrupted_update_commit()
        out = self.run_dm(cfg2, 'start', 'status', 'cancel:20', 'sleep:600', 'app:20', 'end')
        self.assertEqual(self.find(out, 'cancel')['rc'], 0)
        self.assertEqual(self.find(out, 'app')['install_state'], 6, 'half-committed files must not be reported as installed')
        out = self.run_dm(cfg1, 'start', 'login', 'verify:20', 'wait:20:4:60000', 'app:20', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(self.find(out, 'app')['install_state'], INSTALLED_STATE)
        g = self.game_dir()
        self.assertEqual((g / 'game.exe').read_bytes(), self.exe_v1)
        self.assertEqual((g / 'data/empty.txt').read_bytes(), b'')

    def test_resume_of_an_interrupted_commit_against_a_newer_build_verifies_kept_files(self):
        c, cfg1, cfg2 = self.interrupted_update_commit()
        v3 = Depot(self.crypt, 201, 1113, KEY201, [('game.exe', self.exe_v1), ('data/level1.bin', self.level1), ('data/empty.txt', b''),
                                                   ('saves', None)])
        c.add(v3)
        cfg3 = self.config('v3.txt', [(20, 1003, 'Gra_20', [(v3, 0, '-', ''), (self.dlc401, 40, '-', '')])], [c.port])
        out = self.run_dm(cfg3, 'start', 'login', 'wait:20:4:60000', 'app:20', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(self.find(out, 'app')['install_state'], INSTALLED_STATE)
        g = self.game_dir()
        self.assertEqual((g / 'game.exe').read_bytes(), self.exe_v1, 'v2 bytes kept as if they were the old build')
        self.assertEqual((g / 'data/empty.txt').read_bytes(), b'')
        self.assertEqual((g / 'data/level1.bin').read_bytes(), self.level1)

    def test_move_to_the_internal_drive_keeps_the_console_reserve(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:16', 'wait:20:4:60000', 'faults:0:0:%d' % (1 << 40), 'move:20:1',
                          'wait:20:2:60000', 'app:20', 'end')
        w = self.find(out, 'wait', 1)
        self.assertEqual((w['op'], w['state'], w['error']), (MOVE, PAUSED, ERR['SPACE']), w)
        self.assertEqual(self.find(out, 'app')['target'], USB0)

    def test_failed_entry_can_be_cancelled(self):
        c = self.cdn(self.many)
        denied = self.config('d.txt', [(30, 7, 'Big', [(self.many, 0, '-', '')])], [c.port], ['deny 301'])
        out = self.run_dm(denied, 'start', 'login', 'install:30:1', 'wait:30:5:30000', 'cancel:30', 'sleep:300', 'status', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], FAILED)
        self.assertEqual(self.find(out, 'cancel')['rc'], 0)
        self.assertEqual(self.find(out, 'status')['entries'][0]['state'], CANCELLED)

    def test_display_names_are_sanitised_utf8(self):
        cfg = self.config('c.txt', self.game20(), [])
        raw = b'A\xe0\x80\x80B\xed\xa0\x80C\xc2\x85D\xc4\x85\x01'
        out = self.run_dm(cfg, 'start', 'installn:20:1:%s' % raw.hex(), 'status', 'end')
        self.assertEqual(self.find(out, 'installn')['rc'], 0)
        self.assertEqual(self.find(out, 'status')['entries'][0]['name'], 'A???B???C??Dą?')



    # ------------------------------------------------------------------ night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md)
    def options_file(self):
        """.ps5steam/options.bin: (steam_path, [DLC turned off]) or None."""
        p = self.game_dir() / '.ps5steam/options.bin'
        if not p.exists(): return None
        d = p.read_bytes(); self.assertEqual(d[:8], b'PS5OPTS1')
        path, n = struct.unpack_from('<II', d, 12)
        return path, list(struct.unpack_from('<%dI' % n, d, 20))

    def test_l2_dlc_turned_off_removes_only_its_files_and_on_downloads_only_its_depot(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'app:20', 'dlcquery:20', 'dlcwait:20:10000', 'end')
        self.assert_v1_files()
        self.assertEqual(self.options_file(), (1, []))                 # a new Steam install starts from steamapps\common
        self.assertEqual(self.find(out, 'app')['steam_path'], 1)
        listed = self.find(out, 'dlcwait')
        self.assertEqual((listed['state'], listed['pending'], listed['steam_path']), (2, 0, 1))
        self.assertEqual(listed['entries'], [[40, 1, 1, 1, self.dlc401.size, self.dlc401.download]])   # owned DLC 99/German/gore never
        c.reset()
        out = self.run_dm(cfg, 'start', 'login', 'dlcset:20:40:0', 'wait:20:4:60000', 'dlcquery:20', 'dlcwait:20:10000', 'check:20', 'sleep:800',
                          'app:20', 'end')
        self.assertEqual(self.find(out, 'dlcset')['rc'], 0)
        done = self.find(out, 'wait'); self.assertEqual((done['state'], done['op'], done['error']), (DONE, UPDATE, 0))
        g = self.game_dir()
        self.assertFalse((g / 'dlc/content.pak').exists())             # its files go ...
        self.assertEqual((g / 'game.exe').read_bytes(), self.exe_v1)   # ... the game's stay
        self.assertEqual((g / 'data/level1.bin').read_bytes(), self.level1)
        self.assertEqual(self.options_file(), (1, [40]))
        self.assertEqual(c.chunk_requests(), 0)
        self.assertEqual(self.find(out, 'dlcwait')['entries'], [[40, 0, 0, 1, self.dlc401.size, self.dlc401.download]])
        self.assertEqual(self.find(out, 'app')['update'], 1)          # a DLC turned off is no "update available"
        c.reset()
        out = self.run_dm(cfg, 'start', 'login', 'dlcset:20:40:1', 'wait:20:4:60000', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assert_v1_files()
        self.assertEqual(c.chunk_requests(401), self.dlc401.chunk_count())   # only the DLC's depot came again
        self.assertEqual(c.chunk_requests(201), 0)
        self.assertEqual(self.options_file(), (1, []))

    def test_l2_dlc_set_refuses_while_another_operation_runs_and_needs_an_installed_steam_game(self):
        c = self.cdn(self.v1, self.dlc401); c.delay = 0.2
        cfg = self.config('c.txt', self.game20(), [c.port])
        out = self.run_dm(cfg, 'start', 'login', 'dlcset:20:40:0', 'dlcquery:20', 'install:20:1', 'bytes:20:1:30000', 'dlcset:20:40:0',
                          'steampath:20:0', 'dlcset:20:20:0', 'dlcset:%d:40:0' % ((1 << 28) | 7), 'cancel:20', 'wait:20:6:30000', 'end')
        sets = [x for x in out if x['cmd'] == 'dlcset']
        self.assertEqual([(x['rc'], x['errno']) for x in sets], [(-1, errno.ENOENT), (-1, errno.EBUSY), (-1, errno.EINVAL), (-1, errno.ENOTSUP)])
        self.assertEqual((self.find(out, 'dlcquery')['rc'], self.find(out, 'dlcquery')['errno']), (-1, errno.ENOENT))
        self.assertEqual(self.find(out, 'steampath')['errno'], errno.ENOENT)

    def test_l2_steam_path_switch_is_written_by_the_download_thread_and_kept(self):
        c = self.cdn(self.v1, self.dlc401)
        cfg = self.config('c.txt', self.game20(), [c.port])
        self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        out = self.run_dm(cfg, 'start', 'steampath:20:0', 'sleep:500', 'app:20', 'end')
        self.assertEqual((self.find(out, 'steampath')['rc'], self.find(out, 'app')['steam_path']), (0, 2))
        self.assertEqual(self.options_file(), (2, []))
        out = self.run_dm(cfg, 'start', 'sleep:300', 'app:20', 'steampath:20:1', 'sleep:500', 'end')
        self.assertEqual(self.find(out, 'app')['steam_path'], 2)       # read back from options.bin at start-up
        self.assertEqual(self.options_file(), (1, []))
        # An older install (no options.bin) keeps Z:\<folder>: UNSET.
        (self.game_dir() / '.ps5steam/options.bin').unlink()
        self.assertEqual(self.find(self.run_dm(cfg, 'start', 'sleep:300', 'app:20', 'end'), 'app')['steam_path'], 0)

    def test_l2_dlc_overlaying_a_base_file_queues_a_repair_that_brings_the_base_file_back(self):
        over = Depot(self.crypt, 402, 4446, KEY401, [('data/level1.bin', payload(100 * 1024, 'dlc-level1')), ('dlc2/extra.pak', payload(20 * 1024, 'x2'))])
        c = self.cdn(self.v1, over)
        cfg = self.config('c.txt', [(20, 1001, 'Gra_20', [(self.v1, 0, '-', ''), (over, 41, '-', '')])], [c.port], ['ownsapp 41'])
        self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        g = self.game_dir()
        self.assertEqual((g / 'data/level1.bin').read_bytes(), over.files['data/level1.bin'])   # the later depot wins the path
        out = self.run_dm(cfg, 'start', 'login', 'dlcset:20:41:0', 'wait:20:4:60000', 'sleep:500', 'wait:20:4:60000', 'status', 'end')
        ops = [(e['op'], e['state']) for e in self.find(out, 'status')['entries'] if e['appid'] == 20]
        self.assertEqual(ops[-2:], [(UPDATE, DONE), (VERIFY, DONE)])   # "Sprawdź pliki" queued by the removal
        self.assertFalse((g / 'dlc2/extra.pak').exists())
        self.assertEqual((g / 'data/level1.bin').read_bytes(), self.level1)   # the base depot's version is back

    def test_l2_new_manifest_takes_the_installed_folder_spelling(self):
        lower = Depot(self.crypt, 201, 1113, KEY201, [('game.exe', self.exe_v1), ('Data/level1.bin', self.level1), ('data/level3.bin', payload(9000, 'l3'))])
        c = self.cdn(self.v1, lower, self.dlc401)
        cfg1 = self.config('v1.txt', self.game20(self.v1), [c.port])
        cfg3 = self.config('v3.txt', [(20, 1003, 'Gra_20', [(lower, 0, '-', ''), (self.dlc401, 40, '-', '')])], [c.port])
        self.run_dm(cfg1, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        c.reset()
        out = self.run_dm(cfg3, 'start', 'login', 'update:20', 'wait:20:4:60000', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        g = self.game_dir()
        names = sorted(p.name for p in g.iterdir() if not p.name.startswith('.'))
        self.assertIn('data', names); self.assertNotIn('Data', names)   # one folder "data", as installed (no "Data" next to it)
        self.assertEqual((g / 'data/level1.bin').read_bytes(), self.level1)
        self.assertEqual(len(list((g / 'data').iterdir())), 2)          # level1 + level3 (empty.txt left with v1)
        self.assertEqual(c.chunk_requests(201), len(lower.refs['data/level3.bin']))   # level1 kept, not downloaded again

class DownloadThroughputBenchmark(unittest.TestCase):
    """Host throughput of the chunk pipeline (fake TLS CDN on 127.0.0.1, -O2 without sanitizers): 32 chunks of
    1 MiB (VZa/VSZa/PK mix), with and without 30 ms per request. Reported, only a loose lower bound is asserted
    (the CDN fake itself is Python). Before/after numbers: docs/DOWNLOADS.md section 4."""
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        work = Path(cls.tmp.name)
        source, archive = network_deps.build(host=True)
        build = work / 'build'; build.mkdir()
        config_text(build)
        trust = build / 'trust.c'
        trust.write_text('#include <stddef.h>\nstatic const unsigned char pem[]=' + json.dumps((ROOT / 'config/server-ca.pem').read_text()) +
                         ';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        cls.exe = build / 'dm_fast'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread', '-DPS5PCGL_MAPPED_BUFFERS=1', '-I', str(build),
                        '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-DSTEAM_TRANSPORT_TEST=1',
                        '-DSTEAM_CDN_TEST=1', '-DDOWNLOAD_MANAGER_TEST=1', '-DINSTALL_STORE_TEST=1', str(trust),
                        str(ROOT / 'tests/download_manager_harness.c'), str(ROOT / 'tests/download_manager_fake.c'), str(ROOT / 'tests/native_adapter_fake.c'),
                        str(ROOT / 'tests/sgdb_fake.c'), *[str(ROOT / 'src' / f) for f in NET + DM], str(archive), '-o', str(cls.exe)], check=True)
        crypt_dir = work / 'crypt'; crypt_dir.mkdir()
        cls.crypt = ChunkHarness(crypt_dir, sanitize=False)
        cls.mib = 32
        cls.depot = Depot(cls.crypt, 201, 1111, KEY201, [('big.pak', payload(cls.mib << 20, 'bench'), 1 << 20)])

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def measure(self, delay, env):
        with tempfile.TemporaryDirectory(dir=self.tmp.name) as t:
            work = Path(t)
            for d in ['state', 'net', 'data', 'mnt/usb0', 'prospero', 'homebrew']:
                (work / d).mkdir(parents=True, mode=0o700)
            cdn = Cdn(); cdn.add(self.depot); cdn.delay = delay
            try:
                cfg = work / 'c.txt'; write_config(cfg, [(20, 1001, 'Gra_20', [(self.depot, 0, '-', '')])], [cdn.port])
                p = subprocess.Popen([str(self.exe), str(work), 'testcfg:100:20000:0', 'config:%s' % cfg, 'start', 'login', 'install:20:1',
                                      'wait:20:4:600000', 'end'], stdout=subprocess.PIPE, text=True,
                                     env={**ENV, 'DM_FAKE_CONFIG': str(cfg), **env})
                t0 = t1 = None; lines = []
                for line in p.stdout:
                    x = json.loads(line); lines.append(x)
                    if x['cmd'] == 'install': t0 = time.monotonic()
                    if x['cmd'] == 'wait': t1 = time.monotonic()
                self.assertEqual(p.wait(timeout=600), 0)
            finally:
                cdn.close()
            self.assertEqual([x['state'] for x in lines if x['cmd'] == 'wait'], [DONE])
            self.assertEqual(lines[-1]['memory_current'], 0)
            self.assertEqual((work / 'data/ps5pcgamelauncher/games/steam-20/big.pak').read_bytes(), self.depot.files['big.pak'])
            return self.mib * 1.048576 / (t1 - t0)

    def test_pipeline_throughput_is_reported(self):
        rates = {}
        for delay in (0.0, 0.03):
            for name, env in (('1 fetcher/1 processor', {'DM_CONNECTIONS': '1', 'DM_PROCESSORS': '1'}), ('default (16/8)', {})):
                rates['%s, %d ms/request' % (name, delay * 1000)] = round(self.measure(delay, env), 1)
        print('\ndownload pipeline throughput (MB/s, host -O2, %d x 1 MiB chunks):' % self.mib, rates, file=sys.stderr)
        for v in rates.values():
            self.assertGreater(v, 1.0)

if __name__ == '__main__':
    unittest.main()
