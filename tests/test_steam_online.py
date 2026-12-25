# SPDX-License-Identifier: GPL-3.0-or-later
"""Native integration over the synthetic game_launch harness. Never contacts Steam."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from tests import test_game_launch as gl

ROOT = gl.ROOT
SO = ROOT / 'steam_online'
CAPS = ('return', 'exit', 'child_processes', 'steam_online')
OWNER = gl.STEAMID


class OnlineLaunch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        gl.GameLaunchTests.setUpClass()
        cls.addClassCleanup(gl.GameLaunchTests.tearDownClass)
        cls.binary = Path(gl.GameLaunchTests.tmp.name) / 'integrated'
        sources = gl.SOURCES + ['steam_online_app.c', 'steam_online_store.c', 'steam_native.c']
        module = ['ceg.c', 'menu.c', 'friends.c', 'storage.c', 'session.c', 'workshop.c', 'workshop_export.c', 'host/core/shc.c']
        subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-ffunction-sections', '-fdata-sections', '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections',
                        '-pthread', '-DAPP_PATHS_TEST', '-DGAME_FIXES_TEST', '-DGAME_LAUNCH_TEST', '-DPS5PCGL_STEAM_ONLINE=1',
                        '-I', ROOT / 'src', '-I', SO, '-I', ROOT / '.toolchain/mbedtls-3.6.7/include',
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-idirafter', ROOT / 'third_party/libmspack/mspack',
                        ROOT / 'tests/game_launch_harness.c', ROOT / 'tests/steam_online_fixture.c',
                        *[ROOT / 'src' / s for s in sources], *[SO / s for s in module],
                        ROOT / '.toolchain/tls/host/libmbedtls.a', '-o', cls.binary], check=True)

    def setUp(self):
        self.g = gl.GameLaunchTests()
        # The runtime grammar limits an environment value to 95 bytes, including Z:.
        self.g.tmp = tempfile.TemporaryDirectory(dir='/tmp')
        self.addCleanup(self.g.tmp.cleanup)
        self.g.setUp()
        self.addCleanup(self.g.tearDown)
        self.old = self.g.bin
        self.g.bin = self.binary
        self.root = self.g.private / 'steam-online'
        self.prefix = self.g.work / 'prospero/prefixes/steam-220'
        self.token = self.prefix / 'drive_c/ps5pcgl/online-session.txt'

    def options(self, mode=1, keep=0, owner=OWNER):
        path = self.root / f'account-{owner}' / 'steam-220.online'
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(bytes([1, mode, 0, keep, int(mode != 0), 0, 0, 0]))

    def test_profile_bytes_and_installed_files_unchanged(self):
        g = self.g
        g.runtime(caps=CAPS)
        g.install(stub='3.1')
        g.epic_game()
        g.local_dir = g.local_game()
        gog = g.private / 'games/gog-5'
        gog.mkdir(parents=True)
        (gog / 'Game.exe').write_bytes(g.exes[('none', gl.APPID)])
        self.assertEqual(g.h('gogrecord', gog, 'Game.exe', appid=(2 << 28) | 5, gog_exe='Game.exe', gog_workdir='', gog_args='')['rc'], 0)
        self.options(owner=OWNER+1)   # another account's consent must have no effect
        initial = g.work.with_name(g.work.name + '-snapshot')
        shutil.copytree(g.work, initial)
        def run(binary):
            g.bin = binary
            result = {}
            for stem, launch in [('steam-220', g.run_launch), ('local-5', g.local_launch), ('epic-7', g.epic_launch),
                                 ('gog-5', lambda cmd: g.h(cmd, appid=(2 << 28) | 5, game=gog))]:
                out = launch('prepare')
                self.assertEqual(out['prepare']['rc'], 0, out)
                result[stem] = (g.work / 'prospero/profiles' / (stem + '.profile')).read_bytes()
            for f in (g.private / 'games').rglob('*'):
                if f.is_file():
                    result[str(f.relative_to(g.private))] = f.read_bytes()
            return result
        old = run(self.old)
        # Preserve the input manifests' inode and ctime (part of the startfiles cache key).
        for path in sorted(g.work.rglob('*'), reverse=True):
            original = initial / path.relative_to(g.work)
            if path.is_symlink() or not original.exists():
                if path.is_symlink() or path.is_file():
                    path.unlink()
                else:
                    path.rmdir()
            elif path.is_file() and path.read_bytes() != original.read_bytes():
                shutil.copy2(original, path)
        new = run(self.binary)
        self.assertEqual(old.keys(), new.keys())
        for path in old:
            self.assertTrue(old[path] == new[path], path)

    def setup_game(self, caps=CAPS, stub='none'):
        g = self.g
        g.runtime(caps=caps)
        g.orig64 = g.exes[('none', gl.APPID)]
        g.install(stub=stub)
        self.options()

    def launch(self, cmd='prepare', **kw):
        return self.g.run_launch(cmd, installdir='Fixture', presence=1, **kw)

    def test_risk_prompts_friends_and_workshop(self):
        self.setup_game()
        self.options(0)
        out = self.launch()
        self.assertEqual(out['prepare']['rc'], 0, out)
        self.assertEqual(self.g.h('online-panel', game=self.g.game)['rc'], 0)

    def test_return_and_revoke(self):
        self.setup_game()
        self.options(keep=1)
        result = self.launch('start')
        self.assertEqual(result['prepare']['rc'], 0, result)
        self.assertEqual((result['start']['rc'], result['presence_calls']), (0, 0), result)
        self.assertTrue((self.root / 'pending-220').exists())
        self.assertEqual(self.token.stat().st_mode & 0o777, 0o600)
        profile = self.g.profile_text()
        for word in ('fixture-login', 'synthetic.', str(OWNER), 'online-session.txt', 'PW_DEBUG_REGS'):
            self.assertNotIn(word, profile)
        for word in ('PW_CHILDREN=1', 'PW_HELPER_READY=90:', 'PW_REAL_NETTABLES=1', '/client/steam.exe'):
            self.assertIn(word, profile)
        self.assertEqual(self.g.h('online-recover')['rc'], 0)
        self.assertTrue(self.token.exists())
        self.assertTrue((self.root / 'kept-220').exists())
        self.assertFalse((self.root / 'pending-220').exists())
        self.assertEqual(self.launch(online_tile=1)['prepare']['rc'], 0)
        self.assertEqual(self.g.h('online-recover', steamid=OWNER+1)['rc'], 0)
        self.assertFalse(self.token.exists())

    def test_cleanup_failure_replayed_and_offline_ids_removed(self):
        self.setup_game()
        out = self.launch()
        self.assertEqual(out['prepare']['rc'], 0, out)
        self.token.unlink()
        self.token.mkdir()
        self.assertEqual(self.g.h('online-recover')['warning'], 1)
        self.assertTrue((self.root / 'pending-220').exists())
        self.assertNotEqual(self.launch()['prepare']['rc'], 0)
        self.token.rmdir()
        self.assertEqual(self.g.h('online-logout')['warning'], 0)
        self.assertFalse((self.root / 'online.account').exists())
        self.options(0)
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        self.assertFalse((self.g.game / 'bin/.ps5pcgl-online-appid').exists())
        self.assertFalse((self.g.game / 'bin/steam_appid.txt').exists())

    def test_partial_scan_keeps_positive_and_warns_on_negative(self):
        self.setup_game(caps=(*CAPS, 'debug_registers'))
        (self.g.game / 'ignored.exe').symlink_to('bin/Game.exe')
        out = self.launch()['prepare']
        self.assertEqual((out['rc'], out['online_scan_hint'], out['online_ceg']), (0, 1, 0), out)
        self.assertNotIn('PW_DEBUG_REGS', self.g.profile_text())
        self.options(2)
        with (self.g.game / 'bin/Game.exe').open('ab') as f:
            f.write(b'steam_drm_ipc')
        out = self.launch()['prepare']
        self.assertEqual((out['rc'], out['online_scan_hint'], out['online_ceg']), (0, 0, 1), out)
        self.assertIn('PW_DEBUG_REGS=1', self.g.profile_text())

    def test_ceg_requires_second_flag(self):
        self.setup_game()
        self.options(2)
        with (self.g.game / 'bin/Game.exe').open('ab') as f:
            f.write(b'steam_drm_ipc')
        self.assertNotEqual(self.launch()['prepare']['rc'], 0)
        self.g.runtime(caps=(*CAPS, 'debug_registers'))
        self.assertEqual(self.g.h('override', env_fill=5)['rc'], 0)
        out = self.launch()
        self.assertEqual(out['prepare']['rc'], 0, out)
        text = self.g.profile_text()
        self.assertIn('PW_DEBUG_REGS=1', text)
        self.assertIn('PW_HELPER_READY=120:', text)
        self.assertEqual(len(self.g.env_lines(text)), 5)
        self.assertNotIn('PW_FILL', text)
        self.assertEqual(out['prepare']['online_ceg'], 1)
        self.options(0)
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        self.assertEqual(len([v for v in self.g.env_lines(self.g.profile_text()) if v.startswith('PW_FILL')]), 5)

    def test_cancel_capability_and_profile_conflict(self):
        self.setup_game(caps=('return', 'exit', 'child_processes'))
        self.assertNotEqual(self.launch()['prepare']['rc'], 0)
        self.g.runtime(caps=CAPS)
        self.assertEqual(self.launch(cancel_stage=4)['prepare']['error'], gl.E['CANCELLED'])
        self.g.h('override', env_a='PW_CHILDREN=0')
        self.assertNotEqual(self.launch()['prepare']['rc'], 0)
        self.assertFalse(self.token.exists())

    def test_original_exe_and_library_restored_before_online(self):
        self.setup_game(stub='3.1')
        g = self.g
        exe = g.game / 'bin/Game.exe'
        original = exe.read_bytes()
        for unity in (False, True):
            with self.subTest(unity=unity):
                if unity:
                    (g.game / 'bin/Game_Data').mkdir()
                self.options(0)
                self.assertEqual(self.launch()['prepare']['unwrapped'], 1)
                self.options()
                result = self.launch()
                self.assertEqual(result['prepare']['rc'], 0, result)
                self.assertEqual(exe.read_bytes(), original)
                self.assertEqual((g.game / 'bin/steam_api64.dll').read_bytes(), g.orig64)
                self.assertFalse((g.game / 'bin/Game.ps5steam.exe').exists())
                self.assertFalse((g.game / 'bin/Game.exe.ps5steam-orig').exists())
                self.assertNotIn('.ps5steam.exe', g.profile_text())

    def test_reset_and_uninstall_clear_kept_sessions_first(self):
        self.setup_game()
        self.options(keep=1)
        for command in ('release', 'windows_reset'):
            result = self.launch()
            self.assertEqual(result['prepare']['rc'], 0, result)
            self.assertTrue(self.token.exists())
            self.assertEqual(self.g.h('online-recover')['rc'], 0)
            self.assertTrue(self.token.exists())
            self.g.h(command, 4, game=self.g.game)
            self.assertFalse(list(self.prefix.parent.rglob('online-session.txt')))
            self.assertFalse((self.root / 'kept-220').exists())

    def test_account_changed_during_cloud_prevents_start(self):
        self.setup_game()
        result = self.launch('start', steamid_start=OWNER+1)
        self.assertEqual(result['prepare']['rc'], 0, result)
        self.assertEqual(result['launches'], 0)
        self.assertFalse(self.token.exists())

    def test_refused_launch_rolls_back(self):
        self.setup_game()
        out = self.launch('start', lnc=0x80020003)
        self.assertEqual(out['prepare']['rc'], 0, out)
        self.assertNotEqual(out['start']['rc'], 0)
        self.assertFalse(self.token.exists())
        self.assertFalse((self.root / 'pending-220').exists())
        self.assertFalse((self.g.game / 'bin/.ps5pcgl-online-appid').exists())
