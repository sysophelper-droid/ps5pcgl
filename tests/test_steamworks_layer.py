"""Steamworks layer (WP-G, task 52): gbe_fork steam_api swap, steam_settings from real licences.

Synthetic PE DLLs stand in for Valve's steam_api(64).dll and the pinned gbe_fork build (which is
recognised by its "GSE Saves" marker). The harness runs src/steamworks_layer.c under ASan/UBSan;
managed memory must return to 0 after every run.
"""
import json
import os
from pathlib import Path
import random
import re
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
FIXTURE = ROOT / 'tests/fixtures/steamworks_layer'
APPID, STEAMID = 4000, 76561198000000001
OFFLINE_INI = ('[main::connectivity]\ndisable_lan_only=0\ndisable_networking=1\noffline=1\n'
               'disable_lobby_creation=1\ndisable_source_query=1\nshare_leaderboards_over_network=0\n')
ACCOUNT = STEAMID & 0xffffffff
OK, E_ARGUMENT, E_LICENSE, E_EMULATOR, E_READ, E_BACKUP, E_ORIGINAL, E_WRITE, E_SETTINGS, E_LIMIT, E_UNSAFE = range(11)
PATTERNS = [r'STEAMAPPS_INTERFACE_VERSION\d+', r'SteamApps\d+', r'STEAMAPPLIST_INTERFACE_VERSION\d+', r'STEAMAPPTICKET_INTERFACE_VERSION\d+',
            r'SteamClient\d+', r'STEAMCONTROLLER_INTERFACE_VERSION', r'SteamController\d+', r'SteamFriends\d+', r'SteamGameServerStats\d+',
            r'SteamGameCoordinator\d+', r'SteamGameServer\d+', r'STEAMHTMLSURFACE_INTERFACE_VERSION_\d+', r'STEAMHTTP_INTERFACE_VERSION\d+',
            r'SteamInput\d+', r'STEAMINVENTORY_INTERFACE_V\d+', r'SteamMatchMakingServers\d+', r'SteamMatchMaking\d+', r'SteamMatchGameSearch\d+',
            r'SteamParties\d+', r'STEAMMUSIC_INTERFACE_VERSION\d+', r'STEAMMUSICREMOTE_INTERFACE_VERSION\d+', r'SteamNetworkingMessages\d+',
            r'SteamNetworkingSockets\d+', r'SteamNetworkingUtils\d+', r'SteamNetworking\d+', r'STEAMPARENTALSETTINGS_INTERFACE_VERSION\d+',
            r'STEAMREMOTEPLAY_INTERFACE_VERSION\d+', r'STEAMREMOTESTORAGE_INTERFACE_VERSION\d+', r'STEAMSCREENSHOTS_INTERFACE_VERSION\d+',
            r'STEAMTIMELINE_INTERFACE_V\d+', r'STEAMUGC_INTERFACE_VERSION\d+', r'SteamUser\d+', r'STEAMUSERSTATS_INTERFACE_VERSION\d+',
            r'SteamUtils\d+', r'STEAMVIDEO_INTERFACE_V\d+', r'STEAMUNIFIEDMESSAGES_INTERFACE_VERSION\d+', r'SteamMasterServerUpdater\d+']


def reference_interfaces(data):
    """gbe_fork tools/generate_interfaces semantics (regex search per pattern), de-duplicated."""
    text = data.decode('latin-1')
    out = []
    for pat in PATTERNS:
        found = [m.group(0) for m in re.finditer(pat, text)]
        if pat == r'SteamClient\d+' and len(found) > 1 and 'SteamClient017' in found:
            found = [x for x in found if x == 'SteamClient017']
        for f in found:
            if f not in out:
                out.append(f)
    return out


def pe(arch, extra=b''):
    b = bytearray(0x200)
    b[0:2] = b'MZ'
    struct.pack_into('<I', b, 0x3c, 0x80)
    b[0x80:0x84] = b'PE\0\0'
    struct.pack_into('<H', b, 0x84, 0x14c if arch == 32 else 0x8664)
    struct.pack_into('<H', b, 0x80 + 24, 0x10b if arch == 32 else 0x20b)
    return bytes(b) + extra


def signed_pe(arch, signer=b'Valve Corp.', extra=b'', cert_size=None, count=16):
    """A PE whose certificate table (data directory 4) holds a blob naming signer, as Authenticode's signer name does."""
    b = bytearray(pe(arch, extra))
    struct.pack_into('<H', b, 0x80 + 20, 0xE0 if arch == 32 else 0xF0)            # SizeOfOptionalHeader
    opt = 0x80 + 24
    struct.pack_into('<I', b, opt + (92 if arch == 32 else 108), count)          # NumberOfRvaAndSizes
    blob = b'\0' * 8 + b'0\x82 DER ' + signer + b' Code Signing' + b'\0' * 7
    off = len(b)
    struct.pack_into('<II', b, opt + (96 if arch == 32 else 112) + 32, off, cert_size or len(blob))
    return bytes(b) + blob


ORIGINAL_STRINGS = b'\0SteamClient017\0SteamClient020\0SteamUser021\0STEAMAPPS_INTERFACE_VERSION008\0SteamUtils010\0' \
                   b'STEAMCONTROLLER_INTERFACE_VERSION\0SteamNetworkingSockets012\0SteamNetworking006\0'
EXPECTED = ['STEAMAPPS_INTERFACE_VERSION008', 'SteamClient017', 'STEAMCONTROLLER_INTERFACE_VERSION',
            'SteamNetworkingSockets012', 'SteamNetworking006', 'SteamUser021', 'SteamUtils010']


class SteamworksLayerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.harness = Path(cls.tmp.name) / 'steamworks_harness'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-DSTEAMWORKS_TEST', '-I', str(ROOT / 'src'), str(FIXTURE / 'harness.c'),
                        str(ROOT / 'src/steamworks_layer.c'), str(ROOT / 'src/i18n.c'), str(ROOT / 'src/i18n_plural.c'), str(ROOT / 'src/memory_budget.c'), '-o', str(cls.harness)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.w = Path(self.t.name)
        self.game = self.w / 'game'
        self.emu = self.w / 'runtime/steamworks'
        self.emu.mkdir(parents=True)
        self.game.mkdir()
        self.emu32 = pe(32, b'gbe_fork 32\0GSE Saves\0' + bytes(range(256)) * 4)
        self.emu64 = pe(64, b'gbe_fork 64\0GSE Saves\0' + bytes(range(256)) * 8)
        (self.emu / 'steam_api.dll').write_bytes(self.emu32)
        (self.emu / 'steam_api64.dll').write_bytes(self.emu64)
        self.orig64 = pe(64, ORIGINAL_STRINGS + os.urandom(70000))
        self.orig32 = pe(32, b'\0SteamUser019\0SteamFriends015\0' + os.urandom(5000))

    def tearDown(self):
        self.t.cleanup()

    def run_h(self, *lines, code=0):
        p = subprocess.run([str(self.harness)], input='\n'.join(lines) + '\nend\n', capture_output=True, text=True, timeout=120,
                           env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
        self.assertEqual(p.returncode, code, p.stderr[-3000:])
        out = [json.loads(x) for x in p.stdout.splitlines()]
        if code == 0:
            self.assertEqual(out[-1]['memory'], 0)
        return out

    def apply(self, owned='1', lic_appid=None, lic_steamid=STEAMID, dlcs='', depots='', language='polish', name='Gracz',
              country='PL', ticket='', enc='', root=None, emu=None, appid=APPID):
        if lic_appid is None:
            lic_appid = appid
        return '\t'.join(map(str, ['apply', root or self.game, emu or self.emu, appid, STEAMID, owned, lic_appid, lic_steamid,
                                   dlcs, depots, language, name, country, ticket, enc]))

    def client(self, arch=64, folder='bin/x64', **kw):
        return self.apply(**kw) + f'\t{arch}\t{folder}'

    def client_bundle(self):
        self.sc32 = pe(32, b'steamclient 32\0GSE Saves\0' + bytes(range(256)) * 3)
        self.sc64 = pe(64, b'steamclient 64\0GSE Saves\0' + bytes(range(256)) * 5)
        (self.emu / 'steamclient.dll').write_bytes(self.sc32)
        (self.emu / 'steamclient64.dll').write_bytes(self.sc64)
        (self.emu / 'GameOverlayRenderer.dll').write_bytes(pe(32, b'overlay 32'))
        (self.emu / 'GameOverlayRenderer64.dll').write_bytes(pe(64, b'overlay 64'))

    def layout(self):
        (self.game / 'bin/x64').mkdir(parents=True)
        (self.game / 'bin/x86').mkdir(parents=True)
        (self.game / 'bin/x64/steam_api64.dll').write_bytes(self.orig64)
        (self.game / 'bin/x86/STEAM_API.DLL').write_bytes(self.orig32)

    def settings(self, rel='bin/x64'):
        return self.game / rel / 'steam_settings'

    def test_steamclient_mode_keeps_the_signed_library_and_round_trips(self):
        """DiRT Rally verifies steam_api.dll's Authenticode signature: the steamclient mode keeps the game's own
        library (a swapped one comes back from .orig), puts gbe's steamclient + overlay of the arch into
        .ps5steam-steamclient with steam_settings beside it and creates steam_appid.txt in the start folder."""
        self.layout(); self.client_bundle()
        client = self.game / '.ps5steam-steamclient'
        out = self.run_h(self.apply(), self.client(dlcs='4001', depots='4010'), self.client(dlcs='4001'), 'ready\t%s\t64\t%s' % (self.emu, self.game))
        api, first, again, ready = out[0], out[1], out[2], out[3]
        self.assertEqual((api['rc'], api['swapped']), (OK, 2))
        self.assertEqual((first['rc'], first['found'], first['restored'], first['swapped']), (OK, 2, 2, 2))
        self.assertEqual((again['rc'], again['restored'], again['swapped']), (OK, 0, 0))   # nothing copied twice
        self.assertEqual((ready['ready'], ready['present']), (1, 1))
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)
        self.assertEqual((self.game / 'bin/x86/STEAM_API.DLL').read_bytes(), self.orig32)
        self.assertFalse((self.game / 'bin/x64/steam_api64.dll.orig').exists())
        self.assertFalse(self.settings().exists())
        self.assertEqual(sorted(p.name for p in client.iterdir()), ['GameOverlayRenderer64.dll', 'ps5steam-client.txt', 'steam_settings', 'steamclient64.dll'])
        self.assertEqual((client / 'steamclient64.dll').read_bytes(), self.sc64)
        s = client / 'steam_settings'
        self.assertEqual((s / 'steam_appid.txt').read_text(), f'{APPID}\n')
        self.assertIn('4001=DLC 4001', (s / 'configs.app.ini').read_text())
        self.assertIn(f'account_steamid={STEAMID}', (s / 'configs.user.ini').read_text())
        self.assertFalse((s / 'steam_interfaces.txt').exists())
        self.assertEqual((self.game / 'bin/x64/steam_appid.txt').read_text(), f'{APPID}\n')
        self.assertEqual((client / 'ps5steam-client.txt').read_text(), 'version=1\nappid_txt=bin/x64/steam_appid.txt\n')
        # Logout: per-account settings go, the mode stays.
        f = self.run_h('forget\t%s' % self.game)[0]
        self.assertEqual(f['rc'], OK)
        self.assertFalse((s / 'configs.user.ini').exists())
        self.assertTrue((client / 'steamclient64.dll').exists())
        # 32-bit choice: the 64-bit copies go; back to the library: the folder and our steam_appid.txt go.
        r32 = self.run_h(self.client(arch=32, folder='bin/x86'))[0]
        self.assertEqual(r32['rc'], OK)
        self.assertEqual(sorted(p.name for p in client.iterdir() if p.suffix == '.dll'), ['GameOverlayRenderer.dll', 'steamclient.dll'])
        self.assertFalse((self.game / 'bin/x64/steam_appid.txt').exists())
        self.assertTrue((self.game / 'bin/x86/steam_appid.txt').exists())
        back = self.run_h(self.apply())[0]
        self.assertEqual((back['rc'], back['swapped']), (OK, 2))
        self.assertFalse(client.exists())
        self.assertFalse((self.game / 'bin/x86/steam_appid.txt').exists())
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.emu64)
        # Restore after the steamclient mode: the folder goes, the game's files are the originals.
        self.run_h(self.client())
        r = self.run_h('restore\t%s' % self.game)[0]
        self.assertEqual(r['rc'], OK)
        self.assertFalse(client.exists())
        self.assertFalse((self.game / 'bin/x64/steam_appid.txt').exists())
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)

    def test_steamclient_mode_keeps_the_games_own_appid_file_and_needs_the_bundle(self):
        self.layout()
        (self.game / 'bin/x64/steam_appid.txt').write_text('4000 (game)\n')
        out = self.run_h(self.client(), 'ready\t%s\t64\t%s' % (self.emu, self.game))
        self.assertEqual((out[0]['rc'], out[0]['status']), (E_EMULATOR, E_EMULATOR))   # old runtime bundle: no steamclient
        self.assertEqual((out[1]['ready'], out[1]['present']), (0, 0))
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)
        self.client_bundle()
        (self.emu / 'steamclient64.dll').write_bytes(pe(64, b'no marker'))   # not gbe: refused
        self.assertEqual(self.run_h(self.client())[0]['status'], E_EMULATOR)
        self.client_bundle()
        for bad in ['../up', '/abs', '.hidden']:
            with self.subTest(folder=bad):
                self.assertEqual(self.run_h(self.client(folder=bad))[0]['status'], E_ARGUMENT)
        self.assertEqual(self.run_h(self.client())[0]['rc'], OK)
        self.assertEqual((self.game / 'bin/x64/steam_appid.txt').read_text(), '4000 (game)\n')
        self.assertEqual((self.game / '.ps5steam-steamclient/ps5steam-client.txt').read_text(), 'version=1\n')
        self.assertEqual(self.run_h('restore\t%s' % self.game)[0]['rc'], OK)
        self.assertEqual((self.game / 'bin/x64/steam_appid.txt').read_text(), '4000 (game)\n')   # never ours to remove
        self.assertEqual(self.run_h(self.client(owned='0'))[0]['status'], E_LICENSE)

    def test_refuses_without_confirmed_licence_and_touches_nothing(self):
        self.layout()
        for args in [dict(owned='0'), dict(lic_appid=APPID + 1), dict(lic_steamid=STEAMID + 1), dict(owned='null')]:
            with self.subTest(**args):
                r = self.run_h(self.apply(**args))[0]
                self.assertEqual((r['rc'], r['status']), (E_LICENSE, E_LICENSE))
                self.assertIn('licencji', r['message'])
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)
        self.assertFalse(self.settings().exists())
        self.assertFalse((self.game / 'bin/x64/steam_api64.dll.orig').exists())

    def test_apply_swaps_both_arches_and_writes_settings_from_real_licences(self):
        self.layout()
        out = self.run_h('rule\tWinMyDocuments\tMy Games/Foo/{64BitSteamID}\t1\t0', 'rule\tWinMyDocuments\t../escape\t1\t0',
                         'rule\tMacHome\tLibrary/Foo\t0\t1', 'rule\tWinAppDataRoaming\tFoo\\Saves\t0\t0', 'rule\tgameinstall\tsaves\t1\t0',
                         self.apply(dlcs='4002,4001,4002,0,4000', depots='4011,4010', name='Ch[r]i=s;\x01 Łódź', ticket='0a0b0c', enc='68656c6c6f'))
        r = out[-2]
        self.assertEqual((r['rc'], r['found'], r['swapped'], r['skipped']), (OK, 2, 2, 0))
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.emu64)
        self.assertEqual((self.game / 'bin/x86/STEAM_API.DLL').read_bytes(), self.emu32)
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll.orig').read_bytes(), self.orig64)
        self.assertEqual((self.game / 'bin/x86/STEAM_API.DLL.orig').read_bytes(), self.orig32)
        s = self.settings()
        self.assertEqual((s / 'steam_appid.txt').read_text(), f'{APPID}\n')
        self.assertEqual((s / 'depots.txt').read_text(), '4010\n4011\n')
        app = (s / 'configs.app.ini').read_text()
        self.assertIn('unlock_all=0\n4001=DLC 4001\n4002=DLC 4002\n\n', app)
        self.assertNotIn('4000=', app, 'the game itself is not a DLC')
        self.assertIn('create_specific_dirs=1', app)
        self.assertIn('dir1={::WinMyDocuments::}/My Games/Foo/{::64BitSteamID::}\ndir2={::WinAppDataRoaming::}/Foo/Saves\n', app)
        self.assertNotIn('escape', app)
        self.assertNotIn('Library', app)
        self.assertNotIn('gameinstall', app)
        user = (s / 'configs.user.ini').read_text()
        self.assertIn('account_name=Chris Łódź\n', user)
        self.assertIn(f'account_steamid={STEAMID}\n', user)
        self.assertIn('language=polish\nip_country=PL\nticket=aGVsbG8=\n', user)
        self.assertIn(f'local_save_path=C:\\Program Files (x86)\\Steam\\userdata\\{ACCOUNT}\n', user)
        self.assertEqual((s / 'configs.main.ini').read_text(), OFFLINE_INI)
        self.assertIn('polish', (s / 'supported_languages.txt').read_text().split())
        self.assertEqual((s / 'steam_interfaces.txt').read_text().split(), EXPECTED)
        self.assertEqual((s / 'app_ownership_ticket.bin').read_bytes(), b'\x0a\x0b\x0c')
        self.assertEqual((self.settings('bin/x86') / 'steam_interfaces.txt').read_text().split(), ['SteamFriends015', 'SteamUser019'])
        self.assertTrue((s / 'ps5steam-layer.txt').read_text().startswith('version=1\n'))
        self.assertFalse(list(self.game.rglob('*.ps5steam-tmp')))
        diag = out[-1]['diag']
        self.assertTrue(diag and all(5100 <= res <= 5199 for _, res, _ in diag))

    def test_tavern_rewrites_only_the_lobby_flag_even_with_current_dlls(self):
        self.layout()
        self.client_bundle()
        expected = OFFLINE_INI.replace('disable_lobby_creation=1', 'disable_lobby_creation=0')
        for command, folders in [(self.apply(appid=2683150), ('bin/x64', 'bin/x86')),
                                 (self.client(appid=2683150), ('.ps5steam-steamclient',))]:
            with self.subTest(folders=folders):
                self.assertEqual(self.run_h(command)[0]['rc'], OK)
                files = [self.settings(folder) / 'configs.main.ini' for folder in folders]
                for path in files:
                    self.assertEqual(path.read_text(), expected)
                    path.write_text(OFFLINE_INI)  # previous launcher, same game and runtime
                again = self.run_h(command)[0]
                self.assertEqual((again['rc'], again['swapped']), (OK, 0))
                for path in files:
                    self.assertEqual(path.read_text(), expected)

    def test_apply_is_idempotent_and_follows_runtime_and_game_updates(self):
        self.layout()
        out = self.run_h(self.apply(), self.apply())
        self.assertEqual((out[1]['current'], out[1]['swapped']), (2, 0))
        # Runtime update: a new gbe build replaces the old one; the game's .orig stays.
        self.emu64 = pe(64, b'gbe_fork 64 v2\0GSE Saves\0' + os.urandom(3000))
        (self.emu / 'steam_api64.dll').write_bytes(self.emu64)
        r = self.run_h(self.apply())[0]
        self.assertEqual((r['status'], r['swapped'], r['current']), (OK, 1, 1))
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.emu64)
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll.orig').read_bytes(), self.orig64)
        # Game update: Steam put a newer original back; it becomes the new .orig.
        newer = pe(64, b'\0SteamUser023\0' + os.urandom(100))
        (self.game / 'bin/x64/steam_api64.dll').write_bytes(newer)
        r = self.run_h(self.apply())[0]
        self.assertEqual((r['status'], r['swapped']), (OK, 1))
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll.orig').read_bytes(), newer)
        self.assertEqual((self.settings() / 'steam_interfaces.txt').read_text(), 'SteamUser023\n')
        # Without tickets the old ticket file disappears; without depots, depots.txt too.
        self.run_h(self.apply(ticket='01', depots='1'))
        self.run_h(self.apply())
        self.assertFalse((self.settings() / 'app_ownership_ticket.bin').exists())
        self.assertFalse((self.settings() / 'depots.txt').exists())
        self.assertNotIn('ticket=', (self.settings() / 'configs.user.ini').read_text())

    def test_restore_puts_originals_back_and_cleans_up(self):
        self.layout()
        (self.game / 'bin/x64/notes.txt').write_text('game file')
        out = self.run_h(self.apply(ticket='aa'), f'restore\t{self.game}', f'restore\t{self.game}')
        self.assertEqual((out[1]['status'], out[1]['restored']), (OK, 2))
        self.assertEqual((out[2]['status'], out[2]['restored']), (OK, 0))
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)
        self.assertEqual((self.game / 'bin/x86/STEAM_API.DLL').read_bytes(), self.orig32)
        self.assertFalse((self.game / 'bin/x64/steam_api64.dll.orig').exists())
        self.assertFalse(self.settings().exists())
        self.assertEqual((self.game / 'bin/x64/notes.txt').read_text(), 'game file')
        self.assertEqual(self.run_h(self.apply())[0]['swapped'], 2)

    def test_quantic_dream_gamepad_map_for_gbe_steam_input(self):
        """0.2.0-ps5steam.13: Quantic Dream's engine ("GamepadSetting" action set) gets gbe_fork's Steam Input map,
        which is removed again for a launch without it and on restore (settings folder gone, controller dir too)."""
        self.layout()
        out = self.run_h('qdpad\t1', self.apply())
        self.assertEqual(out[1]['status'], OK)
        for rel in ('bin/x64', 'bin/x86'):
            text = (self.settings(rel) / 'controller/GamepadSetting.txt').read_text()
            lines = text.splitlines()
            self.assertEqual(len(lines), 17)
            for line in ('button_start=START', 'button_a=A', 'dpad_up=DUP', 'left_trigger=DLTRIGGER',
                         'right_stick_click=RSTICK', 'left_stick=LJOY=joystick_move', 'right_stick=RJOY=joystick_move'):
                self.assertIn(line, lines)
        out = self.run_h('qdpad\t0', self.apply())
        self.assertEqual(out[1]['status'], OK)
        self.assertFalse((self.settings() / 'controller').exists())
        self.run_h('qdpad\t1', self.apply(), f'restore\t{self.game}')
        self.assertFalse(self.settings().exists())
        # a folder the player put there is left alone
        self.run_h('qdpad\t1', self.apply())
        (self.settings() / 'controller/mine.txt').write_text('x')
        out = self.run_h('qdpad\t0', self.apply())
        self.assertEqual(out[1]['status'], OK)
        self.assertEqual((self.settings() / 'controller/mine.txt').read_text(), 'x')
        self.assertFalse((self.settings() / 'controller/GamepadSetting.txt').exists())

    def test_restore_after_files_were_repaired_drops_layer_leftovers(self):
        """Verifier: "Sprawdź pliki" or a game update put Valve's DLL back while the layer was on."""
        self.layout()
        self.run_h(self.apply(ticket='aa'))
        (self.game / 'bin/x64/steam_api64.dll').write_bytes(self.orig64)  # repaired to the recorded original
        newer = pe(32, b'\0SteamUser023\0' + os.urandom(64))
        (self.game / 'bin/x86/STEAM_API.DLL').write_bytes(newer)           # updated: .orig holds the older one
        # Interrupted atomic writes from an earlier crash.
        (self.game / 'bin/x64/.steam_api64.dll.ps5steam-tmp').write_bytes(b'partial')
        (self.settings() / '.configs.user.ini.ps5steam-tmp').write_bytes(b'partial')
        r = self.run_h(f'restore\t{self.game}')[0]
        self.assertEqual((r['rc'], r['status'], r['restored']), (OK, OK, 0))
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)
        self.assertEqual((self.game / 'bin/x86/STEAM_API.DLL').read_bytes(), newer)
        self.assertFalse(list(self.game.rglob('*.orig')), 'our copies of the original are gone')
        self.assertFalse(self.settings().exists())
        self.assertFalse(self.settings('bin/x86').exists())
        self.assertFalse(list(self.game.rglob('*ps5steam-tmp')))
        # A .orig the layer cannot vouch for (no state, unknown bytes) is never deleted.
        stranger = self.game / 'bin/x64/steam_api64.dll.orig'
        stranger.write_bytes(b'not ours')
        self.assertEqual(self.run_h(f'restore\t{self.game}')[0]['status'], OK)
        self.assertEqual(stranger.read_bytes(), b'not ours')

    def test_lost_or_damaged_original_is_reported_never_replaced_by_emulator(self):
        self.layout()
        self.run_h(self.apply())
        orig = self.game / 'bin/x64/steam_api64.dll.orig'
        orig.write_bytes(self.orig64[:-1] + b'X')
        out = self.run_h(self.apply(), f'restore\t{self.game}')
        self.assertEqual((out[0]['status'], out[0]['path']), (E_ORIGINAL, 'bin/x64/steam_api64.dll'))
        self.assertEqual(out[1]['status'], E_ORIGINAL)
        self.assertIn('Sprawdź pliki', out[0]['message'])
        orig.write_bytes(self.emu64)
        self.assertEqual(self.run_h(self.apply())[0]['status'], E_ORIGINAL)
        orig.unlink()
        self.assertEqual(self.run_h(self.apply())[0]['status'], E_ORIGINAL)
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.emu64)
        # State lost but .orig intact: still recognised by content and arch.
        orig.write_bytes(self.orig64)
        (self.settings() / 'ps5steam-layer.txt').unlink()
        self.assertEqual(self.run_h(self.apply())[0]['status'], OK)
        self.assertEqual(self.run_h(f'restore\t{self.game}')[0]['restored'], 2)
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)

    def test_unsafe_layouts(self):
        (self.game / 'a/.hidden').mkdir(parents=True)
        (self.game / 'a/.hidden/steam_api.dll').write_bytes(self.orig32)
        outside = self.w / 'outside'
        outside.mkdir()
        (outside / 'steam_api64.dll').write_bytes(self.orig64)
        (self.game / 'linkdir').symlink_to(outside)
        (self.game / 'steam_api.dll').symlink_to(outside / 'steam_api64.dll')
        deep = self.game.joinpath(*['d'] * 12)
        deep.mkdir(parents=True)
        (deep / 'steam_api.dll').write_bytes(self.orig32)
        (self.game / 'wrong').mkdir()
        (self.game / 'wrong/steam_api64.dll').write_bytes(self.orig32)  # PE32 under the 64-bit name
        out = self.run_h(f'find\t{self.game}', self.apply())
        self.assertEqual(out[0]['paths'], ['wrong/steam_api64.dll'])
        self.assertEqual((out[1]['status'], out[1]['found'], out[1]['skipped'], out[1]['swapped']), (OK, 1, 1, 0))
        self.assertEqual((outside / 'steam_api64.dll').read_bytes(), self.orig64)
        self.assertEqual((self.game / 'wrong/steam_api64.dll').read_bytes(), self.orig32)
        self.assertEqual(sorted(p.name for p in (self.game / 'wrong').iterdir()), ['steam_api64.dll'])
        # .orig that is a folder is refused.
        self.layout()
        (self.game / 'bin/x64/steam_api64.dll.orig').mkdir()
        r = self.run_h(self.apply())[0]
        self.assertEqual((r['status'], r['path']), (E_UNSAFE, 'bin/x64/steam_api64.dll'))
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)

    def test_limits_and_bad_emulator(self):
        self.layout()
        (self.emu / 'steam_api64.dll').write_bytes(pe(64, b'no marker'))
        self.assertEqual(self.run_h(self.apply())[0]['status'], E_EMULATOR)
        (self.emu / 'steam_api64.dll').write_bytes(pe(32, b'GSE Saves'))
        self.assertEqual(self.run_h(self.apply())[0]['status'], E_EMULATOR)
        (self.emu / 'steam_api64.dll').unlink()
        self.assertEqual(self.run_h(self.apply())[0]['status'], E_EMULATOR)
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)
        (self.emu / 'steam_api64.dll').write_bytes(self.emu64)
        for i in range(17):
            d = self.game / f'many/{i:02d}'
            d.mkdir(parents=True)
            (d / 'steam_api.dll').write_bytes(self.orig32)
        self.assertEqual(self.run_h(self.apply())[0]['status'], E_LIMIT)
        r = self.run_h(self.apply(dlcs=','.join(str(i) for i in range(1, 4200))))[0]
        self.assertEqual(r['status'], E_ARGUMENT)
        r = self.run_h(self.apply(root=self.w / 'missing'))[0]
        self.assertEqual(r['status'], E_READ)

    def test_crash_at_each_step_is_recoverable(self):
        self.layout()
        for step in ['backup', 'swap', 'settings']:
            with self.subTest(step=step):
                self.run_h(f'fault\t{step}\texit', self.apply(), code=77)
                dll = (self.game / 'bin/x64/steam_api64.dll').read_bytes()
                self.assertIn(dll, [self.orig64, self.emu64])
                r = self.run_h(self.apply())[0]
                self.assertEqual(r['status'], OK)
                self.assertEqual((self.game / 'bin/x64/steam_api64.dll.orig').read_bytes(), self.orig64)
                self.assertEqual(self.run_h(f'restore\t{self.game}')[0]['status'], OK)
                self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)
        r = self.run_h(self.apply(), 'fault\trestore\tfail', f'restore\t{self.game}', f'restore\t{self.game}')
        self.assertEqual((r[2]['status'], r[3]['status']), (E_WRITE, OK))
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.orig64)

    def test_crash_before_steam_appid_txt_keeps_it_recorded_as_ours(self):
        """Review: steam_appid.txt was written before the state recording it; a crash in between left it adopted as
        the game's own forever. The state now names it first, so the next apply creates it and a restore removes it."""
        self.layout(); self.client_bundle()
        client = self.game / '.ps5steam-steamclient'
        self.run_h('fault\tappid-txt\texit', self.client(), code=77)
        self.assertFalse((self.game / 'bin/x64/steam_appid.txt').exists())
        self.assertEqual((client / 'ps5steam-client.txt').read_text(), 'version=1\nappid_txt=bin/x64/steam_appid.txt\n')
        self.assertEqual(self.run_h(self.client())[0]['rc'], OK)
        self.assertEqual((self.game / 'bin/x64/steam_appid.txt').read_text(), f'{APPID}\n')
        self.assertEqual(self.run_h('restore\t%s' % self.game)[0]['rc'], OK)
        self.assertFalse((self.game / 'bin/x64/steam_appid.txt').exists())

    def test_forget_removes_per_account_files(self):
        self.layout()
        out = self.run_h(self.apply(ticket='aa', enc='bb'), f'forget\t{self.game}')
        self.assertEqual(out[1]['status'], OK)
        self.assertFalse((self.settings() / 'configs.user.ini').exists())
        self.assertFalse((self.settings() / 'app_ownership_ticket.bin').exists())
        self.assertEqual((self.game / 'bin/x64/steam_api64.dll').read_bytes(), self.emu64)

    def test_source_sdk_base_apps_owned_by_the_account_are_reported(self):
        # Item 23a (PEERS_2026-11-16, idea from Playden kSourceSdkBaseApps): the Source SDK Base apps the account owns
        # (owns()==1 only: not -2 saved-catalog, not 0) go to owned_app_ids.txt and depots.txt, never to the DLC list.
        out = self.run_h('sdk\t215,243730,243750,999\t4000', 'sdk\t215,243730\t243730', 'sdk\t215,243730,243750\t4000\t2', 'sdk\t\t4000')
        self.assertEqual(out[0]['apps'], [215, 243730, 243750])
        self.assertEqual(out[1]['apps'], [215])                    # 218 is only in a saved catalog; the game itself is skipped
        self.assertEqual(out[2]['apps'], [215, 243730])            # capacity
        self.assertEqual((out[3]['apps'], out[0]['null_owns']), ([], 0))
        self.layout()
        out = self.run_h('ownedapps\t243730,215,0,4000,215', self.apply(depots='4011,4010', dlcs='4001'))
        self.assertEqual(out[1]['status'], OK, out)
        s = self.settings()
        self.assertEqual((s / 'owned_app_ids.txt').read_text(), '215\n243730\n')
        self.assertEqual((s / 'depots.txt').read_text(), '4010\n4011\n215\n243730\n')   # stock gbe: BIsSubscribedApp reads depots
        app = (s / 'configs.app.ini').read_text()
        self.assertNotIn('215=', app); self.assertIn('4001=DLC 4001\n', app)
        # Without depots the owned apps alone make depots.txt; an apply without them removes both files again.
        self.run_h('ownedapps\t215', self.apply())
        self.assertEqual(((s / 'depots.txt').read_text(), (s / 'owned_app_ids.txt').read_text()), ('215\n', '215\n'))
        out = self.run_h(f'forget\t{self.game}')
        self.assertFalse((s / 'owned_app_ids.txt').exists())       # per-account
        self.run_h('ownedapps\t215', self.apply())
        self.run_h(self.apply())
        self.assertFalse((s / 'owned_app_ids.txt').exists()); self.assertFalse((s / 'depots.txt').exists())
        # Too many: refused as an invalid identity, nothing half-written.
        self.run_h('ownedapps\t' + ','.join(str(i) for i in range(1, 18)), self.apply())
        self.assertFalse((s / 'owned_app_ids.txt').exists())
        self.assertEqual(self.run_h('ownedapps\t' + ','.join(str(i) for i in range(1, 18)), self.apply())[1]['status'], E_ARGUMENT)
        self.run_h('ownedapps\t215', self.apply())
        self.assertEqual(self.run_h('restore\t%s' % self.game)[0]['rc'], OK)
        self.assertFalse((s / 'owned_app_ids.txt').exists())
        # Review: the steamclient mode writes the same files beside its steamclient; logout removes them there too.
        self.client_bundle(); client = self.game / '.ps5steam-steamclient' / 'steam_settings'
        self.assertEqual(self.run_h('ownedapps\t218', self.client(depots='4010'))[1]['rc'], OK)
        self.assertEqual(((client / 'owned_app_ids.txt').read_text(), (client / 'depots.txt').read_text()), ('218\n', '4010\n218\n'))
        self.assertEqual(self.run_h(f'forget\t{self.game}')[0]['rc'], OK)
        self.assertFalse((client / 'owned_app_ids.txt').exists())

    def test_interface_scan_matches_gbe_reference(self):
        rng = random.Random(5)
        names = ['SteamClient017', 'SteamClient021', 'SteamUser023', 'SteamGameServer015', 'SteamGameServerStats001',
                 'SteamMatchMakingServers002', 'SteamMatchMaking009', 'STEAMHTTP_INTERFACE_VERSION003', 'SteamNetworkingUtils004',
                 'STEAMCONTROLLER_INTERFACE_VERSION', 'SteamController008', 'STEAMUGC_INTERFACE_VERSION020', 'xSteamApps008y',
                 'SteamUtils', 'SteamFriends017', 'STEAMHTMLSURFACE_INTERFACE_VERSION_005', 'SteamInput006', 'SteamUser021']
        for case in range(25):
            blob = bytearray(os.urandom(rng.randint(0, 200000)))
            for _ in range(rng.randint(0, 12)):
                n = rng.choice(names).encode()
                at = rng.randint(0, len(blob))
                blob[at:at] = n + (b'\0' if rng.random() < 0.7 else b'')
            if case == 0:  # a name straddling the 64 KiB read boundary
                blob = bytearray(b'\0' * (65536 - 6) + b'SteamUser021\0')
            path = self.w / f'blob{case}'
            path.write_bytes(bytes(blob))
            with self.subTest(case=case):
                r = self.run_h(f'interfaces\t{path}')[0]
                self.assertEqual(r['rc'], 0)
                self.assertEqual(r['same'], 1)
                self.assertEqual(r['text'].split(), reference_interfaces(bytes(blob)))
        self.assertEqual(self.run_h('small')[0]['rc'], -1)

    def test_pe_language_remote_and_messages(self):
        cases = {'pe32': pe(32), 'pe64': pe(64), 'mismatch': bytes(pe(64))[:0x98] + b'\x0b\x01' + bytes(pe(64))[0x9a:],
                 'short': b'MZ', 'nope': b'ZM' + bytes(200), 'far': b'MZ' + bytes(58) + struct.pack('<I', 5000) + bytes(100)}
        for name, data in cases.items():
            (self.w / name).write_bytes(data)
        out = self.run_h(*[f'pe\t{self.w / n}' for n in cases], 'lang\tpolish', 'lang\tPolish', 'lang\tklingon',
                         f'remote\t{self.w}/pfx/\t{STEAMID}\t{APPID}', 'messages')
        self.assertEqual([x['arch'] for x in out[:6]], [32, 64, 0, 0, 0, 0])
        self.assertEqual([x['valid'] for x in out[6:9]], [1, 0, 0])
        self.assertEqual(out[9]['path'], f'{self.w}/pfx/drive_c/Program Files (x86)/Steam/userdata/{ACCOUNT}/{APPID}/remote')
        self.assertEqual(out[10]['rc'], -1)
        self.assertEqual(out[11]['ok'], 1)
        self.assertIn('Nieznany', out[11]['unknown'])
        r = self.run_h(self.apply(language='klingon', name='', country='pl'))[0]
        self.assertEqual(r['found'], 0)
        self.layout()
        r = self.run_h(self.apply(language='klingon', name='\x7f[]', country='pl'))[0]
        self.assertEqual(r['status'], OK)
        user = (self.settings() / 'configs.user.ini').read_text()
        self.assertIn('account_name=PS5 PC Game Launcher\nacc', user)
        self.assertIn('language=english\n', user)
        self.assertNotIn('ip_country', user)
        self.assertEqual(self.run_h(self.apply(name='Zo\u0119'))[0]['status'], OK)
        self.assertIn('account_name=Zo\u0119\n', (self.settings() / 'configs.user.ini').read_text())
        raw = b'  A\xff\xc3B\xe2\x82\xc0\xafC\xed\xa0\x80D;#\r\n  '  # invalid/overlong/surrogate UTF-8, INI syntax
        self.assertEqual(self.run_h(self.apply(name='hex:' + raw.hex()))[0]['status'], OK)
        self.assertIn('account_name=ABCD\n', (self.settings() / 'configs.user.ini').read_text())

    def test_system_language_mapping_override_and_settings_choices(self):
        # SCE_SYSTEM_PARAM_LANG_*: 16 Polish, 1 en-US, 18 en-GB, 17 pt-BR, 20 es-LA, 9 Korean, 11 zh-Hans, 30 Ukrainian.
        out = self.run_h('syslang\t0\t16\t-', 'syslang\t0\t1\t-', 'syslang\t0\t18\t-', 'syslang\t0\t17\t-', 'syslang\t0\t20\t-',
                         'syslang\t0\t9\t-', 'syslang\t0\t11\t-', 'syslang\t0\t30\t-', 'syslang\t0\t99\t-', 'syslang\t0\t-3\t-',
                         'syslang\t-1\t16\t-', 'syslang\t0\t16\tgerman', 'syslang\t0\t16\tklingon', 'syslang\t0\t16\t', 'choices')
        self.assertEqual([x['system'] for x in out[:11]], ['polish', 'english', 'english', 'brazilian', 'latam', 'koreana', 'schinese',
                                                            'ukrainian', 'english', 'english', 'english'])
        self.assertEqual([x['resolved'] for x in out[:11]], [x['system'] for x in out[:11]])
        # override wins only when gbe knows it; unknown/empty = automatic
        self.assertEqual([x['resolved'] for x in out[11:14]], ['german', 'polish', 'polish'])
        lst = out[14]['list']
        self.assertEqual(lst[0], ['', 0, '', 0])
        self.assertEqual(lst[-1], ['', 0, '', 0])                      # out of range
        self.assertEqual(lst[1], ['polish', 1, 'polski', 1])           # Polish first in the settings
        names = [x[0] for x in lst[1:-1]]
        self.assertEqual(len(names), len(set(names)))
        self.assertTrue(all(x[3] == 1 and x[2] for x in lst[1:-1]))    # every choice is a gbe language with a Polish label
        self.assertEqual([x[1] for x in lst[1:-1]], list(range(1, len(lst) - 1)))
        self.assertEqual(len(out[14]['map']), 34)
        self.assertTrue(all(m in names for m in out[14]['map']))      # every system language maps to a choice


    def test_game_language_fallback_like_the_steam_client(self):
        """docs/GAME_PROFILES.md "Język gry": a language the game lacks becomes English, else the game's first language."""
        dirt = 'brazilian,english,french,german,italian,russian,spanish'
        out = self.run_h(f'effective\tpolish\t{dirt}', f'effective\tgerman\t{dirt}', 'effective\tpolish\t',
                         'effective\tpolish\tjapanese,german', 'effective\tklingon\tfrench', 'effective\t-\tfrench,english',
                         'effective\tlatam\tkoreana,schinese', 'effective\tpolish\tklingon')
        got = [(x['language'], x['reason'], x['note']) for x in out[:8]]
        self.assertEqual(got, [('english', 2, 'polski niedostępny — angielski'), ('german', 0, ''), ('polish', 1, ''),
                               ('german', 3, 'polski niedostępny — niemiecki'),
                               ('french', 3, 'angielski niedostępny — francuski'),   # "klingon": the console language (host: english)
                               ('english', 0, ''),
                               ('koreana', 3, 'hiszpański (Ameryka Łacińska) niedostępny — koreański'),
                               ('polish', 1, '')])                                   # unknown names only: nothing known
        self.assertEqual([x['choices'] for x in out[:4]], [7, 7, 30, 2])            # picker: the game's languages, all when unknown
        self.assertEqual((out[0]['first'], out[2]['first']), ('english', 'polish'))  # settings order
        self.assertEqual((out[0]['note_len'], out[0]['tiny_rc'], out[1]['tiny_rc']), (len('polski niedostępny — angielski'.encode()), -1, 0))

    def test_game_languages_from_depots_and_supported_languages_file(self):
        out = self.run_h('depotlangs\tenglish,french,german,italian,spanish,russian,brazilian,', 'depotlangs\t,',
                         'depotlangs\tgerman', 'depotlangs\tpolish:lv,russian:mac,', 'depotlangs\tklingon', 'depotlangs\tenglish,schinese:cn,german')
        self.assertEqual(out[0]['names'], ['english', 'german', 'french', 'spanish', 'italian', 'brazilian', 'russian'])
        self.assertEqual(out[1]['mask'], 0)                                   # no language attribute: nothing known
        self.assertEqual(out[2]['names'], ['english', 'german'])              # English lives in the base depots
        self.assertEqual(out[3]['mask'], 0)                                   # lowviolence / other OS depots do not count
        self.assertEqual(out[4]['mask'], 0)
        self.assertEqual(out[5]['names'], ['english', 'german'])              # a Steam China realm depot does not count (23b)
        # supported_languages.txt: the game's own languages (+ the configured one) when known, else every gbe language.
        self.layout()
        out = self.run_h('idlangs\tenglish,french', self.apply(language='english'))
        self.assertEqual(out[1]['status'], OK, out)
        self.assertEqual((self.settings() / 'supported_languages.txt').read_text().split(), ['english', 'french'])
        out = self.run_h('idlangs\tfrench', self.apply(language='german'))
        self.assertEqual((self.settings() / 'supported_languages.txt').read_text().split(), ['french', 'german'])
        out = self.run_h('idlangs\t', self.apply(language='german'))
        self.assertEqual(len((self.settings() / 'supported_languages.txt').read_text().split()), 30)

    # ---- Steam Input map (PEERS_2026-11-16 item 33a) ----
    def test_steam_input_sets_written_listed_replaced_and_restored(self):
        """steam_input_load's sets -> steam_settings/controller/<set>.txt beside every DLL, listed in ps5steam-input.txt; a
        set an earlier launch wrote and this one lacks is removed, the player's own file is never overwritten or removed;
        no map removes ours; restore removes everything the layer wrote."""
        self.layout()
        out = self.run_h('inputset\tInGame\tJump=A|Move=LJOY=joystick_move|', 'inputset\tMenu\tUp=DUP,DLJOYUP|', self.apply())
        self.assertEqual((out[2]['status'], out[2]['input_sets']), (OK, 2))
        for rel in ('bin/x64', 'bin/x86'):
            c = self.settings(rel) / 'controller'
            self.assertEqual((c / 'InGame.txt').read_text(), 'Jump=A\nMove=LJOY=joystick_move\n')
            self.assertEqual((c / 'Menu.txt').read_text(), 'Up=DUP,DLJOYUP\n')
            self.assertEqual((self.settings(rel) / 'ps5steam-input.txt').read_text(), 'version=1\nInGame\nMenu\n')
        c = self.settings() / 'controller'
        (c / 'Custom.txt').write_text('mine')
        out = self.run_h('inputset\tInGame\tJump=B|', 'inputset\tCustom\tX=Y|', self.apply())
        self.assertEqual((out[2]['status'], out[2]['input_sets']), (OK, 2))          # last folder (bin/x86) has no Custom.txt
        self.assertEqual((self.settings('bin/x86') / 'ps5steam-input.txt').read_text(), 'version=1\nInGame\nCustom\n')
        self.assertEqual(((c / 'InGame.txt').read_text(), (c / 'Custom.txt').read_text()), ('Jump=B\n', 'mine'))
        self.assertFalse((c / 'Menu.txt').exists())
        self.assertEqual((self.settings() / 'ps5steam-input.txt').read_text(), 'version=1\nInGame\n')
        out = self.run_h('inputempty', self.apply())                                  # nothing converted: ours go
        self.assertEqual((out[1]['status'], out[1]['input_sets']), (OK, 0))
        self.assertFalse((c / 'InGame.txt').exists())
        self.assertFalse((self.settings() / 'ps5steam-input.txt').exists())
        self.assertEqual((c / 'Custom.txt').read_text(), 'mine')
        self.run_h('inputset\tInGame\tJump=A|', self.apply(), f'restore\t{self.game}')
        self.assertFalse((c / 'InGame.txt').exists())
        self.assertEqual((c / 'Custom.txt').read_text(), 'mine')                        # the player's file stays
        self.assertFalse((self.settings('bin/x86') / 'controller').exists())

    def test_steam_input_forged_list_cannot_reach_outside_the_controller_folder(self):
        """Review 2026-11-16/17: ps5steam-input.txt lives in the game folder; names that are not plain set names ("..", "/",
        dots) are ignored, so a forged list never removes a file outside steam_settings/controller/."""
        self.layout()
        self.run_h(self.apply())
        victim = self.game / 'bin/x64/keep.txt'
        victim.write_text('keep')
        (self.settings() / 'controller').mkdir()
        (self.settings() / 'controller/Ok.txt').write_text('Jump=A\n')
        (self.settings() / 'ps5steam-input.txt').write_text('version=1\n../../keep\n..\n/etc/hosts\nkeep.txt\nOk\n')
        out = self.run_h('inputnone', self.apply())
        self.assertEqual(out[1]['status'], OK)
        self.assertEqual(victim.read_text(), 'keep')
        self.assertFalse((self.settings() / 'controller/Ok.txt').exists())          # the one plain name: ours, removed
        self.assertFalse((self.settings() / 'ps5steam-input.txt').exists())
        (self.settings() / 'ps5steam-input.txt').write_text('version=2\nOk\n')           # unknown version: nothing taken from it
        (self.settings() / 'controller').mkdir(exist_ok=True)
        (self.settings() / 'controller/Ok.txt').write_text('mine')
        self.run_h('inputnone', self.apply())
        self.assertEqual((self.settings() / 'controller/Ok.txt').read_text(), 'mine')

    def test_steam_input_gamepadsetting_wins_over_the_quantic_dream_map(self):
        self.layout()
        out = self.run_h('qdpad\t1', 'inputset\tGamepadSetting\tbutton_a=A|', self.apply())
        self.assertEqual(out[2]['status'], OK)
        qd = self.settings() / 'controller/GamepadSetting.txt'
        self.assertEqual(qd.read_text(), 'button_a=A\n')
        self.run_h('qdpad\t1', 'inputnone', self.apply())                              # no map: the QD map again
        self.assertEqual(len(qd.read_text().splitlines()), 17)
        self.run_h('qdpad\t1', 'inputset\tGamepadSetting\tbutton_b=B|', self.apply())  # QD file is ours: replaced
        self.assertEqual(qd.read_text(), 'button_b=B\n')
        self.run_h('qdpad\t0', 'inputnone', self.apply())
        self.assertFalse(qd.exists())
        self.assertFalse((self.settings() / 'controller').exists())

    def test_steam_input_in_steamclient_mode_and_limits(self):
        self.layout(); self.client_bundle()
        out = self.run_h('inputset\tInGame\tJump=A|', self.client())
        self.assertEqual((out[1]['rc'], out[1]['input_sets']), (OK, 1))
        client = self.game / '.ps5steam-steamclient/steam_settings'
        self.assertEqual((client / 'controller/InGame.txt').read_text(), 'Jump=A\n')
        self.run_h(self.apply())                                                         # back to the library: folder gone
        self.assertFalse(client.exists())
        # empty text, an invalid name and a duplicate (any case) are skipped, never written
        out = self.run_h('inputset\tA\t', 'inputset\tbad name\tX=A|', 'inputset\tSet\tX=A|', 'inputset\tSET\tY=B|', self.apply())
        self.assertEqual((out[4]['status'], out[4]['input_sets']), (OK, 1))
        self.assertEqual(sorted(p.name for p in (self.settings() / 'controller').iterdir()), ['Set.txt'])

    # ---- local copies of Steam games (PEERS_2026-11-16 item 33b) ----
    def local_copy(self, dll=None, appid_txt=None):
        (self.game / 'Bin').mkdir(parents=True, exist_ok=True)
        (self.game / 'Bin/Game.exe').write_bytes(pe(64, b'game'))
        if dll is not None:
            (self.game / 'Bin/steam_api64.dll').write_bytes(dll)
        if appid_txt is not None:
            (self.game / 'Bin/steam_appid.txt').write_text(appid_txt)

    def test_valve_signature_recognition(self):
        files = {'valve64': signed_pe(64, extra=ORIGINAL_STRINGS), 'valve32': signed_pe(32), 'other': signed_pe(64, b'Contoso Ltd.'),
                 'plain': pe(64), 'beyond': signed_pe(64, cert_size=4096), 'nodirs': signed_pe(64, count=4), 'notpe': b'MZ' + b'\0' * 100}
        for name, data in files.items():
            (self.w / name).write_bytes(data)
        os.symlink(self.w / 'valve64', self.w / 'link')
        out = self.run_h(*['signed\t%s' % (self.w / n) for n in list(files) + ['link', 'missing']])
        self.assertEqual([x['rc'] for x in out[:-1]], [1, 1, 0, 0, 0, 0, 0, -1, -1])

    def test_local_copy_with_valve_library_round_trips(self):
        """A copy of an owned Steam game: Valve's signed library is swapped like an installed game's (steam_appid.txt
        beside the start file first, the cover match after it), and restore puts it back."""
        valve = signed_pe(64, extra=ORIGINAL_STRINGS)
        self.local_copy(valve, '4000\n')
        out = self.run_h(f'local\t{self.game}\tBin/Game.exe\t64\t77', f'applylocal\t{self.game}\tBin/Game.exe\t64\t77\t{self.emu}\t{STEAMID}\t0')
        look, refused = out[0], out[1]
        self.assertEqual((look['rc'], look['verdict'], look['dlls'], look['valve'], look['add'], look['appids']), (0, 1, 1, 1, 0, [[4000, 1], [77, 3]]))
        self.assertEqual((refused['status'], (self.game / 'Bin/steam_api64.dll').read_bytes()), (E_LICENSE, valve))   # not owned: untouched
        self.assertFalse((self.game / 'Bin/steam_settings').exists())
        done = self.run_h(f'applylocal\t{self.game}\tBin/Game.exe\t64\t77\t{self.emu}\t{STEAMID}\t1')[0]
        self.assertEqual((done['rc'], done['appid'], done['swapped'], done['added']), (OK, 4000, 1, 0))
        self.assertEqual((self.game / 'Bin/steam_api64.dll.orig').read_bytes(), valve)
        self.assertEqual((self.game / 'Bin/steam_settings/steam_appid.txt').read_text(), '4000\n')
        again = self.run_h(f'local\t{self.game}\tBin/Game.exe\t64\t0')[0]
        self.assertEqual((again['verdict'], again['valve'], again['layered']), (1, 0, 1))                            # ours now
        self.assertEqual(self.run_h(f'restore\t{self.game}')[0]['restored'], 1)
        self.assertEqual((self.game / 'Bin/steam_api64.dll').read_bytes(), valve)

    def test_local_copy_missing_library_is_added_and_removed(self):
        self.local_copy()
        out = self.run_h(f'local\t{self.game}\tBin/Game.exe\t64\t0', f'local\t{self.game}\tBin/Game.exe\t64\t4000',
                         f'local\t{self.game}\tBin/Game.exe\t0\t4000',
                         f'applylocal\t{self.game}\tBin/Game.exe\t64\t4000\t{self.emu}\t{STEAMID}\t1',
                         f'applylocal\t{self.game}\tBin/Game.exe\t64\t4000\t{self.emu}\t{STEAMID}\t1')
        self.assertEqual((out[0]['verdict'], out[0]['add']), (2, 64))            # no AppID anywhere
        self.assertEqual((out[1]['verdict'], out[1]['appids']), (1, [[4000, 3]]))
        self.assertEqual(out[2]['verdict'], 0)                                    # no regular import: nothing to do
        self.assertEqual((out[3]['rc'], out[3]['added'], out[3]['found'], out[3]['current']), (OK, 1, 1, 1))
        self.assertEqual((out[4]['rc'], out[4]['added'], out[4]['current']), (OK, 0, 1))   # already there: kept
        dll = self.game / 'Bin/steam_api64.dll'
        self.assertEqual(dll.read_bytes(), self.emu64)
        self.assertTrue((self.game / 'Bin/steam_api64.dll.ps5steam-added').read_text().startswith('PS5 PC Game Launcher'))
        self.assertFalse((self.game / 'Bin/steam_api64.dll.orig').exists())
        self.assertFalse((self.game / 'Bin/steam_settings/steam_interfaces.txt').exists())   # no original to scan
        r = self.run_h(f'restore\t{self.game}')[0]
        self.assertEqual((r['rc'], r['restored']), (OK, 1))
        self.assertFalse(dll.exists())
        self.assertFalse((self.game / 'Bin/steam_api64.dll.ps5steam-added').exists())
        self.assertFalse((self.game / 'Bin/steam_settings').exists())
        # a gbe library without our note or .orig is somebody else's setup: left alone
        dll.write_bytes(self.emu64)
        self.assertEqual(self.run_h(f'local\t{self.game}\tBin/Game.exe\t64\t4000')[0]['verdict'], 3)

    def test_local_copy_other_emulators_unsigned_and_refusals(self):
        self.local_copy(signed_pe(64), '4000\n')
        (self.game / 'Bin/STEAM_EMU.INI').write_text('[Settings]')
        self.assertEqual(self.run_h(f'local\t{self.game}\tBin/Game.exe\t64\t0')[0]['verdict'], 3)
        os.remove(self.game / 'Bin/STEAM_EMU.INI')
        (self.game / 'cream_api.ini').write_text('x')                                # in the root
        self.assertEqual(self.run_h(f'local\t{self.game}\tBin/Game.exe\t64\t0')[0]['verdict'], 3)
        os.remove(self.game / 'cream_api.ini')
        (self.game / 'Bin/steam_api64.dll').write_bytes(pe(64, b'unsigned'))
        out = self.run_h(f'local\t{self.game}\tBin/Game.exe\t64\t0',
                         f'applylocal\t{self.game}\tBin/Game.exe\t64\t0\t{self.emu}\t{STEAMID}\t1')
        self.assertEqual((out[0]['verdict'], out[0]['unsigned']), (4, 1))
        self.assertEqual(out[1]['status'], E_ARGUMENT)                              # not READY: nothing touched
        self.assertFalse((self.game / 'Bin/steam_api64.dll.orig').exists())
        out = self.run_h(f'local\t{self.game}\t../x.exe\t64\t0', f'local\t{self.game}\tBin/Game.exe\t48\t0', f'local\t{self.w}/none\tx.exe\t0\t0')
        self.assertEqual([(x['rc'], x['errno']) for x in out[:3]], [(-1, 22), (-1, 22), (-1, 2)])
        # a .orig beside a library to add: refused as unsafe, nothing written
        os.remove(self.game / 'Bin/steam_api64.dll')
        (self.game / 'Bin/steam_api64.dll.orig').write_bytes(b'x')
        out = self.run_h(f'applylocal\t{self.game}\tBin/Game.exe\t64\t4000\t{self.emu}\t{STEAMID}\t1')
        self.assertEqual(out[0]['status'], E_UNSAFE)
        self.assertFalse((self.game / 'Bin/steam_api64.dll').exists())
        self.assertFalse((self.game / 'Bin/steam_api64.dll.ps5steam-added').exists())

    def test_local_copy_with_coldclientloader(self):
        """Cooking Simulator's PC setup: gbe's ColdClientLoader starts the game with Valve's library; the console cannot
        run the loader, so its ini names the real start file and the AppID, and the library layer takes over."""
        self.local_copy(signed_pe(64))
        (self.game / 'steamclient_loader_x64.exe').write_bytes(pe(64, b'loader'))
        (self.game / 'SmartSteamEmu.ini').write_text('x')                           # the loader's folder: not a foreign marker
        (self.game / 'ColdClientLoader.ini').write_text('# loader\r\n[SteamClient]\r\nExe = "bin\\game.EXE"\r\nAppId=4000\r\n'
                                                      'SteamClientDll=steamclient.dll\r\n[Injection]\r\nAppId=1\r\n')
        out = self.run_h(f'local\t{self.game}\tsteamclient_loader_x64.exe\t0\t77', f'local\t{self.game}\tBin/Game.exe\t64\t77')
        self.assertEqual((out[0]['loader'], out[0]['loader_exe'], out[0]['markers'], out[0]['appids']), (1, 'Bin/Game.exe', 0, [[4000, 2], [77, 3]]))
        self.assertEqual((out[1]['verdict'], out[1]['loader']), (1, 1))
        for exe in ('..\\outside.exe', 'C:\\Games\\game.exe', 'bin\\missing.exe', 'bin\\steam_api64.dll'):
            (self.game / 'ColdClientLoader.ini').write_text('[SteamClient]\nExe=%s\n' % exe)
            self.assertEqual(self.run_h(f'local\t{self.game}\tsteamclient_loader_x64.exe\t0\t0')[0]['loader_exe'], '', exe)

if __name__ == '__main__':
    unittest.main()
