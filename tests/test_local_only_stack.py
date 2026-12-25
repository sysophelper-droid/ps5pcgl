"""Stack test "tylko Lokalne" (docs/LOCAL_GAMES.md, wymóg: aplikacja działa z dowolnym pojedynczym dostawcą): no Steam and no
Epic account, only games copied to <USB>/Games and <private>/local.

tests/local_only_stack_harness.c links the real layers of the interactive app (navigation, app_shell, ui_bridge,
ui_bridge_net, network_client with no saved Steam session) with the "Lokalne" worker (local_library, local_games,
provider_local) over a temporary drive tree and game_launch's real local preparation over a fake prospero-win runtime.

Cold start -> no Steam QR/login screen -> library with the local games (logo/tab "Lokalne") -> details (Graj only, no
Cloud/manage rows, installed on USB 1) -> Play reaches the runtime with the folder on the drive (no Cloud step) ->
"Odśwież bibliotekę" finds a game copied meanwhile -> the drive removed: its games leave the library, the /data game stays
-> the drive back in another port: the same ids. ASan/UBSan; managed memory back to 0; no names or paths in diagnostics."""
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'tests'))
import network_deps  # noqa: E402
import lan_assets  # noqa: E402
import make_test_pe  # noqa: E402
from tests.test_epic_account import make_certs, diag_names  # noqa: E402
from tests.test_epic_only_stack import SOURCES as STACK_SOURCES  # noqa: E402
from tests.test_game_launch import pe_stub, manifest, VERSION  # noqa: E402

SOURCES = list(dict.fromkeys(STACK_SOURCES + ['local_games.c', 'local_library.c', 'provider_local.c', 'local_meta.c', 'local_manage.c', 'game_meta.c', 'steam_store.c', 'html_text.c', 'gog_json.c']))
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
NAV_MENU, NAV_LICENSES, NAV_GAME, NAV_LAUNCH, NAV_ACCOUNTS, NAV_LOGIN = 0, 6, 9, 20, 27, 5
TILE_LIBRARY = 0
UI_ACCOUNT_SIGNED_OUT = 0
UI_LIBRARY_READY = 4
UI_INSTALL_INSTALLED = 5
UI_LAUNCH_WAITING = 4
UI_STEP_SKIPPED = 3
UI_UNKNOWN = 0xffffffff
APP_ITEM_PLAY, APP_ITEM_MANAGE, APP_ITEM_VERIFY, APP_ITEM_UNINSTALL, APP_ITEM_CLOUD, APP_ITEM_REFRESH = 2, 7, 8, 11, 14, 20
LOCAL = 3


class LocalOnlyStackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = cls.build_dir = Path(cls.tmp.name); source, archive = network_deps.build(host=True)
        lan_assets.generate(work)
        certs = work / 'certs'; certs.mkdir(); make_certs(certs)
        (work / 'trust.c').write_text('#include <stddef.h>\nstatic const unsigned char pem[]=' + json.dumps((certs / 'ca.pem').read_text()) +
                                      ';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        config = {'BACKEND_NATIVE': 1, 'SERVICE_HOST': '127.0.0.1', 'TLS_NAME': '127.0.0.1', 'DNS_PROBE': 'localhost', 'SERVICE_CA': 'unused',
                  'SERVICE_PORT': 1, 'UNTRUSTED_PORT': 1, 'SLOW_PORT': 1, 'CONNECT_TIMEOUT_MS': 500, 'REQUEST_TIMEOUT_MS': 1000, 'COVER_DELAY_MS': 0}
        (work / 'network_config.h').write_text('\n'.join('#define PS5PCGL_' + k + ' ' + json.dumps(v) for k, v in config.items()) + '\n')
        cls.exe = work / 'local_only_stack'
        flags = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                 '-pthread', '-DSTEAM_TRANSPORT_TEST=1', '-DEPIC_AUTH_TEST=1', '-DNETWORK_CLIENT_TEST', '-DAPP_PATHS_TEST', '-DUI_BRIDGE_NET_TEST',
                 '-I', str(work), '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                 '-idirafter', str(ROOT / 'third_party/libmspack/mspack')]
        runtime_launch = work / 'runtime_launch.o'
        subprocess.run([*flags, '-Druntime_launch_native_backend=runtime_launch_host_backend_unused', '-c', str(ROOT / 'src/runtime_launch.c'),
                        '-o', str(runtime_launch)], check=True)
        subprocess.run([*flags, str(work / 'trust.c'), str(ROOT / 'tests/local_only_stack_harness.c'), str(ROOT / 'tests/native_adapter_fake.c'),
                        str(ROOT / 'tests/sgdb_fake.c'), *[str(ROOT / 'src' / f) for f in SOURCES if f != 'runtime_launch.c'], str(runtime_launch),
                        str(archive), '-o', str(cls.exe)], check=True)
        cls.names = diag_names()
        s = socket.socket(); s.bind(('127.0.0.1', 0)); cls.closed = s.getsockname()[1]; s.close()   # nothing listens: no network

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.build_dir))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0', 'mnt']: (self.work / d).mkdir()
        rt = self.work / 'homebrew/PPSA99995'
        files = {'eboot.bin': (b'E' * 4000, True), 'sce_module/libc.prx': (b'L' * 3000, True),
                 'steamworks/steam_api64.dll': (pe_stub(64, b'gbe_fork 64\0GSE Saves\0' + bytes(range(256)) * 8), False),
                 'steamworks/steam_api.dll': (pe_stub(32, b'gbe_fork 32\0GSE Saves\0' + bytes(range(256)) * 4), False)}
        for p, (d, e) in files.items():
            f = rt / p; f.parent.mkdir(parents=True, exist_ok=True); f.write_bytes(d); os.chmod(f, 0o755 if e else 0o644)
        (rt / 'ps5steam-runtime.json').write_text(manifest(files, VERSION, ['return', 'exit']))
        t = self.work / 'data/ps5steam-runtime/runtime/template' / VERSION
        tfiles = {'drive_c/windows/system32/kernel32.dll': b'K' * 5000, 'system.reg': b'REGEDIT4\n'}
        for p, d in tfiles.items():
            f = t / p; f.parent.mkdir(parents=True, exist_ok=True); f.write_bytes(d)
        (t / 'template.json').write_text(manifest({p: (d, False) for p, d in tfiles.items()}, VERSION))

    def game(self, root, name, exe):
        g = root / name; (g / 'data').mkdir(parents=True, exist_ok=True)
        (g / exe).write_bytes(make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d11.dll'), tls=True).build() + b'\0' * (2 << 20))
        (g / 'data/pak.bin').write_bytes(b'P' * 100)
        return g

    def harness(self, *ops, timeout=240):
        r = subprocess.run([str(self.exe), str(self.work), 'connect', str(self.closed), *map(str, ops)], capture_output=True, text=True, env=ENV,
                           timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-6000:])
        out = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(out[-1], {'memory_current': 0})
        diags = []
        for line in r.stderr.splitlines():
            d = json.loads(line)
            self.assertEqual(set(d), {'diag', 'result', 'error'}); diags.append((self.names[d['diag']], d['result'], d['error']))
        for secret in ['Moon', 'Star', 'Comet', str(self.work)]: self.assertNotIn(secret, r.stderr)   # no names or paths in diagnostics
        return [o for o in out[:-1] if o['op'] != 'connect'], diags

    def states(self, out): return [o for o in out if o['op'] == 'state']

    def item(self, state, item): return next((x for x in state['items'] if x['item'] == item), None)

    def test_local_only_library_details_play_refresh_and_drive_removal(self):
        usb = self.work / 'mnt/usb0/Games'
        self.game(usb, 'Moon Lander', 'MoonLander.exe')
        self.game(usb, 'Star Pilot', 'StarPilot.exe')
        self.game(self.work / 'data/ps5steam/local', 'Comet', 'Comet.exe')
        out, diags = self.harness('boot', 'run', 800, 'state', 'until', 'games', 3, 10000, 'state',
                                  'tile', TILE_LIBRARY, 'press', 'accept', 'state')
        start, ready, library = self.states(out)
        self.assertNotEqual(start['view'], NAV_LOGIN)                                    # never the Steam QR screen
        self.assertEqual((start['account'], start['auth'], start['steam_qr']), (UI_ACCOUNT_SIGNED_OUT, 0, 0))
        self.assertEqual((ready['library'], ready['providers'], ready['lib_providers']), (UI_LIBRARY_READY, 1 << LOCAL, 1 << LOCAL))
        self.assertEqual(sorted(r['name'] for r in ready['rows']), ['Comet', 'Moon Lander', 'Star Pilot'])
        self.assertTrue(all(r['id'] >> 28 == LOCAL and r['install'] == UI_INSTALL_INSTALLED for r in ready['rows']), ready['rows'])
        self.assertEqual((ready['tabs']['all'], ready['tabs']['installed']), (3, 3))
        self.assertEqual((ready['tabs']['steam'], ready['tabs']['epic'], ready['tabs']['local']), (UI_UNKNOWN, UI_UNKNOWN, UI_UNKNOWN))   # one platform
        self.assertEqual((ready['local']['feature'], ready['local']['ready'], ready['local']['games'], ready['local']['usb']), (1, 1, 3, 1))
        self.assertTrue(ready['accounts_known'] >> LOCAL & 1)
        self.assertEqual(library['view'], NAV_LICENSES)
        self.assertIn(('local.scan', 2, 3), diags)
        ids = {r['name']: r['id'] for r in ready['rows']}
        moon = ids['Moon Lander']
        # Details -> Graj: the local preparation, no Cloud step, the runtime starts the game from the drive.
        out, diags = self.harness('boot', 'until', 'games', 3, 10000, 'tile', TILE_LIBRARY, 'press', 'accept', 'find', moon, 'press', 'accept',
                                  'run', 300, 'state', 'press', 'accept', 'until', 'launch', 30000, 'state')
        details, launch = self.states(out)
        self.assertEqual((details['view'], details['game'], details['detail']['name'], details['detail']['install'], details['detail']['target']),
                         (NAV_GAME, moon, 'Moon Lander', UI_INSTALL_INSTALLED, 16))
        self.assertEqual((details['items'][0]['item'], details['items'][0]['label'], details['items'][0]['enabled']), (APP_ITEM_PLAY, 'Graj', 1))
        # Stage 2 (docs/LOCAL_GAMES.md section 11): "Zarządzaj…" holds the game's data and the player's copy/move/removal;
        # Steam's verify/uninstall and Cloud never appear for a local game.
        self.assertEqual(self.item(details, APP_ITEM_MANAGE)['label'], 'Zarządzaj…')
        for missing in (APP_ITEM_VERIFY, APP_ITEM_UNINSTALL, APP_ITEM_CLOUD): self.assertIsNone(self.item(details, missing), missing)
        l = launch['launch']
        self.assertEqual((launch['view'], l['state'], l['appid'], l['error']), (NAV_LAUNCH, UI_LAUNCH_WAITING, moon, 0), l)
        self.assertEqual(l['steps'][1], UI_STEP_SKIPPED)                               # Cloud step skipped
        self.assertEqual((launch['launches'], launch['cloud_syncs'], launch['dm_calls']), (1, 0, 0))
        self.assertTrue(launch['argv'].startswith('profile=local-%d ' % (moon & 0x0fffffff)), launch['argv'])
        self.assertIn(('runtime.stage', 861, 0), diags)                                # local game prepared (host path: not /mnt/usb)
        stem = 'local-%d' % (moon & 0x0fffffff)
        profile = (self.work / 'prospero/profiles' / (stem + '.profile')).read_text()
        self.assertIn('MoonLander.exe', profile)
        self.assertIn(str(usb / 'Moon Lander').replace('/', '\\'), profile)
        # "Odśwież bibliotekę" finds a game copied meanwhile; then the drive leaves and comes back in another port.
        out, _ = self.harness('boot', 'until', 'games', 3, 10000, 'state')
        self.game(usb, 'Comet Two', 'CometTwo.exe')
        out2, _ = self.harness('boot', 'until', 'games', 3, 10000, 'tile', TILE_LIBRARY, 'press', 'accept', 'press', 'square', 'item', APP_ITEM_REFRESH,
                               'press', 'accept', 'until', 'games', 4, 10000, 'state')
        refreshed = self.states(out2)[0]
        self.assertGreaterEqual(refreshed['rescans'], 1)
        self.assertEqual(len(refreshed['rows']), 4)
        os.rename(self.work / 'mnt/usb0', self.work / 'mnt/usb5')
        out3, _ = self.harness('boot', 'until', 'games', 4, 10000, 'state')
        moved = self.states(out3)[0]
        self.assertEqual({r['name']: r['id'] for r in moved['rows'] if r['name'] != 'Comet Two'}, ids)   # same ids in another port
        shutil.rmtree(self.work / 'mnt/usb5')
        out4, _ = self.harness('boot', 'until', 'games', 4, 5000, 'until', 'games', 1, 10000, 'state')
        removed = self.states(out4)[0]
        self.assertEqual([r['name'] for r in removed['rows']], ['Comet'])             # the /data game stays

    def test_no_games_and_no_accounts_shows_the_sign_in_choice(self):
        out, _ = self.harness('boot', 'run', 1500, 'state')
        st = self.states(out)[0]
        self.assertEqual((st['local']['feature'], st['local']['ready'], st['local']['games'], st['total']), (1, 1, 0, 0))
        self.assertNotEqual(st['view'], NAV_LOGIN)
        self.assertEqual(st['steam_qr'], 0)


if __name__ == '__main__':
    unittest.main()
