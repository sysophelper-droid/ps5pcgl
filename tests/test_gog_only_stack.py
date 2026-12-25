"""Stack test "tylko GOG" (docs/GOG.md, item 15 - provider independence): the app works with ONLY a GOG account - no Steam
session, no Epic account in the build. tests/gog_only_stack_harness.c links the real layers of the interactive app
(navigation + app_shell, ui_bridge + ui_bridge_net, network_client with the Steam provider over the fake native adapter, the
GOG account stack against the fake TLS GOG of tests/test_gog_account.py) and drives it with pad buttons like video_ps5.c.

Cold start -> Start, no Steam QR -> Konta -> Konto GOG -> "Zaloguj przez telefon" (LAN page; the harness is the phone and
pastes the redirect address) -> signed in -> library of GOG names and covers (a game without Windows marked, "Zainstaluj…"
disabled until part B) -> Ustawienia: GOG signed in, Steam signed out -> "Odśwież bibliotekę" syncs GOG only -> restart
without the network: names and covers from the cache -> logout through the confirm dialog. ASan/UBSan; managed memory 0; no
secrets in the diagnostics."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts')); sys.path.insert(0, str(ROOT / 'tests'))
import network_deps  # noqa: E402
import lan_assets  # noqa: E402
from tests.test_gog_account import FakeGog, diag_names, REDIRECT, NAME, USER, CODE, EMBED, GAME_A, MAC_B, DLC_C  # noqa: E402
from tests.test_epic_only_stack import SOURCES as STACK_SOURCES  # noqa: E402

ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
NAV_MENU, NAV_SETTINGS, NAV_LICENSES, NAV_GAME, NAV_CONFIRM, NAV_ACCOUNTS, NAV_GOG = 0, 4, 6, 9, 16, 27, 29  # NAV_META (28) precedes NAV_GOG
TILE_LIBRARY, TILE_ACCOUNT, TILE_SETTINGS = 0, 2, 3  # 1.4.3: accounts live on Konta only (TILE_ACCOUNT)
UI_ACCOUNT_SIGNED_OUT = 0
UI_LIBRARY_SIGNED_OUT, UI_LIBRARY_READY = 0, 4
SIGNED_OUT, WAITING, SIGNED_IN, RECONNECTING = 0, 1, 3, 7
COVER_READY = 2
UI_UNKNOWN = 0xffffffff
APP_ITEM_INSTALL, APP_ITEM_REFRESH, APP_ITEM_ACCOUNT_STEAM = 3, 20, 45
APP_ITEM_SET_GOG = 56  # after the six local-game items (app_shell.h)
APP_ITEM_ACCOUNT_CDN = 111  # 1.4.3: "Serwery pobierania" under each account on Konta
APP_ITEM_GOG_LAN, APP_ITEM_GOG_LOGOUT = 57, 62


class GogOnlyStackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = cls.build_dir = Path(cls.tmp.name)
        cls.exe = work / 'gog_only_stack'
        # The host build of runtime_launch.c has no console backend: its NULL one is renamed away, the harness gives a fake one.
        sources = [f for f in STACK_SOURCES if f != 'runtime_launch.c']
        source, archive = network_deps.build(host=True)
        work.mkdir(exist_ok=True)
        lan_assets.generate(work)
        flags = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                 '-pthread', '-DSTEAM_TRANSPORT_TEST=1', '-DGOG_ACCOUNT_TEST=1', '-DGOG_LIBRARY_TEST=1', '-DLAN_PASTE_TEST=1', '-DNETWORK_CLIENT_TEST',
                 '-DAPP_PATHS_TEST', '-DUI_BRIDGE_NET_TEST', '-DEPIC_AUTH_TEST=1', '-I', str(work), '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                 '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-idirafter', str(ROOT / 'third_party/libmspack/mspack')]
        # certificates, trust roots and network_config.h as tests/test_gog_account.py
        from tests.test_gog_account import HOSTS
        from gog_fake import make_certs, trust_source
        cls.certs = work / 'certs'; cls.certs.mkdir(); make_certs(cls.certs, HOSTS)
        (work / 'trust.c').write_text(trust_source(cls.certs))
        config = {'BACKEND_NATIVE': 1, 'SERVICE_HOST': '127.0.0.1', 'TLS_NAME': '127.0.0.1', 'DNS_PROBE': 'localhost', 'SERVICE_CA': 'unused',
                  'SERVICE_PORT': 1, 'UNTRUSTED_PORT': 1, 'SLOW_PORT': 1, 'CONNECT_TIMEOUT_MS': 500, 'REQUEST_TIMEOUT_MS': 1000, 'COVER_DELAY_MS': 0}
        (work / 'network_config.h').write_text('\n'.join('#define PS5PCGL_' + k + ' ' + json.dumps(v) for k, v in config.items()) + '\n')
        runtime_launch = work / 'runtime_launch.o'
        subprocess.run([*flags, '-Druntime_launch_native_backend=runtime_launch_host_backend_unused', '-c', str(ROOT / 'src/runtime_launch.c'),
                        '-o', str(runtime_launch)], check=True)
        subprocess.run([*flags, str(work / 'trust.c'), str(ROOT / 'tests/gog_only_stack_harness.c'), str(ROOT / 'tests/native_adapter_fake.c'),
                        str(ROOT / 'tests/sgdb_fake.c'), *[str(ROOT / 'src' / f) for f in sources], str(runtime_launch), str(archive), '-o', str(cls.exe)],
                       check=True)
        cls.names = diag_names()

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.build_dir))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0']: (self.work / d).mkdir()

    def harness(self, *ops, server=None, port=None, timeout=240):
        target = server.port if server else port
        r = subprocess.run([str(self.exe), str(self.work), 'connect', str(target), 'second', '50', *map(str, ops)], capture_output=True, text=True,
                           env=ENV, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-6000:])
        out = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(out[-1], {'memory_current': 0})
        diags = []
        for line in r.stderr.splitlines():
            d = json.loads(line); self.assertEqual(set(d), {'diag', 'result', 'error'}); diags.append((self.names[d['diag']], d['result'], d['error']))
        blob = json.dumps(diags)
        for s in ['acc.', 'ref.', CODE[:20], USER, NAME, 'Wiedźmin', 'Tylko Mac']: self.assertNotIn(s, blob)
        return [o for o in out[:-1] if o['op'] not in ('connect', 'second')], diags

    def states(self, out): return [o for o in out if o['op'] == 'state']

    def item(self, state, item): return next(x for x in state['items'] if x['item'] == item)

    def assert_gog_library(self, st):
        """GOG alone: the games on "Wszystkie" (the DLC in "DLC i inne"), no platform tabs with one platform."""
        self.assertEqual((st['library'], st['providers'], st['lib_providers']), (UI_LIBRARY_READY, 1 << 2, 1 << 2))
        self.assertEqual(sorted((r['id'], r['name']) for r in st['rows']), [(GAME_A, 'Wiedźmin 2'), (MAC_B, 'Tylko Mac')])
        self.assertEqual((st['total'], st['tabs']['all'], st['tabs']['other']), (2, 2, 1))
        self.assertEqual((st['tabs']['steam'], st['tabs']['gog']), (UI_UNKNOWN, UI_UNKNOWN))

    def test_gog_only_cold_start_lan_login_library_settings_refresh_offline_restart_and_logout(self):
        srv = FakeGog(self.certs)
        # 1. Cold start -> Start (no Steam QR) -> Konta -> Konto GOG -> phone login through the LAN page.
        out, diags = self.harness('boot', 'run', 1500, 'state', 'tile', TILE_ACCOUNT, 'press', 'accept', 'run', 300, 'state',
                                  'item', APP_ITEM_SET_GOG, 'press', 'accept', 'run', 300, 'item', APP_ITEM_GOG_LAN, 'press', 'accept',
                                  'until', 'waiting', 10000, 'state', 'phone', REDIRECT, 'until', 'gog', 15000, 'until', 'library', 10000,
                                  'home', 'tile', TILE_LIBRARY, 'press', 'accept', 'until', 'covers', 10000, 'state',
                                  'find', MAC_B, 'press', 'accept', 'run', 300, 'state', 'find', GAME_A, 'home', 'tile', TILE_LIBRARY, 'press', 'accept',
                                  'find', GAME_A, 'press', 'accept', 'run', 300, 'state', 'item', APP_ITEM_INSTALL, 'press', 'accept', 'run', 200, 'state',
                                  server=srv)
        start, accounts, waiting, library, mac, game, refused = self.states(out)
        self.assertEqual((start['view'], start['account'], start['auth'], start['epic_feature']), (NAV_MENU, UI_ACCOUNT_SIGNED_OUT, 0, 0))
        self.assertEqual(accounts['view'], NAV_ACCOUNTS)
        items = [x['item'] for x in accounts['items']]   # 1.4.3: Konto GOG, then its download servers, last
        self.assertEqual(items[-2:], [APP_ITEM_SET_GOG, APP_ITEM_ACCOUNT_CDN])
        self.assertEqual((waiting['view'], waiting['gog']['state']), (NAV_GOG, WAITING)); self.assertGreaterEqual(waiting['gog']['qr'], 21)
        self.assertEqual(self.ops(out, 'phone')[0]['rc'], 1)                      # the page answered "Gotowe"
        self.assertNotIn(8, library['modes']); self.assertEqual((library['steam_qr'], library['steam_catalog_requests']), (0, 0))
        self.assert_gog_library(library)
        self.assertTrue(all(r['cover'] == COVER_READY for r in library['rows']), library['rows'])
        self.assertEqual((mac['view'], mac['detail']['unsupported']), (NAV_GAME, 2))       # "Nieobsługiwane: brak wersji dla Windows"
        self.assertEqual((game['view'], game['detail']['name']), (NAV_GAME, 'Wiedźmin 2'))
        inst = self.item(game, APP_ITEM_INSTALL)
        self.assertNotEqual(inst['value'], 'wkrótce')                                       # part B installs GOG games
        self.assertEqual((refused['install_intents'], refused['dm_calls'], refused['launches']), (0, 0, 0))
        self.assertIn(('gog.lan', 6, 0), diags)
        # 2. Next start: Konta - GOG signed in, Steam signed out; "Odśwież bibliotekę" syncs GOG only.
        pages = len(srv.find(EMBED, '/account/getFilteredProducts'))
        srv.checksum = 'sum-new'   # a purchase: the refresh really asks GOG again
        out, diags = self.harness('boot', 'until', 'library', 10000, 'until', 'gog', 15000, 'run', 500, 'tile', TILE_ACCOUNT, 'press', 'accept', 'run', 300, 'state', 'home',
                                  'tile', TILE_LIBRARY, 'press', 'accept', 'press', 'square', 'item', APP_ITEM_REFRESH, 'press', 'accept', 'run', 600,
                                  'until', 'gog', 15000, 'run', 1000, 'state', server=srv)
        settings, refreshed = self.states(out)
        self.assertEqual((self.item(settings, APP_ITEM_ACCOUNT_STEAM)['value'], self.item(settings, APP_ITEM_SET_GOG)['value']), ('Nie połączono', NAME))
        self.assertEqual((refreshed['gog_syncs'], refreshed['steam_catalog_requests'], refreshed['steam_qr']), (1, 0, 0))
        self.assertEqual(len(srv.find(EMBED, '/account/getFilteredProducts')), pages + 1)
        self.assert_gog_library(refreshed)
        # 3. Restart without the network: GOG reconnects, its library shows the cached names and covers.
        s = socket.socket(); s.bind(('127.0.0.1', 0)); closed = s.getsockname()[1]; s.close()
        out, _ = self.harness('boot', 'until', 'library', 10000, 'until', 'covers', 10000, 'run', 1000, 'state', port=closed)
        offline = self.states(out)[0]
        self.assertEqual((offline['gog']['state'], offline['account']), (RECONNECTING, UI_ACCOUNT_SIGNED_OUT))
        self.assert_gog_library(offline)
        self.assertTrue(all(r['cover'] == COVER_READY for r in offline['rows']), offline['rows'])
        # 4. Logout through Konto GOG and its question: the library asks to sign in, the session file is gone.
        out, diags = self.harness('boot', 'until', 'library', 10000, 'tile', TILE_ACCOUNT, 'press', 'accept', 'item', APP_ITEM_SET_GOG, 'press', 'accept',
                                  'run', 300, 'item', APP_ITEM_GOG_LOGOUT, 'press', 'accept', 'run', 200, 'state', 'press', 'right', 'press', 'accept',
                                  'until', 'signedout', 10000, 'run', 500, 'state', server=srv)
        srv.close()
        confirm, gone = self.states(out)
        self.assertEqual(confirm['view'], NAV_CONFIRM)
        self.assertEqual((gone['gog']['state'], gone['library']), (SIGNED_OUT, UI_LIBRARY_SIGNED_OUT))
        self.assertFalse(list((self.work / 'data/ps5steam').glob('gog-session.bin')))
        self.assertIn(('gog.library', 10, 0), diags)

    def ops(self, out, op): return [o for o in out if o['op'] == op]


if __name__ == '__main__':
    unittest.main()
