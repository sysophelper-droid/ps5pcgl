"""Epic Games install / update / verify / uninstall / Epic Cloud through the download manager (docs/EPIC_INSTALL.md,
src/epic_install.c + epic_store.c + epic_games.c + download_manager.c): the production queue, install record, storage
targets and install store, the launcher assets/v2 API, manifests and chunks from a fake Epic CDN (two mirrors, signed
manifest query), DLC with its own manifest installed into the game's folder, journal resume after a crash, differential
update, "Sprawdź pliki" with repair, account gating, publisher-launcher games, Epic Cloud before/after a session with
the conflict decision. Everything is local: one threaded TLS fake (throwaway CA + leaf for every pinned name; every TLS
session is redirected to 127.0.0.1 while SNI and verification keep the names). Manifests and chunks come from the
independent Python writers of tests/test_epic_manifest.py and tests/test_epic_chunk.py (Legendary layout); Cloud saves
from tests/test_epic_cloud.py. ASan/UBSan harness; the managed memory counter returns to 0."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.parse
import zlib

from tests.test_download_manager import NET, DM, config_text
from tests.test_epic_manifest import Manifest, chunk_path as manifest_chunk_path, mkfile
from tests.test_epic_chunk import chunk as make_chunk, rolling
from tests.test_epic_cloud import (FakeServer, Cloud, response, build_save, ACCT, APP, TOKEN, HOST as STORAGE_HOST,
                                   LINK_HOST)

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1',
       'EPIC_TEST_TOKEN': TOKEN, 'EPIC_TEST_ACCOUNT': ACCT}
LAUNCHER = 'launcher-public-service-prod06.ol.epicgames.com'
CDN_A, CDN_B = 'download.epicgames.com', 'fastly-download.epicgames.com'
HOSTS = [LAUNCHER, CDN_A, CDN_B, STORAGE_HOST, LINK_HOST]
EPIC = 1 << 28
GAME, DLC, THIRD, UNKNOWN = EPIC + 1, EPIC + 2, EPIC + 3, EPIC + 4
NS, CAT, DLC_CAT, THIRD_CAT = 'a' * 32, 'c' * 32, 'd' * 32, 'e' * 32
F_DLC, F_THIRD, F_OFFLINE, F_OFFLINE_KNOWN, F_CLOUD, F_ASSET, F_META = 1, 2, 4, 8, 32, 64, 128
QUEUED, RUNNING, PAUSED, WAITING, DONE, FAILED, CANCELLED = range(7)
ERR_OFFLINE, ERR_NO_DEPOTS = 1, 5
INTERNAL = 1
CLOUD_RUNNING, CLOUD_DECISION, CLOUD_DONE, CLOUD_FAILED = 1, 2, 3, 4
WINDOW = 64 * 1024


def payload(n, seed):
    out, x = bytearray(), hashlib.sha256(seed.encode()).digest()
    while len(out) < n:
        x = hashlib.sha256(x).digest(); out += x * 8
    return bytes(out[:n])


class Build:
    """One Epic build: files packed into WINDOW-sized chunks (Legendary layout: parts of consecutive files share
    windows), the binary manifest v18 and the chunk files, keyed by their CDN path (ChunksV4/..)."""
    def __init__(self, app, files, version='1.0.0', exe='Bin/Game.exe', seed=0, bad_sha=None):
        self.app, self.files, self.version = app, dict(files), version
        chunks, parts, cur, guid_n = [], [], b'', 0
        for name, data in files:
            fp, pos = [], 0
            while pos < len(data):
                if not chunks or len(cur) == WINDOW:
                    if chunks: chunks[-1]['data'] = cur
                    guid_n += 1
                    chunks.append({'guid': (0x5000 + seed * 4096 + guid_n, 0xABCD0000 | seed, guid_n * 3, 0xE000 + guid_n)}); cur = b''
                take = min(len(data) - pos, WINDOW - len(cur))
                fp.append((chunks[-1]['guid'], len(cur), take)); cur += data[pos:pos + take]; pos += take
            parts.append(fp)
        if chunks: chunks[-1]['data'] = cur
        self.chunks = {}
        mchunks = []
        for c in chunks:
            raw, plain = make_chunk(c['data'], guid=c['guid'], version=3, window=WINDOW)
            d = dict(guid=c['guid'], hash=rolling(plain), sha=hashlib.sha1(plain).digest(),
                     group=(zlib.crc32(struct.pack('<IIII', *c['guid'])) & 0xffffffff) % 100, window=WINDOW, file_size=len(raw))
            mchunks.append(d); self.chunks[manifest_chunk_path(18, d)] = raw
        mfiles = [mkfile(name, fp, sha=hashlib.sha1(data + (b'x' if name == bad_sha else b'')).digest()) for (name, data), fp in zip(files, parts)]
        self.manifest = Manifest(version=18, app_name=app, build_version=version, launch_exe=exe, launch_command='-nosplash',
                                 chunks=mchunks, files=mfiles).build()
        self.sha = hashlib.sha1(self.manifest).hexdigest()
        self.chunk_of = {}   # file name -> chunk paths it uses
        for (name, _), fp in zip(files, parts):
            self.chunk_of[name] = sorted({manifest_chunk_path(18, next(m for m in mchunks if m['guid'] == g)) for g, _, _ in fp})


class FakeEpic(FakeServer):
    """Launcher assets/v2 + two CDN mirrors (+ the Epic Cloud fake of test_epic_cloud for datastorage and links)."""
    def __init__(self, certs, cloud=None):
        self.builds = {}         # appName -> Build
        self.requests = []       # (host, method, path, query)
        self.probes = []
        self.probe_delay = {}
        self.cdn_faults = []     # (host, path prefix, status) consumed once each
        self.delay = 0.0
        self.refuse = set()      # appNames the assets API answers 403
        self.old = []            # earlier builds whose chunks the CDN still serves
        self.mlock = threading.Lock()
        super().__init__(certs, cloud or Cloud())

    def assets(self, app):
        b = self.builds[app]; base = '/Builds/Org/o-test/%s/default' % app
        man = lambda host: {'uri': 'https://%s%s/%s.manifest' % (host, base, b.version), 'queryParams': [{'name': 'ak_token', 'value': 'sig-%s' % app}]}
        return {'elements': [{'appName': app, 'labelName': 'Live', 'buildVersion': b.version, 'hash': b.sha,
                              'manifests': [man(CDN_A), man(CDN_B)]}]}

    def handle(self, tls, method, target, headers, body):
        host = headers.get('host')
        if host not in (LAUNCHER, CDN_A, CDN_B):
            return super().handle(tls, method, target, headers, body)
        path, _, query = target.partition('?')
        with self.mlock:
            probe = 'range' in headers
            records = self.probes if probe else self.requests
            records.append((host, method, path, query, headers.get('authorization')))
            fault = next((f for f in self.cdn_faults if not probe and f[0] == host and path.startswith(f[1])), None)
            if fault: self.cdn_faults.remove(fault)
        if fault: return tls.sendall(response(fault[2], b'busy', ['Connection: close'], reason='Busy'))
        if host == LAUNCHER:
            parts = path.split('/')
            # /launcher/api/public/assets/v2/platform/Windows/namespace/{ns}/catalogItem/{cat}/app/{app}/label/Live
            if len(parts) != 16 or parts[5:8] != ['v2', 'platform', 'Windows'] or headers.get('authorization') != 'bearer ' + TOKEN:
                return tls.sendall(response(401, b'{}', ['Connection: close']))
            app = parts[13]
            if app in self.refuse or app not in self.builds: return tls.sendall(response(403 if app in self.refuse else 404, b'{}', ['Connection: close']))
            return tls.sendall(response(200, json.dumps(self.assets(app)).encode(), ['Content-Type: application/json', 'Connection: close']))
        delay = self.probe_delay.get(host, 0) if probe else self.delay
        if delay and '/Chunks' in path: time.sleep(delay)
        for app, b in self.builds.items():
            base = '/Builds/Org/o-test/%s/default/' % app
            if not path.startswith(base): continue
            rel = path[len(base):]
            if rel == '%s.manifest' % b.version:
                if urllib.parse.parse_qs(query).get('ak_token') != ['sig-%s' % app]: return tls.sendall(response(403, b'', ['Connection: close']))
                return tls.sendall(response(200, b.manifest, ['Connection: close']))
            for other in [b] + [x for x in self.old if x.app == app]:
                if rel in other.chunks: return tls.sendall(response(200, other.chunks[rel], ['Connection: close']))
        return tls.sendall(response(404, b'', ['Connection: close']))

    def chunk_gets(self, host=None):
        return [p.split('/default/', 1)[1] for h, m, p, q, a in self.requests if '/Chunks' in p and (host is None or h == host)]


def make_certs(work):
    openssl = shutil.which('openssl') or '/usr/bin/openssl'
    run = lambda *a: subprocess.run([openssl, *a], check=True, capture_output=True, cwd=work)
    run('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', 'ca.key')
    (work / 'ca.ext').write_text('basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n')
    run('req', '-new', '-key', 'ca.key', '-subj', '/CN=Epic install test CA', '-out', 'ca.csr')
    run('x509', '-req', '-in', 'ca.csr', '-signkey', 'ca.key', '-days', '30', '-sha256', '-extfile', 'ca.ext', '-out', 'ca.pem')
    run('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', 'leaf.key')
    (work / 'leaf.ext').write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=' +
                                   ','.join('DNS:' + h for h in HOSTS) + '\n')
    run('req', '-new', '-key', 'leaf.key', '-subj', '/CN=' + LAUNCHER, '-out', 'leaf.csr')
    run('x509', '-req', '-in', 'leaf.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key', '-set_serial', '7001', '-days', '30', '-sha256', '-extfile', 'leaf.ext', '-out', 'leaf.pem')


class EpicInstallTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        work = Path(cls.tmp.name)
        source, archive = network_deps.build(host=True)
        build = work / 'build'; build.mkdir()
        config_text(build)
        cls.certs = work / 'certs'; cls.certs.mkdir(); make_certs(cls.certs)
        trust = build / 'trust.c'
        trust.write_text('#include <stddef.h>\nstatic const unsigned char pem[]=' + json.dumps((cls.certs / 'ca.pem').read_text()) +
                         ';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        cls.exe = build / 'epic_dm_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-pthread', '-DPS5PCGL_MAPPED_BUFFERS=1', '-I', str(build), '-I', str(ROOT / 'src'),
                        '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-DSTEAM_TRANSPORT_TEST=1', '-DSTEAM_CDN_TEST=1',
                        '-DDOWNLOAD_MANAGER_TEST=1', '-DINSTALL_STORE_TEST=1', '-DEPIC_INSTALL_TEST=1', str(trust), str(ROOT / 'tests/download_manager_harness.c'),
                        str(ROOT / 'tests/download_manager_fake.c'), str(ROOT / 'tests/native_adapter_fake.c'), str(ROOT / 'tests/sgdb_fake.c'),
                        *[str(ROOT / 'src' / f) for f in NET + DM], str(archive), '-o', str(cls.exe)], check=True)
        exe = payload(300 * 1024, 'exe')
        cls.v1 = Build('Sugar', [('Bin/Game.exe', exe), ('Content/data.pak', payload(200 * 1024, 'data')), ('Content/empty.txt', b''),
                                 ('Engine/EOSSDK-Win64-Shipping.dll', payload(10 * 1024, 'eos')), ('Content/old.pak', payload(50 * 1024, 'old'))])
        cls.dlc1 = Build('SugarDlc', [('DLC/extra.pak', payload(100 * 1024, 'dlc'))], version='1.0-dlc', exe='', seed=7)
        # v2: Game.exe patched, data.pak unchanged, old.pak removed, new.pak added.
        cls.v2 = Build('Sugar', [('Bin/Game.exe', exe[:100000] + payload(20000, 'patch') + exe[120000:]), ('Content/data.pak', payload(200 * 1024, 'data')),
                                 ('Content/empty.txt', b''), ('Engine/EOSSDK-Win64-Shipping.dll', payload(10 * 1024, 'eos')),
                                 ('Content/new.pak', payload(40 * 1024, 'new'))], version='2.0.0', seed=2)
        cls.many = Build('Sugar', [('Bin/Game.exe', payload(40 * WINDOW, 'many'))], version='1.5.0', seed=3)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        for d in ['state', 'net', 'data', 'mnt/usb0', 'prospero', 'homebrew']:
            (self.work / d).mkdir(parents=True, mode=0o700)
        os.chmod(self.work / 'state', 0o700); os.chmod(self.work / 'net', 0o700)
        self.srv = None
        cfg = self.work / 'fake.txt'; cfg.write_text('')
        self.cfg = cfg
        self.facts = self.work / 'facts.tsv'
        self.write_facts()

    def tearDown(self):
        if self.srv: self.srv.close()

    def write_facts(self, cloud='-', offline=0):
        rows = [(GAME, 0, F_ASSET | F_META | F_CLOUD * (cloud != '-') | offline, 0, 'Sugar', NS, CAT, '1.0.0', cloud, '-', '-', '-epicforce'),
                (DLC, GAME, F_ASSET | F_META | F_DLC, 0, 'SugarDlc', NS, DLC_CAT, '1.0-dlc', '-', '-', '-', '-'),
                (THIRD, 0, F_ASSET | F_META | F_THIRD, 1, 'Ubi', NS, THIRD_CAT, '1', '-', '-', '-', '-')]
        self.facts.write_text(''.join('\t'.join(map(str, r)) + '\n' for r in rows))

    def server(self, *builds):
        self.srv = FakeEpic(self.certs)
        for b in builds: self.srv.builds[b.app] = b
        return self.srv

    def run_dm(self, *cmds, check_end=True, env=None):
        args = [str(self.exe), str(self.work), 'testcfg:100:3000:0', 'config:%s' % self.cfg, 'connect:%d' % self.srv.port, 'epicon',
                'epicfacts:%s' % self.facts, *cmds]
        r = subprocess.run(args, capture_output=True, text=True, env={**ENV, 'DM_FAKE_CONFIG': str(self.cfg), **(env or {})}, timeout=300)
        self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-8000:])
        self.assertNotIn('runtime error', r.stderr)
        lines = [json.loads(x) for x in r.stdout.splitlines()]
        self.last_stderr = r.stderr
        if check_end:
            self.assertEqual(lines[-1]['cmd'], 'end'); self.assertEqual(lines[-1]['memory_current'], 0); self.assertEqual(lines[-1]['diag_bad'], 0)
        for secret in (TOKEN, 'sig-Sugar', ACCT):   # nothing secret reaches stdout/stderr
            self.assertNotIn(secret, r.stdout + r.stderr)
        return lines

    def find(self, lines, cmd, n=0): return [x for x in lines if x['cmd'] == cmd][n]

    def game(self, appid=GAME, root='data'): return self.work / root / 'ps5pcgamelauncher/games' / ('epic-%d' % (appid - EPIC))

    def assert_files(self, build, appid=GAME):
        for name, data in build.files.items():
            self.assertEqual((self.game(appid) / name).read_bytes(), data, name)

    # ------------------------------------------------------------------ install
    def test_install_game_with_dlc_mirror_failover_and_launch_facts(self):
        srv = self.server(self.v1, self.dlc1)
        # The first two chunk requests to mirror A fail: those chunks come from mirror B.
        srv.cdn_faults = [(CDN_A, '/Builds/Org/o-test/Sugar/default/Chunks', 503), (CDN_A, '/Builds/Org/o-test/Sugar/default/Chunks', 503)]
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'app:%d' % GAME,
                          'epicinfo:%d' % GAME, 'table', 'end')
        w = self.find(out, 'wait')
        self.assertEqual(w['state'], DONE, w)
        self.assertEqual(w['bytes_done'], w['bytes_total'])
        self.assertEqual(w['bytes_total'], sum(len(c) for c in self.v1.chunks.values()) + sum(len(c) for c in self.dlc1.chunks.values()))
        self.assert_files(self.v1); self.assert_files(self.dlc1)
        g = self.game()
        meta = sorted(p.name for p in (g / '.ps5steam').iterdir())
        for name in ['install.rec', 'epic-game.bin', 'epic-manifest-%d.bin' % GAME, 'epic-manifest-%d.bin' % DLC]: self.assertIn(name, meta)
        self.assertFalse([n for n in meta if n.startswith(('epic-journal', 'epic-stage', 'commit-', 'epic-direct'))], meta)   # journal, staging, markers gone
        app = self.find(out, 'app')
        self.assertEqual((app['install_state'], app['target']), (4, INTERNAL))
        info = self.find(out, 'epicinfo')
        self.assertEqual((info['rc'], info['exe'], info['command'], info['build'], info['dlc']), (0, 'Bin/Game.exe', '-nosplash', '1.0.0', [DLC]))
        self.assertEqual(info['eos'] & 1, 1)   # EOSSDK-Win64-Shipping.dll: the details screen shows "Wymaga Epic Online Services"
        self.assertEqual(info['state_eos'] & 1, 1)
        self.assertIn([GAME, INTERNAL, 4, 0], self.find(out, 'table')['entries'])
        # The assets API saw the launcher token for the game and its DLC; manifests were fetched with the signed query.
        assets = [(p, a) for h, m, p, q, a in srv.requests if h == LAUNCHER]
        self.assertEqual(sorted(p.split('/')[13] for p, _ in assets), ['Sugar', 'SugarDlc'])
        self.assertTrue(all(a == 'bearer ' + TOKEN for _, a in assets))
        manifests = [(h, q) for h, m, p, q, a in srv.requests if p.endswith('.manifest')]
        self.assertTrue(all(q == 'ak_token=sig-' + p for (h, q), p in zip(manifests, ['Sugar', 'SugarDlc'])), manifests)
        # Every chunk once, plus the refused tries on mirror A (0–2: which worker starts on mirror A and a worker that met a refusal staying on
        # mirror B for its next chunks of the block — 2026-10-28 block assignment).
        gets = srv.chunk_gets()
        self.assertIn(len(gets) - len(self.v1.chunks) - len(self.dlc1.chunks), (0, 1, 2))
        self.assertEqual(len(set(gets)), len(self.v1.chunks) + len(self.dlc1.chunks))
        self.assertEqual(list((g / '.ps5steam/staging').iterdir()), [])

    def test_resume_after_crash_downloads_only_missing_chunks(self):
        srv = self.server(self.many, self.dlc1)
        srv.builds['Sugar'] = self.many
        srv.delay = 0.25
        total = len(self.many.chunks) + len(self.dlc1.chunks)
        # Two connections, 40 chunks of 0.25 s each: the journal (every 2 s) is written before the crash at ~4 s.
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'bytes:%d:%d:60000' % (GAME, sum(len(c) for c in self.many.chunks.values()) // 3),
                          'sleep:2200', 'crash', check_end=False, env={'DM_CONNECTIONS': '2'})
        self.assertEqual(self.find(out, 'bytes')['rc'], 0)
        first = len(srv.chunk_gets())
        self.assertTrue((self.game() / ('.ps5steam/epic-journal-%d.bin' % GAME)).exists())
        srv.delay = 0
        out = self.run_dm('epicready:1', 'start', 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        second = len(srv.chunk_gets()) - first
        self.assertLess(second, total - 5)          # the journal kept what the first run stored
        self.assertGreaterEqual(first + second, total)
        self.assert_files(self.many); self.assert_files(self.dlc1)
        self.assertFalse((self.game() / ('.ps5steam/epic-journal-%d.bin' % GAME)).exists())

    def test_fresh_install_writes_in_place_and_resumes_after_crash(self):
        """Direct write (2026-10-28, God of War: /data creates ~85 files/s): a first install writes every file straight to
        its final name (no staging folder, no renames at the commit); the journal and the 'epic-direct-<pkg>' marker let a
        crashed run continue with the files in place."""
        srv = self.server(self.many, self.dlc1)
        srv.builds['Sugar'] = self.many
        srv.delay = 0.25
        total = len(self.many.chunks) + len(self.dlc1.chunks)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'bytes:%d:%d:60000' % (GAME, sum(len(c) for c in self.many.chunks.values()) // 3),
                          'sleep:2200', 'crash', check_end=False, env={'DM_CONNECTIONS': '2'})
        first = len(srv.chunk_gets())
        meta = self.game() / '.ps5steam'
        self.assertTrue((meta / ('epic-direct-%d' % GAME)).is_file())
        self.assertTrue((meta / ('epic-journal-%d.bin' % GAME)).is_file())
        self.assertFalse((meta / ('epic-stage-%d' % GAME)).exists())             # nothing staged
        exe = self.game() / 'Bin/Game.exe'
        self.assertTrue(exe.is_file() and exe.stat().st_size > 0)                 # the data is already in place
        srv.delay = 0
        out = self.run_dm('epicready:1', 'start', 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        second = len(srv.chunk_gets()) - first
        self.assertLess(second, total - 5)
        self.assertGreaterEqual(first + second, total)
        self.assert_files(self.many); self.assert_files(self.dlc1)
        self.assertFalse([n.name for n in meta.iterdir() if n.name.startswith(('epic-journal', 'epic-stage', 'commit-', 'epic-direct'))])

    def test_staging_of_an_older_build_resumes_staged(self):
        """A crashed install staged by an older build (flat '<stage>/<file>' or 's<file/512>', no 'epic-direct' marker)
        keeps staging: its files move into '<stage>/m<file%256>/<file>' and the install resumes instead of starting over."""
        srv = self.server(self.many, self.dlc1)
        srv.builds['Sugar'] = self.many
        srv.delay = 0.25
        total = len(self.many.chunks) + len(self.dlc1.chunks)
        self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'bytes:%d:%d:60000' % (GAME, sum(len(c) for c in self.many.chunks.values()) // 3),
                    'sleep:2200', 'crash', check_end=False, env={'DM_CONNECTIONS': '2'})
        first = len(srv.chunk_gets())
        meta = self.game() / '.ps5steam'
        stage = meta / ('epic-stage-%d' % GAME)
        (meta / ('epic-direct-%d' % GAME)).unlink()            # as an older build left it: the data staged flat
        stage.mkdir()
        (self.game() / 'Bin/Game.exe').rename(stage / '0')
        srv.delay = 0
        out = self.run_dm('epicready:1', 'start', 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        second = len(srv.chunk_gets()) - first
        self.assertLess(second, total - 5)          # the flat file was kept, not downloaded again
        self.assert_files(self.many); self.assert_files(self.dlc1)
        self.assertFalse(stage.exists())

    def test_update_stays_staged_and_sharded_until_the_commit(self):
        """An update (stored manifest of the installed version) keeps staging: the installed files stay untouched until
        every new file verified (atomic replace); staged files live in '<stage>/m<file%256>/<file>'."""
        srv = self.server(self.v1, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        srv.old = [self.v1]; srv.builds['Sugar'] = self.many; srv.delay = 0.25
        self.run_dm('epicready:1', 'start', 'update:%d' % GAME, 'bytes:%d:%d:60000' % (GAME, sum(len(c) for c in self.many.chunks.values()) // 3),
                    'sleep:2200', 'crash', check_end=False, env={'DM_CONNECTIONS': '2'})
        meta = self.game() / '.ps5steam'
        self.assertFalse((meta / ('epic-direct-%d' % GAME)).exists())
        self.assertEqual((self.game() / 'Bin/Game.exe').read_bytes(), self.v1.files['Bin/Game.exe'])   # installed file untouched
        stage = meta / ('epic-stage-%d' % GAME)
        shards = [d for d in stage.iterdir() if d.is_dir()]
        self.assertTrue(shards and all(d.name[0] == 'm' and d.name[1:].isdigit() for d in shards))
        for d in shards:
            self.assertTrue(all(int(f.name) % 256 == int(d.name[1:]) for f in d.iterdir()))
        self.assertFalse([f for f in stage.iterdir() if f.is_file()])
        srv.delay = 0
        out = self.run_dm('epicready:1', 'start', 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assert_files(self.many); self.assert_files(self.dlc1)
        self.assertFalse(stage.exists())

    def test_fresh_game_and_dlc_sharing_a_name_keep_the_later_package(self):
        """Base + DLC installed fresh together, both writing 'Content/shared.pak' (the DLC's name in another case): names
        another package lists stay staged and the later package's commit replaces them (as before direct write); the
        rest goes in place. A power loss after the game's commit marker resumes the commit."""
        base = Build('Sugar', [('Bin/Game.exe', payload(90 * 1024, 'b-exe')), ('Content/shared.pak', payload(30 * 1024, 'b-shared'))], seed=12)
        dlc = Build('SugarDlc', [('content/Shared.pak', payload(20 * 1024, 'd-shared')), ('DLC/own.pak', payload(10 * 1024, 'd-own'))],
                    version='1.0-dlc', exe='', seed=13)
        srv = self.server(base, dlc)
        self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), check_end=False,
                    env={'EPIC_TEST_EXIT_AFTER_MARK': str(GAME)})
        meta = self.game() / '.ps5steam'
        self.assertTrue((meta / ('commit-%d' % GAME)).exists())
        staged = [f for f in (meta / ('epic-stage-%d' % GAME)).rglob('*') if f.is_file()]
        self.assertEqual([f.read_bytes() for f in staged], [base.files['Content/shared.pak']])   # only the shared name staged
        self.assertEqual((self.game() / 'Bin/Game.exe').read_bytes(), base.files['Bin/Game.exe'])  # in place before the commit
        out = self.run_dm('epicready:1', 'start', 'wait:%d:%d:60000' % (GAME, DONE), 'app:%d' % GAME, 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(self.find(out, 'app')['install_state'], 4)
        self.assertEqual((self.game() / 'Bin/Game.exe').read_bytes(), base.files['Bin/Game.exe'])
        self.assertEqual((self.game() / 'DLC/own.pak').read_bytes(), dlc.files['DLC/own.pak'])
        names = [n for n in os.listdir(self.game() / 'Content') if n.lower() == 'shared.pak']
        self.assertEqual(len(names), 1, names)
        self.assertEqual((self.game() / 'Content' / names[0]).read_bytes(), dlc.files['content/Shared.pak'])   # the later package wins
        self.assertFalse([n.name for n in meta.iterdir() if n.name.startswith(('epic-journal', 'epic-stage', 'commit-', 'epic-direct'))])

    def test_update_check_and_differential_update(self):
        srv = self.server(self.v1, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        data_inode = (self.game() / 'Content/data.pak').stat().st_ino
        srv.old = [self.v1]; srv.builds['Sugar'] = self.v2
        before = len(srv.chunk_gets())
        out = self.run_dm('epicready:1', 'start', 'check:%d' % GAME, 'sleep:1500', 'app:%d' % GAME, 'update:%d' % GAME,
                          'wait:%d:%d:60000' % (GAME, DONE), 'app:%d' % GAME, 'epicinfo:%d' % GAME, 'end')
        self.assertEqual(self.find(out, 'app')['update'], 2)         # DL_UPDATE_AVAILABLE from the assets API
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(self.find(out, 'app', 1)['update'], 1)
        self.assert_files(self.v2); self.assert_files(self.dlc1)
        self.assertFalse((self.game() / 'Content/old.pak').exists())
        self.assertEqual((self.game() / 'Content/data.pak').stat().st_ino, data_inode)   # unchanged file kept as it was
        fetched = srv.chunk_gets()[before:]
        needed = set(self.v2.chunk_of['Bin/Game.exe']) | set(self.v2.chunk_of['Content/new.pak'])
        self.assertEqual(set(fetched), needed)
        self.assertLess(len(fetched), len(self.v2.chunks))
        self.assertEqual(self.find(out, 'epicinfo')['build'], '2.0.0')

    def test_verify_repairs_only_damaged_files(self):
        srv = self.server(self.v1, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        pak = self.game() / 'Content/data.pak'
        raw = bytearray(pak.read_bytes()); raw[5000] ^= 0xFF; pak.write_bytes(bytes(raw))
        (self.game() / 'DLC/extra.pak').unlink()
        before = len(srv.chunk_gets())
        out = self.run_dm('epicready:1', 'start', 'verify:%d' % GAME, 'wait:%d:%d:60000' % (GAME, DONE), 'app:%d' % GAME, 'end')
        w = self.find(out, 'wait')
        self.assertEqual(w['state'], DONE, w)
        self.assertEqual(self.find(out, 'app')['install_state'], 4)
        self.assert_files(self.v1); self.assert_files(self.dlc1)
        fetched = set(srv.chunk_gets()[before:])
        self.assertEqual(fetched, set(self.v1.chunk_of['Content/data.pak']) | set(self.dlc1.chunk_of['DLC/extra.pak']))
        # An intact install: nothing downloaded.
        before = len(srv.chunk_gets())
        out = self.run_dm('epicready:1', 'start', 'verify:%d' % GAME, 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(len(srv.chunk_gets()), before)

    def test_file_that_never_verifies_is_retried_three_rounds_then_waits_damaged(self):
        # The manifest's SHA-1 of one file does not match its (valid) chunks: every round downloads that file's chunks
        # again; after EPIC_INSTALL_ROUNDS the entry waits with "Pliki gry są uszkodzone" and nothing is committed.
        bad = Build('Sugar', [('Bin/Game.exe', payload(150 * 1024, 'exe')), ('Content/bad.pak', payload(70 * 1024, 'bad'))], bad_sha='Content/bad.pak', seed=5)
        srv = self.server(bad, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, WAITING), 'pause:%d' % GAME, 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (WAITING, 12), w)
        gets = srv.chunk_gets()
        for path in bad.chunk_of['Content/bad.pak']: self.assertEqual(gets.count(path), 3, path)
        self.assertFalse((self.game() / 'Content/bad.pak').exists())       # a file that never verified is deleted
        # A first install writes in place: the verified file is there, the game is not installed (record not INSTALLED).
        self.assertEqual((self.game() / 'Bin/Game.exe').read_bytes(), bad.files['Bin/Game.exe'])
        self.assertTrue((self.game() / ('.ps5steam/epic-direct-%d' % GAME)).exists())
        self.assertTrue((self.game() / ('.ps5steam/epic-journal-%d.bin' % GAME)).exists())

    def test_power_loss_after_commit_marker_rehashes_written_files(self):
        # Hardening 2026-10-26: the process dies right after the commit marker of the game's package; the written data
        # is then damaged (as unsynced data after a power loss would be). The resumed commit hashes every written file
        # again instead of trusting its presence: the damaged ones are downloaded again, nothing wrong is committed.
        # A first install writes in place (2026-10-28): the damaged files are the game's own.
        srv = self.server(self.v1, self.dlc1)
        self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), check_end=False,
                    env={'EPIC_TEST_EXIT_AFTER_MARK': str(GAME)})
        meta = self.game() / '.ps5steam'
        self.assertTrue((meta / ('commit-%d' % GAME)).exists())
        self.assertFalse((meta / ('epic-stage-%d' % GAME)).exists())
        staged = [self.game() / n for n, d in self.v1.files.items() if d]
        for f in staged:
            raw = bytearray(f.read_bytes()); raw[len(raw) // 2] ^= 0x55; f.write_bytes(bytes(raw))
        before = len(srv.chunk_gets())
        out = self.run_dm('epicready:1', 'start', 'wait:%d:%d:60000' % (GAME, DONE), 'app:%d' % GAME, 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(self.find(out, 'app')['install_state'], 4)
        self.assert_files(self.v1); self.assert_files(self.dlc1)
        self.assertGreater(len(srv.chunk_gets()), before)   # the damaged staged files came again
        self.assertFalse([n.name for n in meta.iterdir() if n.name.startswith(('epic-journal', 'epic-stage', 'commit-', 'epic-direct'))])

    def test_repair_stays_staged(self):
        # "Sprawdź pliki" with a repair (stored manifest + repair mask) keeps staging: the damaged file is replaced only
        # by the commit, never written in place.
        srv = self.server(self.v1, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        pak = self.game() / 'Content/data.pak'
        raw = bytearray(pak.read_bytes()); raw[5000] ^= 0xFF; pak.write_bytes(bytes(raw))
        self.run_dm('epicready:1', 'start', 'verify:%d' % GAME, 'wait:%d:%d:60000' % (GAME, DONE), check_end=False,
                    env={'EPIC_TEST_EXIT_AFTER_MARK': str(GAME)})
        meta = self.game() / '.ps5steam'
        self.assertFalse((meta / ('epic-direct-%d' % GAME)).exists())
        self.assertEqual(pak.read_bytes(), bytes(raw))                       # untouched until the commit
        staged = [f.read_bytes() for f in (meta / ('epic-stage-%d' % GAME)).rglob('*') if f.is_file()]
        self.assertEqual(staged, [self.v1.files['Content/data.pak']])
        out = self.run_dm('epicready:1', 'start', 'wait:%d:%d:60000' % (GAME, DONE), 'app:%d' % GAME, 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        self.assertEqual(self.find(out, 'app')['install_state'], 4)
        self.assert_files(self.v1); self.assert_files(self.dlc1)

    def test_update_turns_file_into_folder_and_folder_into_file(self):
        # Hardening 2026-10-26: removed files go before the new ones move in (with their emptied folders), so a name
        # that was a file becomes a folder ("Content/old.pak/inner.bin") and a folder becomes a file ("Engine").
        srv = self.server(self.v1, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        v3 = Build('Sugar', [('Bin/Game.exe', self.v1.files['Bin/Game.exe']), ('Content/data.pak', self.v1.files['Content/data.pak']),
                             ('Content/old.pak/inner.bin', payload(30 * 1024, 'inner')), ('Engine', payload(5 * 1024, 'engine-file'))],
                   version='3.0.0', seed=9)
        srv.old = [self.v1]; srv.builds['Sugar'] = v3
        out = self.run_dm('epicready:1', 'start', 'update:%d' % GAME, 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE, self.last_stderr[-2000:])
        self.assert_files(v3); self.assert_files(self.dlc1)
        self.assertTrue((self.game() / 'Engine').is_file())
        self.assertFalse((self.game() / 'Content/empty.txt').exists())

    def test_reserved_metadata_names_in_a_manifest_are_refused(self):
        # Hardening 2026-10-26: a manifest naming ".ps5steam/..." (the install's own metadata) is refused like Steam's
        # INSTALL_PLAN_RESERVED: nothing overwrites the install record.
        evil = Build('Sugar', [('Bin/Game.exe', payload(20 * 1024, 'x')), ('.ps5steam/install.rec', payload(1024, 'rec'))], seed=11)
        srv = self.server(evil, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, FAILED), 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (FAILED, 10), w)   # DL_ERR_PLAN
        rec = self.game() / '.ps5steam/install.rec'
        self.assertTrue(not rec.exists() or rec.read_bytes() != evil.files['.ps5steam/install.rec'])
        self.assertFalse((self.game() / 'Bin/Game.exe').exists())

    def test_refused_token_waits_for_the_account_instead_of_failing(self):
        # Hardening 2026-10-26: assets/v2 answering 401 means the token was refused (expired early, revoked), not that
        # the game is not owned: the entry waits (offline) and the DLC is not dropped.
        srv = self.server(self.v1, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:20000' % (GAME, WAITING), 'pause:%d' % GAME, 'end',
                          env={'EPIC_TEST_TOKEN': 'eg1~expired.token-value'})
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (WAITING, ERR_OFFLINE), w)
        self.assertEqual(w.get('skipped', 0), 0)
        self.assertFalse([1 for h, m, p, q, a in srv.requests if '/Chunks' in p or p.endswith('.manifest')])

    # ------------------------------------------------------------------ gating, refusals, cancel, uninstall
    def test_account_gate_publisher_games_unknown_games_and_disabled_epic(self):
        srv = self.server(self.v1, self.dlc1)
        out = self.run_dm('epicready:0', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:5000' % (GAME, WAITING),
                          'install:%d:%d' % (THIRD, INTERNAL), 'install:%d:%d' % (UNKNOWN, INTERNAL), 'epicready:1',
                          'wait:%d:%d:60000' % (GAME, DONE), 'wait:%d:%d:20000' % (THIRD, FAILED), 'wait:%d:%d:20000' % (UNKNOWN, WAITING), 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['error']), (WAITING, ERR_OFFLINE))
        self.assertEqual(self.find(out, 'wait', 1)['state'], DONE)
        t = self.find(out, 'wait', 2)
        self.assertEqual((t['state'], t['error']), (FAILED, ERR_NO_DEPOTS))   # needs its publisher's launcher
        u = self.find(out, 'wait', 3)
        self.assertEqual((u['state'], u['error']), (WAITING, ERR_OFFLINE))   # not in the synchronized library (yet)
        self.assertFalse(self.game(THIRD).exists())
        # Without DownloadConfig.epic, Epic games stay refused (ENOTSUP) exactly as before.
        r = subprocess.run([str(self.exe), str(self.work), 'testcfg:100:3000:0', 'config:%s' % self.cfg, 'start',
                            'install:%d:%d' % (GAME + 10, INTERNAL), 'end'], capture_output=True, text=True, env={**ENV, 'DM_FAKE_CONFIG': str(self.cfg)}, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        self.assertEqual([json.loads(x) for x in r.stdout.splitlines() if '"install"' in x][0]['errno'], 45)   # ENOTSUP (macOS)

    def test_cancel_fresh_install_removes_folder_and_uninstall_after_install(self):
        srv = self.server(self.many, self.dlc1)
        srv.delay = 0.08
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'bytes:%d:%d:60000' % (GAME, 2 * WINDOW),
                          'cancel:%d' % GAME, 'wait:%d:%d:30000' % (GAME, CANCELLED), 'sleep:300', 'end')
        self.assertEqual(self.find(out, 'wait')['state'], CANCELLED)
        self.assertFalse(self.game().exists())       # the files written in place go with the folder
        srv.delay = 0
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE),
                          'uninstall:%d' % GAME, 'wait:%d:%d:30000' % (GAME, DONE), 'app:%d' % GAME, 'end')
        self.assertEqual([x['state'] for x in out if x['cmd'] == 'wait'], [DONE, DONE])
        self.assertEqual(self.find(out, 'app')['install_state'], 0)
        self.assertFalse(self.game().exists())

    def test_dropped_dlc_files_are_removed_by_the_next_update(self):
        srv = self.server(self.v1, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        srv.refuse.add('SugarDlc')              # the account no longer owns the DLC: the API refuses it
        srv.old = [self.v1]; srv.builds['Sugar'] = self.v2
        out = self.run_dm('epicready:1', 'start', 'update:%d' % GAME, 'wait:%d:%d:60000' % (GAME, DONE), 'epicinfo:%d' % GAME, 'end')
        w = self.find(out, 'wait')
        self.assertEqual((w['state'], w['skipped']), (DONE, 1), (w, self.last_stderr[-3000:]))
        self.assert_files(self.v2)
        self.assertFalse((self.game() / 'DLC/extra.pak').exists())
        self.assertFalse((self.game() / ('.ps5steam/epic-manifest-%d.bin' % DLC)).exists())
        self.assertEqual(self.find(out, 'epicinfo')['dlc'], [])

    # ------------------------------------------------------------------ Epic Cloud
    def test_cloud_upload_up_to_date_download_and_conflict_decision(self):
        self.write_facts(cloud='{AppData}/Sugar/Saved')
        srv = self.server(self.v1, self.dlc1)
        saves = self.work / 'prospero/prefixes/epic-1/drive_c/users/prospero/AppData/Local/Sugar/Saved'
        saves.mkdir(parents=True)
        (saves / 'slot1.sav').write_bytes(b'local save 1')
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE),
                          'cloud:%d:1' % GAME, 'cloudwait:%d:30000' % CLOUD_DONE, 'cloud:%d:2' % GAME, 'cloudwait:%d:30000' % CLOUD_DONE, 'end')
        first, second = [x for x in out if x['cmd'] == 'cloudwait']
        self.assertEqual((first['state'], first['uploaded'], first['downloaded']), (CLOUD_DONE, 1, 0))   # only local saves: uploaded
        self.assertEqual((second['state'], second['uploaded'], second['downloaded'], second['status']), (CLOUD_DONE, 0, 0, 2))   # up to date
        manifests = [k for k in srv.cloud.blobs if k.startswith('manifests/')]
        self.assertEqual(len(manifests), 1)
        self.assertTrue((self.work / 'state/cloud/epic-1/epic-baseline.bin').exists())
        # Another device uploads a newer save: before the next launch it is downloaded (the local one backed up).
        newer = '2030.01.02-03.04.05'
        man, chunks = build_save([('slot1.sav', b'cloud save 2')], build=newer, folder='{AppData}/Sugar/Saved')
        srv.cloud.blobs['manifests/%s.manifest' % newer] = man; srv.cloud.blobs.update(chunks)
        out = self.run_dm('epicready:1', 'start', 'cloud:%d:1' % GAME, 'cloudwait:%d:30000' % CLOUD_DONE, 'end')
        c = self.find(out, 'cloudwait')
        self.assertEqual((c['state'], c['downloaded']), (CLOUD_DONE, 1), c)
        self.assertEqual((saves / 'slot1.sav').read_bytes(), b'cloud save 2')
        self.assertEqual((self.work / 'state/cloud/epic-1/backup/slot1.sav').read_bytes(), b'local save 1')
        # Both sides change: the player decides (here: keep the Cloud).
        (saves / 'slot1.sav').write_bytes(b'local save 3')
        newest = '2031.01.02-03.04.05'
        man, chunks = build_save([('slot1.sav', b'cloud save 3')], build=newest, folder='{AppData}/Sugar/Saved')
        srv.cloud.blobs['manifests/%s.manifest' % newest] = man; srv.cloud.blobs.update(chunks)
        out = self.run_dm('epicready:1', 'start', 'cloud:%d:2' % GAME, 'cloudwait:%d:30000' % CLOUD_DECISION, 'resolve:2:0',
                          'cloudwait:%d:30000' % CLOUD_DONE, 'end')
        d, done = [x for x in out if x['cmd'] == 'cloudwait']
        self.assertEqual((d['state'], d['status'], d['local_files'], d['remote_files']), (CLOUD_DECISION, 4, 1, 3), d)
        self.assertEqual((done['state'], done['downloaded']), (CLOUD_DONE, 1), done)
        self.assertEqual((saves / 'slot1.sav').read_bytes(), b'cloud save 3')
        # Signed out of Epic: the sync is refused (ENOTCONN), nothing is sent.
        out = self.run_dm('epicready:0', 'start', 'cloud:%d:1' % GAME, 'end')
        self.assertEqual(self.find(out, 'cloud')['errno'], 57)   # ENOTCONN (macOS)

    def test_cloud_baseline_belongs_to_the_account_that_made_it(self):
        # Hardening 2026-10-26: the baseline records (a hash of) the Epic account. With its own account a local change
        # is uploaded; a baseline of another account is ignored (no baseline: the newer side wins, Legendary's rule),
        # so one account's saves are never pushed into another account's Cloud on the strength of a stale baseline.
        self.write_facts(cloud='{AppData}/Sugar/Saved')
        srv = self.server(self.v1, self.dlc1)
        saves = self.work / 'prospero/prefixes/epic-1/drive_c/users/prospero/AppData/Local/Sugar/Saved'
        saves.mkdir(parents=True)
        (saves / 'slot1.sav').write_bytes(b'local save 1')
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE),
                          'cloud:%d:2' % GAME, 'cloudwait:%d:30000' % CLOUD_DONE, 'end')
        self.assertEqual(self.find(out, 'cloudwait')['uploaded'], 1)
        base = self.work / 'state/cloud/epic-1/epic-baseline.bin'
        raw = bytearray(base.read_bytes())
        self.assertEqual(bytes(raw[:6]), b'EPCB2\n')
        self.assertNotIn(ACCT.encode(), bytes(raw))
        old = time.time() - 3 * 86400
        # Own account: the local change (even an old one) is uploaded.
        (saves / 'slot1.sav').write_bytes(b'local save 2'); os.utime(saves / 'slot1.sav', (old, old))
        out = self.run_dm('epicready:1', 'start', 'cloud:%d:2' % GAME, 'cloudwait:%d:30000' % CLOUD_DONE, 'end')
        c = self.find(out, 'cloudwait')
        self.assertEqual((c['uploaded'], c['downloaded']), (1, 0), c)
        # The baseline now names another account: it is ignored, the Cloud's newer save wins (the local one backed up).
        raw = bytearray(base.read_bytes()); raw[7:15] = struct.pack('<Q', 0x1234567890ABCDEF)
        raw[-4:] = struct.pack('<I', zlib.crc32(bytes(raw[:-4])) & 0xffffffff); base.write_bytes(bytes(raw))
        (saves / 'slot1.sav').write_bytes(b'local save 3'); os.utime(saves / 'slot1.sav', (old, old))
        out = self.run_dm('epicready:1', 'start', 'cloud:%d:2' % GAME, 'cloudwait:%d:30000' % CLOUD_DONE, 'end')
        c = self.find(out, 'cloudwait')
        self.assertEqual((c['uploaded'], c['downloaded']), (0, 1), c)
        self.assertEqual((saves / 'slot1.sav').read_bytes(), b'local save 2')

    def test_cloud_game_without_cloud_folder_reports_none(self):
        srv = self.server(self.v1, self.dlc1)
        out = self.run_dm('epicready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE),
                          'cloud:%d:1' % GAME, 'cloudwait:%d:30000' % CLOUD_DONE, 'end')
        c = self.find(out, 'cloudwait')
        self.assertEqual((c['state'], c['status']), (CLOUD_DONE, 0))   # STEAM_CLOUD_NONE: no Epic Cloud for this game
        self.assertEqual(srv.cloud.log, [])   # nothing asked from datastorage


if __name__ == '__main__':
    unittest.main()
