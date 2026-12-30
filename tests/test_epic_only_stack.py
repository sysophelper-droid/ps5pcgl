"""Stack test "tylko Epic" (item 15, docs/MORNING_2026-10-27.md section 6): the app works with ONLY an Epic Games account.

tests/epic_only_stack_harness.c links the real layers of the interactive app - navigation + app_shell (UI 2.0 controller),
ui_bridge + ui_bridge_net, network_client with the Steam provider over tests/native_adapter_fake.c (no saved Steam session),
the Epic account stack (epic_account, provider_epic, epic_auth, epic_library, epic_games) against the fake TLS Epic of
tests/test_epic_account.py, and game_launch's real preparation over a fake prospero-win runtime - and drives it with pad
buttons like video_ps5.c's frame loop. Stand-ins: the download manager (one Epic game installed), the view layer (whole
library window requested) and the console launch backend (none on the host).

Cold start -> no Steam QR/login screen -> library with the Epic names (counters) -> details -> Play reaches
game_launch's Epic preparation (no Steam licence/SteamID check) -> Ustawienia: Epic signed in, Steam signed out ->
"Odśwież bibliotekę" syncs only Epic -> restart without the network: names and covers from the cache. Control run with
both accounts. ASan/UBSan; managed memory back to 0; no secrets in the diagnostics."""
import json
import os
from pathlib import Path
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
from tests.test_epic_account import FakeEpic, make_certs, diag_names, CODE, EXCH, ACC, NAME, LIB, ACCOUNT_HOST  # noqa: E402
from tests.test_epic_account import SOURCES as EPIC_SOURCES  # noqa: E402
from tests.test_game_launch import pe_stub, manifest, VERSION  # noqa: E402

UI = ['navigation.c', 'app_shell.c', 'ui_bridge.c', 'ui_bridge_net.c', 'issue_report.c', 'game_preset.c', 'game_config.c', 'i18n.c', 'i18n_plural.c',
      # the GOG account the bridge links (not created by this stack: no GOG account)
      'gog_account.c', 'provider_gog.c', 'gog_auth.c', 'gog_library.c', 'html_text.c', 'gog_json.c', 'lan_paste.c', 'lan_web.c', 'lan_ftp.c', 'lan_fs.c']   # 1.4.5 "Dostęp przez sieć" (docs/LAN_ACCESS.md)
LAUNCH = ['game_launch.c', 'local_batch.c', 'gog_task.c', 'cef_proxy.c', 'game_data.c', 'install_store.c', 'storage_targets.c', 'pe_image.c', 'steamstub.c', 'game_profile.c', 'steamworks_layer.c',
          'runtime_prospero.c', 'runtime_launch.c', 'psfwd_tile.c', 'smp_client.c', 'lapy_client.c', 'epic_store.c', 'epic_launch.c',
          'epic_playtime.c', 'steam_presence.c', 'local_games.c', 'local_library.c', 'provider_local.c', 'local_meta.c', 'local_manage.c',
          'game_meta.c', 'steam_store.c', 'gog_json.c', 'gog_launch.c', 'gog_playtime.c', 'game_fixes.c', 'dxvk_select.c', 'remedy_games.c',
          'physx_redist.c', 'vc_redist.c', 'gog_script.c', 'd3dx_native.c', 'session_reason.c', 'session_state.c', 'redist_pool.c', 'prefix_reset.c', 'cab_view.c', 'dotnet_heap.c', 'install_script.c', 'msi_package.c', 'burn_bundle.c', 'redist_install.c', 'steam_vdf.c', 'steam_wire.c', 'steam_artwork.c', 'mspack_cabd.c', 'mspack_lzxd.c', 'mspack_mszipd.c', 'mspack_qtmd.c', 'mspack_system.c']   # docs/PHYSX.md
LAUNCH += ['steam_input.c'] if (ROOT / 'src/steam_input.c').exists() else []   # PEERS 33: linked by steamworks_layer.c
SOURCES = list(dict.fromkeys(EPIC_SOURCES + UI + LAUNCH))
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
EPIC = 1 << 28
GAME_A, GAME_B, DLC_C = EPIC + 1, EPIC + 2, EPIC + 3
# navigation.h / app_shell.h / ui_model.h
NAV_MENU, NAV_SETTINGS, NAV_LOGIN, NAV_LICENSES, NAV_GAME, NAV_LAUNCH, NAV_ACCOUNTS = 0, 4, 5, 6, 9, 20, 27
TILE_LIBRARY, TILE_SETTINGS, TILE_ACCOUNT = 0, 3, 2  # 1.4.3: accounts live on Konta only
UI_ACCOUNT_SIGNED_OUT, UI_ACCOUNT_READY = 0, 2
UI_LIBRARY_READY = 4
UI_EPIC_SIGNED_IN, UI_EPIC_RECONNECTING = 3, 7
UI_INSTALL_INSTALLED = 5
UI_LAUNCH_WAITING, UI_LAUNCH_RESULT = 4, 6
COVER_READY = 2
UI_UNKNOWN = 0xffffffff
APP_ITEM_REFRESH, APP_ITEM_SET_EPIC, APP_ITEM_ACCOUNT_STEAM = 20, 38, 45


class EpicOnlyStackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = cls.build_dir = Path(cls.tmp.name); source, archive = network_deps.build(host=True)
        lan_assets.generate(work)
        cls.certs = work / 'certs'; cls.certs.mkdir(); make_certs(cls.certs)
        (work / 'trust.c').write_text('#include <stddef.h>\nstatic const unsigned char pem[]=' + json.dumps((cls.certs / 'ca.pem').read_text()) +
                                      ';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        config = {'BACKEND_NATIVE': 1, 'SERVICE_HOST': '127.0.0.1', 'TLS_NAME': '127.0.0.1', 'DNS_PROBE': 'localhost', 'SERVICE_CA': 'unused',
                  'SERVICE_PORT': 1, 'UNTRUSTED_PORT': 1, 'SLOW_PORT': 1, 'CONNECT_TIMEOUT_MS': 500, 'REQUEST_TIMEOUT_MS': 1000, 'COVER_DELAY_MS': 0}
        (work / 'network_config.h').write_text('\n'.join('#define PS5PCGL_' + k + ' ' + json.dumps(v) for k, v in config.items()) + '\n')
        cls.exe = work / 'epic_only_stack'
        flags = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                 '-pthread', '-DSTEAM_TRANSPORT_TEST=1', '-DEPIC_AUTH_TEST=1', '-DNETWORK_CLIENT_TEST', '-DAPP_PATHS_TEST', '-DUI_BRIDGE_NET_TEST',
                 '-I', str(work), '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                 '-idirafter', str(ROOT / 'third_party/libmspack/mspack')]
        # The host build of runtime_launch.c has no console backend: its NULL one is renamed away, the harness gives a fake LncUtil.
        runtime_launch = work / 'runtime_launch.o'
        subprocess.run([*flags, '-Druntime_launch_native_backend=runtime_launch_host_backend_unused', '-c', str(ROOT / 'src/runtime_launch.c'),
                        '-o', str(runtime_launch)], check=True)
        subprocess.run([*flags, str(work / 'trust.c'), str(ROOT / 'tests/epic_only_stack_harness.c'), str(ROOT / 'tests/native_adapter_fake.c'),
                        str(ROOT / 'tests/sgdb_fake.c'), *[str(ROOT / 'src' / f) for f in SOURCES if f != 'runtime_launch.c'], str(runtime_launch),
                        str(archive), '-o', str(cls.exe)], check=True)
        cls.names = diag_names()

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.build_dir))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0']: (self.work / d).mkdir()
        self.runtime()

    def runtime(self):
        """prospero-win stand-in (as tests/test_game_launch.py): checked manifest, gbe stand-ins, prefix template."""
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

    def harness(self, *ops, server=None, port=None, timeout=240):
        target = server.port if server else port
        r = subprocess.run([str(self.exe), str(self.work), 'connect', str(target), 'second', '50', *map(str, ops)], capture_output=True, text=True,
                           env=ENV, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-6000:])
        out = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(out[-1], {'memory_current': 0})
        diags = []
        for line in r.stderr.splitlines():
            d = json.loads(line)   # nothing but fixed diagnostics on stderr (no sanitizer report, no text)
            self.assertEqual(set(d), {'diag', 'result', 'error'}); diags.append((self.names[d['diag']], d['result'], d['error']))
        blob = json.dumps(diags)
        for s in ['eg1~', 'sw~', 'cc~', ACC, NAME, 'Gra Pierwsza', 'Sugar', EXCH, CODE, '76561198000000001']: self.assertNotIn(s, blob)
        return [o for o in out[:-1] if o['op'] not in ('connect', 'second')], diags

    def states(self, out): return [o for o in out if o['op'] == 'state']

    def install_epic_game(self):
        game = self.work / 'data/ps5steam/games/epic-1'
        (game / 'Bin').mkdir(parents=True, exist_ok=True)
        (game / 'Bin/Game.exe').write_bytes(make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d11.dll'), tls=True).build())
        (game / 'Content').mkdir(exist_ok=True); (game / 'Content/data.pak').write_bytes(b'D' * 100)
        (self.work / 'installed').write_text(str(GAME_A))
        return game

    def item(self, state, item): return next(x for x in state['items'] if x['item'] == item)

    def assert_epic_library(self, st):
        """Names of the Epic library on "Wszystkie" (the DLC sits in "DLC i inne"); one platform: no platform tabs."""
        self.assertEqual((st['library'], st['providers'], st['lib_providers']), (UI_LIBRARY_READY, 1 << 1, 1 << 1))
        self.assertEqual(sorted((r['id'], r['name']) for r in st['rows']), [(GAME_A, 'Gra Pierwsza'), (GAME_B, 'Gra Ubisoft')])
        self.assertEqual((st['total'], st['tabs']['all'], st['tabs']['installed']), (2, 2, 1))
        self.assertEqual((st['tabs']['steam'], st['tabs']['epic']), (UI_UNKNOWN, UI_UNKNOWN))

    def test_epic_only_cold_start_library_details_play_settings_refresh_and_offline_restart(self):
        srv = FakeEpic(self.certs)
        out, _ = self.harness('seed', CODE, server=srv)
        self.assertEqual(out[0]['state'], UI_EPIC_SIGNED_IN)                 # the player signed in to Epic earlier (saved session)
        self.install_epic_game()
        synced = len(srv.find(LIB, '/library/api/public/items'))
        # 1. Cold start -> Start, no Steam screen; the library -> details -> Graj. The system then closes the app (LncUtil accepted).
        out, diags = self.harness('epicrecord', GAME_A, 'Bin/Game.exe', 'Content/data.pak', 'boot', 'run', 1500, 'state',
                                  'until', 'library', 10000, 'until', 'covers', 10000, 'state',
                                  'tile', TILE_LIBRARY, 'press', 'accept', 'state', 'find', GAME_A, 'press', 'accept', 'run', 300, 'state',
                                  'press', 'accept', 'until', 'launch', 30000, 'state', server=srv)
        self.assertEqual(out[0]['rc'], 0)
        start, ready, library, details, launch = self.states(out)
        self.assertEqual((start['view'], start['account'], start['auth']), (NAV_MENU, UI_ACCOUNT_SIGNED_OUT, 0))   # no Steam QR/login screen
        self.assertEqual(start['epic']['state'], UI_EPIC_SIGNED_IN)
        self.assertNotIn(8, launch['modes']); self.assertLessEqual(launch['modes'].count(11), 1)          # only the saved-session check
        self.assertEqual((launch['steam_qr'], launch['steam_catalog_requests']), (0, 0))
        self.assert_epic_library(ready)
        self.assertTrue(all(r['cover'] == COVER_READY for r in ready['rows']), ready['rows'])             # Epic key images
        self.assertEqual(library['view'], NAV_LICENSES)
        self.assertEqual((details['view'], details['game'], details['detail']['name'], details['detail']['install']),
                         (NAV_GAME, GAME_A, 'Gra Pierwsza', UI_INSTALL_INSTALLED))
        self.assertEqual((details['items'][0]['label'], details['items'][0]['enabled']), ('Graj', 1))
        l = launch['launch']
        # Play: game_launch's Epic preparation (stages 1-8) + start; no Steam licence/SteamID/appinfo is ever asked.
        self.assertEqual((launch['view'], l['state'], l['appid'], l['error'], l['note']), (NAV_LAUNCH, UI_LAUNCH_WAITING, GAME_A, 0, 0), l)   # WAITING, online
        self.assertEqual((launch['play_intents'], launch['launches'], launch['dm_calls']), (1, 1, 0))
        self.assertTrue(launch['argv'].startswith('profile=epic-1 session='), launch['argv'])
        stages = [r - 800 for n, r, e in diags if n == 'runtime.stage' and 800 < r < 810]
        self.assertEqual(stages, list(range(1, 10)))
        self.assertFalse([d for d in diags if d[0] == 'runtime.failed'])
        self.assertIn(('runtime.stage', 849, 1), diags)                     # the exchange code reached the game's arguments
        profile = (self.work / 'prospero/profiles/epic-1.profile').read_text()
        self.assertIn('-AUTH_PASSWORD=' + EXCH, profile); self.assertIn('-epicapp=Sugar', profile)
        self.assertNotIn('eg1~', profile)                                   # the access token never reaches a file
        self.assertEqual(len(srv.find(ACCOUNT_HOST, '/account/api/oauth/exchange')), 1)
        # 2. Next start: Konta - Epic signed in, Steam signed out; "Odśwież bibliotekę" syncs Epic only.
        # The app comes back after the game: the session's result (Epic Cloud upload after it), "Zamknij" -> the game -> Start.
        out, diags = self.harness('boot', 'until', 'library', 10000, 'run', 1000, 'state', 'press', 'accept', 'run', 300, 'state', 'press', 'back', 'run', 300,
                                  'tile', TILE_ACCOUNT, 'press', 'accept', 'run', 300, 'state', 'home',
                                  'tile', TILE_LIBRARY, 'press', 'accept', 'press', 'square', 'item', APP_ITEM_REFRESH, 'press', 'accept', 'run', 600,
                                  'until', 'epic', 15000, 'run', 1500, 'state', server=srv)
        result, closed_result, settings, refreshed = self.states(out)
        self.assertEqual((result['view'], result['launch']['state'], result['launch']['appid']), (NAV_LAUNCH, UI_LAUNCH_RESULT, GAME_A))
        self.assertEqual(result['launch']['steps'], [2, 2, 2])
        # "Zamknij" returns to the game's details (not the library), then back to Start; Epic Cloud after the session
        self.assertEqual((closed_result['view'], closed_result['cloud_syncs']), (NAV_GAME, 1))
        self.assertEqual(settings['view'], NAV_ACCOUNTS)
        self.assertEqual((self.item(settings, APP_ITEM_ACCOUNT_STEAM)['value'], self.item(settings, APP_ITEM_SET_EPIC)['value']),
                         ('Nie połączono', NAME))
        self.assertEqual(self.item(settings, APP_ITEM_SET_EPIC)['enabled'], 1)
        self.assertEqual((refreshed['epic_syncs'], refreshed['steam_catalog_requests'], refreshed['steam_qr']), (1, 0, 0))
        self.assertNotIn(14, refreshed['modes']); self.assertNotIn(8, refreshed['modes'])
        self.assertEqual(len(srv.find(LIB, '/library/api/public/items')), synced + 2)   # one Epic sync (two pages)
        self.assertIn(('epic.library', 2, 3), diags)
        self.assert_epic_library(refreshed)
        srv.close()
        # 3. Restart without the network: Epic reconnects, its library shows the cached names and covers.
        s = socket.socket(); s.bind(('127.0.0.1', 0)); closed = s.getsockname()[1]; s.close()
        out, diags = self.harness('boot', 'until', 'library', 10000, 'until', 'covers', 10000, 'run', 1500, 'state', port=closed)
        offline = self.states(out)[0]
        self.assertEqual((offline['epic']['state'], offline['view'], offline['account']), (UI_EPIC_RECONNECTING, NAV_MENU, UI_ACCOUNT_SIGNED_OUT))
        self.assert_epic_library(offline)
        self.assertTrue(all(r['cover'] == COVER_READY for r in offline['rows']), offline['rows'])   # disk cache, no network
        self.assertNotIn(8, offline['modes'])

    def test_control_both_accounts_steam_and_epic_side_by_side(self):
        srv = FakeEpic(self.certs)
        self.harness('seed', CODE, server=srv)
        self.install_epic_game()
        out, diags = self.harness('epicrecord', GAME_A, 'Bin/Game.exe', 'Content/data.pak', 'boot', 'until', 'library', 10000, 'steamlogin',
                                  'until', 'steam', 10000, 'run', 1500, 'state', 'home', 'tile', TILE_ACCOUNT, 'press', 'accept', 'run', 300, 'state', 'home',
                                  'tile', TILE_LIBRARY, 'press', 'accept', 'press', 'square', 'item', APP_ITEM_REFRESH, 'press', 'accept', 'run', 600,
                                  'until', 'epic', 15000, 'until', 'steam', 10000, 'run', 1500, 'state',
                                  'press', 'back', 'run', 300,   # "Synchronizuj biblioteki…" shows "Konta" (docs/STEAM_LIBRARY_SYNC.md)
                                  'find', GAME_A, 'press', 'accept', 'run', 300, 'press', 'accept', 'until', 'launch', 30000, 'state', server=srv)
        srv.close()
        both, settings, refreshed, launch = self.states(out)
        self.assertEqual((both['account'], both['auth'], both['epic']['state']), (UI_ACCOUNT_READY, 3, UI_EPIC_SIGNED_IN))
        self.assertEqual((both['providers'], both['lib_providers']), (3, 3))
        names = {r['name'] for r in both['rows']}
        self.assertTrue({'A game', 'B game', 'Gra Pierwsza', 'Gra Ubisoft'} <= names, names)
        self.assertEqual((both['tabs']['steam'], both['tabs']['epic']), (2, 2))      # platform tabs with two platforms
        self.assertEqual((self.item(settings, APP_ITEM_ACCOUNT_STEAM)['value'], self.item(settings, APP_ITEM_SET_EPIC)['value']), ('Połączono', NAME))
        self.assertEqual(refreshed['epic_syncs'], 1); self.assertGreaterEqual(refreshed['steam_catalog_requests'], 1)   # both providers
        l = launch['launch']
        self.assertEqual((l["state"], l["appid"], l["error"], launch["launches"]), (UI_LAUNCH_WAITING, GAME_A, 0, 1), l)
        self.assertIn(('runtime.stage', 849, 1), diags)


if __name__ == '__main__':
    unittest.main()
