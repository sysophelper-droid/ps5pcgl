# SPDX-License-Identifier: GPL-3.0-or-later
"""Native integration over the synthetic game_launch harness. Never contacts Steam."""
from pathlib import Path
import hashlib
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
        sources.remove('settings_platform.c')
        objects = []
        for src, flags in [(SO / 'tests/fs_shim.c', []), (ROOT / 'src/settings_platform.c',
                            ['-DPS5PCGL_NATIVE_APP=1', '-Dsettings_file_links_valid=console_links_valid'])]:
            obj = cls.binary.with_suffix('.' + src.stem + '.o')
            subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                            '-ffunction-sections', '-fdata-sections', *flags, '-c', src, '-o', obj], check=True)
            objects.append(obj)
        module = ['ceg.c', 'menu.c', 'friends.c', 'storage.c', 'session.c', 'workshop.c', 'workshop_export.c', 'host/core/shc.c']
        subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-ffunction-sections', '-fdata-sections', '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections',
                        '-pthread', '-DAPP_PATHS_TEST', '-DGAME_FIXES_TEST', '-DGAME_LAUNCH_TEST', '-DPS5PCGL_STEAM_ONLINE=1',
                        '-DSO_INTERPOSE', '-include', ROOT / 'tests/steam_online_faults.h', *objects,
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

    def option_file(self, owner=OWNER, app=220):
        digest = hashlib.sha256(f'steam:{owner}'.encode()).hexdigest()
        return self.root / f'account-{digest}' / f'steam-{app}.online'

    def options(self, mode=1, keep=0, owner=OWNER, app=220):
        path = self.option_file(owner, app)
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

    @property
    def common(self):
        return self.prefix / 'drive_c/Program Files (x86)/Steam/steamapps/common'

    def usb(self):
        self.g.game = self.g.work / 'mnt/usb0/ps5pcgamelauncher/games/steam-220'

    def console_cycle(self, usb, ceg):
        g = self.g
        if usb:
            self.usb()
        self.setup_game(caps=(*CAPS, 'debug_registers'))
        self.options(mode=2 if ceg else 1)
        if ceg:
            exe = gl.make_test_pe.make_game(arch=32, imports=('kernel32.dll', 'steam_api.dll')).build()
            (g.game / 'bin/Game.exe').write_bytes(exe + b'\0steam_drm_ipc\0')
            (g.game / 'bin/steam_api64.dll').rename(g.game / 'bin/steam_api.dll')
            self.assertEqual(g.h('record', g.game, 'bin/Game.exe', 'bin/steam_api.dll', 'data/level.pak')['rc'], 0)
        save = g.game / 'bin/slot.sav'
        save.write_bytes(b'player save')
        now = 1900000600
        out = self.launch('start', stale=1, now=now, fs=f'{g.game}=exfat' if usb else 'pfs', applangs='english')
        self.assertTrue((g.game / '.ps5steam/appinfo.bin').is_file(), out)
        self.assertTrue((g.game / '.ps5steam/languages.bin').is_file(), out)
        self.assertEqual((out['prepare']['rc'],out['start']['rc'],out['launches']), (0,0,1), out)
        self.assertEqual(out['prepare']['online_ceg'], ceg)
        self.assertEqual(out['start']['online_stage'], 0)
        profile = g.profile_text()
        game = 'Z:' + str(g.game).replace('/', '\\')
        self.assertIn(f'executable = {game}\\bin\\Game.exe\n', profile)
        self.assertIn(f'working_directory = {game}\\bin\n', profile)
        self.assertIn('/client/steam-ceg.exe' if ceg else '/client/steam.exe', profile)
        self.assertNotIn('steamapps\\common', profile)
        self.assertFalse((self.common / 'Fixture').is_symlink())
        self.assertEqual((self.common / '.pw-symlinks').read_bytes(), f'Fixture\t{g.game}\n'.encode())
        manifest = (self.common.parent / 'appmanifest_220.acf').read_text()
        self.assertIn('"installdir" "Fixture"', manifest)
        self.assertEqual('"checkguid"' in manifest, ceg)
        for f in (self.token, self.token.with_name('online-launch.txt')):
            self.assertEqual(f.read_text().splitlines()[0], f'written={now}')
            self.assertEqual(f.stat().st_mode & 0o777, 0o600)
        ids = [g.game / 'bin' / n for n in ('steam_appid.txt', '.ps5pcgl-online-appid')]
        for f in ids:
            self.assertEqual(f.read_text(), '220\n')
        self.assertEqual(g.h('online-recover')['rc'], 0)
        self.assertFalse(self.token.exists())
        self.assertFalse((self.root / 'pending-220').exists())
        self.assertEqual(g.h('release', 5, game=g.game)['rc'], 0)
        self.assertFalse(any(f.exists() for f in ids))
        self.assertFalse((self.root / 'ids-220').exists())
        self.assertFalse((self.common / '.pw-symlinks').exists())
        self.assertEqual(save.read_bytes(), b'player save')

    def test_offline_lobby_switch_stays_out_of_steam_online(self):
        self.setup_game()
        g = self.g
        self.assertEqual(g.h('override', env_a='PW_STEAM_LOBBY=1')['rc'], 0)
        ini = g.game / 'bin/steam_settings/configs.main.ini'
        for mode in (0, 1, 0):
            self.options(mode)
            out = self.launch()['prepare']
            self.assertEqual(out['rc'], 0, out)
            self.assertNotIn('PW_STEAM_LOBBY=', g.profile_text())
            if mode:
                self.assertIn('/client/steam.exe', g.profile_text())
                self.assertFalse(ini.exists())
                self.assertEqual((g.game / 'bin/steam_api64.dll').read_bytes(), g.orig64)
            else:
                self.assertIn('disable_lobby_creation=0\n', ini.read_text())
                self.assertIn('disable_networking=1\n', ini.read_text())

    def test_aow3_online_keeps_direct_start_without_offline_guest(self):
        g = self.g
        g.runtime(caps=CAPS)
        g.install_aow3()
        def prepare(launcher=False):
            out = self.launch(appid=226840, exe='AoW3Launcher.exe', args='')
            self.assertEqual((out['prepare']['rc'], out['profile']['executable']), (0, 'AoW3.exe'), out)
            self.assertEqual(out['prepare']['aow3_launcher'], launcher)
            return g.profile_text(226840)
        text = prepare(launcher=True)
        self.assertIn('\\AoW3Launcher.exe\n', text)
        self.assertNotIn('-offline', text)
        self.options(app=226840)
        text = prepare()
        self.assertIn('/client/steam.exe', text)
        self.assertNotIn('AoW3Launcher.exe', text)
        self.assertNotIn('-offline', text)
        self.assertNotIn('GUEST', text)
        for args in ('-profile "Player"', '-profile "GUEST" -offline'):
            self.assertEqual(g.h('override', appid=226840, arguments=args)['rc'], 0)
            self.assertIn(f'arguments = {args}\n', prepare())

    def test_playing_blocked_still_stops_personal_steam_online(self):
        self.setup_game()
        out=self.launch('start',playing_blocked=1)
        self.assertEqual(out['prepare']['rc'],-1)
        self.assertIn('blocked',out['prepare']['reason_en'])
        self.assertFalse(self.token.exists())

    def test_family_login_is_the_player_and_has_no_presence_payload(self):
        self.setup_game()
        out=self.launch('start',family=1,now=1900000600)
        self.assertEqual((out['start']['rc'],out['presence_calls']),(0,0))
        self.assertIn(f'steam_id={OWNER}\n',self.token.read_text())

    def test_family_denuvo_still_requires_sud(self):
        self.setup_game(stub='denuvo')
        out=self.launch('start',family=1)
        self.assertEqual(out['prepare']['rc'],-1)
        self.assertIn('SUD',out['prepare']['reason_en'])
        self.assertFalse(self.token.exists())

    def test_internal_x64(self):
        self.console_cycle(False, False)

    def test_usb_x64(self):
        self.console_cycle(True, False)

    def test_internal_ceg(self):
        self.console_cycle(False, True)

    def test_usb_ceg(self):
        self.console_cycle(True, True)

    def test_usb_originals_and_distinct_work_directory(self):
        self.usb()
        self.setup_game()
        g = self.g
        self.options(0)
        self.assertEqual(self.launch()['prepare']['rc'],0)
        self.assertNotEqual((g.game / 'bin/steam_api64.dll').read_bytes(),g.orig64)
        self.assertEqual(g.h('override',working_dir='data')['rc'],0)
        self.options()
        out = self.launch('start')
        self.assertEqual((out['prepare']['rc'],out['start']['rc']),(0,0),out)
        self.assertEqual((g.game / 'bin/steam_api64.dll').read_bytes(),g.orig64)
        self.assertIn('working_directory = Z:'+str(g.game / 'data').replace('/','\\'),g.profile_text())
        for folder in ('bin','data'):
            self.assertEqual((g.game / folder / 'steam_appid.txt').read_text(),'220\n')
        self.assertEqual(g.h('release',5,game=g.game)['rc'],0)
        for folder in ('bin','data'):
            self.assertFalse((g.game / folder / '.ps5pcgl-online-appid').exists())
            self.assertFalse((g.game / folder / 'steam_appid.txt').exists())

    def test_online_denuvo_requires_verified_sud(self):
        self.setup_game(stub='denuvo')
        g = self.g
        def refused(message):
            out = self.launch('start')
            self.assertEqual((out['prepare']['rc'],'start' in out),(-1,False),out)
            for key in ('reason_pl','reason_en'):
                self.assertIn(message,out['prepare'][key])
            self.assertFalse(self.token.exists())
            self.assertFalse((self.root / 'client').exists())
        g.runtime(caps=CAPS,version='0.2.0-ps5pcgl.45')
        self.assertEqual(g.h('override',sud=1)['rc'],0)
        refused('.46')
        g.runtime(caps=CAPS,version='0.2.0-ps5pcgl.46')
        self.assertEqual(g.h('override',sud=0)['rc'],0)
        refused('SUD')
        self.assertEqual(g.h('override',compat=gl.COMPAT_WORKS)['rc'],0)
        refused('SUD')
        self.assertEqual(g.h('override',sud=1,env_a='PW_SUD=0')['rc'],0)
        refused('SUD')
        shutil.rmtree(g.private / 'profiles')
        self.assertEqual(g.h('override',sud=1)['rc'],0)
        self.assertEqual(self.launch()['prepare']['rc'],0)
        self.assertIn('PW_SUD=1',g.env_lines(g.profile_text()))

    def test_online_sud_cannot_be_dropped(self):
        self.setup_game()
        g = self.g
        g.runtime(caps=CAPS,version='0.2.0-ps5pcgl.46')
        self.assertEqual(g.h('override',sud=1,env_a='PW_X=1')['rc'],0)
        out = self.launch('start')
        self.assertEqual((out['prepare']['rc'],'start' in out),(-1,False),out)
        self.assertIn('SUD',out['prepare']['reason_en'])
        self.assertFalse(self.token.exists())

    def test_online_executable_changed_during_check(self):
        self.setup_game()
        (self.g.game/'bin/Other.exe').write_bytes(self.g.exes[('denuvo', gl.APPID)])
        out=self.launch('start',land_exe='bin/Other.exe')
        self.assertEqual((out['landed'],out['prepare']['rc']),(1,-1),out)
        self.assertIn('changed',out['prepare']['reason_en'])
        self.assertFalse(self.token.exists())

    def test_online_ceg_cannot_drop_sud(self):
        self.setup_game(stub='denuvo')
        self.g.runtime(caps=(*CAPS,'debug_registers'),version='0.2.0-ps5pcgl.46')
        self.options(2)
        with (self.g.game/'bin/Game.exe').open('ab') as exe:
            exe.write(b'steam_drm_ipc')
        self.assertEqual(self.g.h('override',env_a='PW_SUD=1')['rc'],0)
        out=self.launch('start')
        self.assertEqual((out['prepare']['rc'],out['prepare']['online_ceg']),(-1,1))
        self.assertIn('SUD',out['prepare']['reason_en'])
        self.assertFalse(self.token.exists())

    def test_planet_coaster_no_forced_sud(self):
        app=493340
        self.setup_game(stub='denuvo')
        g=self.g
        self.options(app=app)
        self.assertEqual(g.h('record',g.game,'bin/Game.exe','bin/steam_api64.dll','data/level.pak',appid=app)['rc'],0)
        out=self.launch(appid=app)
        self.assertEqual(out['prepare']['rc'],0,out)
        self.assertNotIn('PW_SUD=',g.profile_text(app))
        self.assertEqual(g.h('override',appid=app,compat=gl.COMPAT_UNSUPPORTED)['rc'],0)
        self.assertEqual(self.launch(appid=app)['prepare']['rc'],-1)

    def test_offline_denuvo_activation_hint(self):
        self.setup_game(stub='denuvo')
        self.options(0)
        p=self.launch()['prepare']
        self.assertEqual(p['rc'],-1)
        for lang in ('pl','en'):
            self.assertIn('Steam Online',p['reason_'+lang])

    def test_shipped_id_across_reads_and_overflow(self):
        self.setup_game()
        shipped=self.g.game / 'bin/steam_appid.txt'
        for data,ok in [(b' '*32+b'440',False),(b'0'*29+b'2201',False),(b' '*255+b'220\n',True),
                        (b' '*255+b'221',False),(b'0'*520+b'220 ',True),(str(2**64+220).encode(),False),
                        (b' '*65536+b'440',False),(b'\t'*520,True)]:
            with self.subTest(length=len(data),ok=ok):
                shipped.write_bytes(data)
                out=self.launch()['prepare']
                self.assertEqual(out['rc'],0 if ok else -1,out)
                if not ok:self.assertEqual(out['online_stage'],123)
                self.assertEqual(shipped.read_bytes(),data)

    def test_usb_shipped_id_wrong_id_and_edited_id(self):
        self.usb()
        self.setup_game()
        folder = self.g.game / 'bin'
        shipped = folder / 'STEAM_APPID.TXT'
        mark = folder / '.ps5pcgl-online-appid'
        shipped.write_bytes(b'220\r\n')
        out = self.launch('start', lnc=0x80020003)
        self.assertEqual(out['prepare']['rc'], 0, out)
        self.assertEqual(out['start']['online_stage'], 130)
        self.assertEqual(shipped.read_bytes(), b'220\r\n')
        self.assertFalse(mark.exists())
        shipped.write_bytes(b'440\n')
        out = self.launch()['prepare']
        self.assertEqual(out['online_stage'], 123, out)
        self.assertIn('conflicts', out['reason_en'])
        self.assertIn('identyfikatora', out['reason_pl'])
        self.assertEqual(shipped.read_bytes(), b'440\n')
        self.assertFalse(mark.exists())
        shipped.unlink()
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        (folder / 'steam_appid.txt').write_bytes(b'user edit')
        self.assertEqual(self.g.h('release', 5, game=self.g.game)['rc'], 0)
        self.assertEqual((folder / 'steam_appid.txt').read_bytes(), b'user edit')
        self.assertFalse(mark.exists())

    def test_real_directory_stops_at_link_with_safe_bilingual_reason(self):
        self.setup_game()
        (self.common / 'Fixture').mkdir(parents=True)
        out = self.launch()
        err = out['prepare']
        self.assertEqual((err['rc'],err['online_stage']), (-1,120), out)
        self.assertIn('Steam library', err['reason_en'])
        self.assertIn('biblioteką Steam', err['reason_pl'])
        for word in ('Fixture',str(self.g.game),'fixture-login',str(OWNER),'220'):
            self.assertNotIn(word,err['reason_en']+err['reason_pl'])
        self.assertTrue((self.common / 'Fixture').is_dir())
        self.assertFalse(self.token.exists())
        self.assertFalse((self.root / 'pending-220').exists())
        self.assertFalse((self.root / 'ids-220').exists())

    def test_selected_branch_in_both_manifest_configs(self):
        self.setup_game()
        acf = self.common.parent / 'appmanifest_220.acf'
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        self.assertNotIn('"betakey"', acf.read_text())
        self.assertEqual(self.launch(branch='legacy')['prepare']['rc'], 0)
        self.assertEqual(acf.read_text().count('"betakey" "legacy"'), 2)

    def test_bad_library_and_bad_registry_are_distinct(self):
        self.setup_game()
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        acf = self.common.parent / 'appmanifest_220.acf'
        acf.unlink()
        acf.mkdir()
        err = self.launch()['prepare']
        self.assertEqual(err['online_stage'],119,err)
        self.assertIn('manifest',err['reason_en'])
        acf.rmdir()
        (self.prefix / 'user.reg').write_bytes(b'broken')
        err = self.launch()['prepare']
        self.assertEqual(err['online_stage'],121,err)
        self.assertIn('registry',err['reason_en'])
        self.assertFalse(self.token.exists())

    def test_offline_title_even_fresh_default_on_stays_on_z(self):
        self.setup_game()
        self.options(0)
        for opts in ({}, {'options':'1'}, {'options':'2'}):
            out = self.launch(**opts)
            self.assertEqual(out['prepare']['rc'], 0, out)
            self.assertIn('executable = Z:',self.g.profile_text())
            self.assertFalse((self.common / '.pw-symlinks').exists())
            self.assertFalse(self.token.exists())

    def test_release_reset_purge_leave_foreign_links_and_target_alone(self):
        self.setup_game()
        table = self.common / '.pw-symlinks'
        self.common.mkdir(parents=True)
        save = self.g.game / 'bin/save.sav'
        save.write_text('save')
        foreign = f'Other\t{self.g.game}\n'
        table.write_text(foreign)
        for reason in (5,4):
            self.assertEqual(self.launch()['prepare']['rc'],0)
            self.assertEqual(self.g.h('release',reason,game=self.g.game)['rc'],0)
            self.assertEqual(table.read_text(),foreign)
        self.assertEqual(self.launch()['prepare']['rc'],0)
        self.assertEqual(self.g.h('windows_reset')['rc'],0)
        self.assertEqual((self.prefix.with_name('steam-220.reset-old') / table.relative_to(self.prefix)).read_text(),foreign)
        self.options(0)
        self.assertEqual(self.launch()['prepare']['rc'],0)
        self.assertEqual(table.read_text(),foreign)
        self.options()
        self.assertEqual(self.launch()['prepare']['rc'],0)
        self.assertEqual(self.g.h('purge')['rc'],0)
        self.assertFalse(self.prefix.exists())
        self.assertEqual(save.read_text(),'save')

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
        self.assertEqual(self.launch()['prepare']['online_stage'], 100)
        self.g.runtime(caps=CAPS)
        self.assertEqual(self.launch(cancel_stage=4)['prepare']['error'], gl.E['CANCELLED'])
        self.g.h('override', env_a='PW_CHILDREN=0')
        self.assertEqual(self.launch()['prepare']['online_stage'], 111)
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
        for command in ('release', 'windows_reset'):
            self.options(keep=1)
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
        self.assertEqual(result['start']['online_stage'], 129)
        self.assertFalse(self.token.exists())

    def test_refused_launch_rolls_back(self):
        self.setup_game()
        out = self.launch('start', lnc=0x80020003)
        self.assertEqual(out['prepare']['rc'], 0, out)
        self.assertNotEqual(out['start']['rc'], 0)
        self.assertFalse(self.token.exists())
        self.assertFalse((self.root / 'pending-220').exists())
        self.assertFalse((self.g.game / 'bin/.ps5pcgl-online-appid').exists())

    def test_bad_options_fall_back_offline_and_warn_once(self):
        self.setup_game()
        self.option_file().write_bytes(b'broken')
        out = self.launch('start')
        self.assertEqual((out['prepare']['rc'], out['start']['rc']), (0, 0), out)
        self.assertNotIn('PW_HELPER=', self.g.profile_text())
        self.assertEqual(out['option_errors'], 1)
        self.assertFalse(self.token.exists())
        self.assertEqual(self.g.h('online-panel', game=self.g.game, expect_warning=1)['rc'], 0)
        self.assertEqual(len(self.option_file().read_bytes()), 8)

    def test_unavailable_private_store_does_not_block_offline(self):
        self.setup_game()
        shutil.rmtree(self.root)
        self.root.write_bytes(b'not a directory')
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        self.assertNotIn('PW_HELPER=', self.g.profile_text())

    def test_other_games_cleanup_failure_does_not_affect_offline(self):
        self.setup_game()
        self.options(0)
        other = self.prefix.parent / 'steam-330/drive_c/ps5pcgl/online-session.txt'
        other.mkdir(parents=True)
        (self.root / 'pending-330').write_bytes(b'x')
        self.assertEqual(self.g.h('online-recover')['warning'], 1)
        self.assertEqual(self.launch('start')['start']['rc'], 0)
        self.assertTrue((self.root / 'pending-330').exists())
        self.options()
        self.assertNotEqual(self.launch()['prepare']['rc'], 0)

    def test_own_failed_cleanup_warns_but_offline_starts_and_retries(self):
        self.setup_game()
        self.options(0)
        self.token.mkdir(parents=True)
        out = self.launch('start')
        self.assertEqual((out['warning'], out['start']['rc']), (1, 0), out)
        self.assertTrue((self.root / 'revoke-220').exists())
        self.token.rmdir()
        self.token.write_bytes(b'stale')
        out = self.launch()
        self.assertEqual((out['warning'], out['prepare']['rc']), (0, 0), out)
        self.assertFalse(self.token.exists())
        self.assertFalse((self.root / 'revoke-220').exists())

    def test_cloud_delay_refreshes_both_timestamps_without_a_copy(self):
        self.setup_game()
        now = 1900000600
        out = self.launch('start', stale=1, now=now)
        self.assertEqual(out['start']['rc'], 0, out)
        for file in (self.token, self.token.with_name('online-launch.txt')):
            self.assertEqual(file.read_text().splitlines()[0], f'written={now}')
        self.assertFalse(list(self.token.parent.glob('*.new')))
        out = self.launch('start', stale=1, now=now+600, lnc=0x80020003)
        self.assertNotEqual(out['start']['rc'], 0)
        self.assertFalse(list(self.token.parent.glob('*online-*')))

    def test_pending_marker_link_count_zero_and_two(self):
        self.setup_game()
        out = self.launch('start', links=0)
        self.assertEqual(out['start']['rc'], 0, out)
        out = self.launch('start', links=2)
        self.assertNotEqual(out['start']['rc'], 0)
        self.assertFalse(self.token.exists())

    def test_missing_marker_offline_and_logout_sweep_all_steam_prefixes(self):
        self.setup_game()
        self.options(0)
        self.token.parent.mkdir(parents=True)
        self.token.write_bytes(b'orphan')
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        self.assertFalse(self.token.exists())
        shutil.rmtree(self.root)
        paths = []
        for stem in ('steam-220','steam-330','steam-440.reset-old','epic-5'):
            f = self.prefix.parent / stem / 'drive_c/ps5pcgl/online-session.txt'
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(b'orphan')
            paths.append(f)
        self.assertEqual(self.g.h('online-logout')['rc'], 0)
        self.assertEqual([f.exists() for f in paths], [False,False,False,True])

    def test_failed_directory_sync_leaves_cleanup_retryable(self):
        self.setup_game()
        for directory in (1,2):
            self.assertEqual(self.launch()['prepare']['rc'], 0)
            local = self.prefix / 'drive_c/users/prospero/AppData/Local/Steam/local.vdf'
            local.parent.mkdir(parents=True, exist_ok=True)
            local.write_bytes(b'cache')
            self.assertEqual(self.g.h('online-recover', sync_fail=directory)['warning'], 1)
            self.assertTrue((self.root / 'pending-220').exists())
            self.assertEqual(self.g.h('online-recover')['rc'], 0)
            self.assertFalse((self.root / 'pending-220').exists())

    def test_tile_rewrite_cannot_publish_after_logout(self):
        self.setup_game()
        self.options(keep=1)
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        out = self.launch(online_tile=1, race=1)
        self.assertEqual(out['raced'], 1)
        self.assertFalse(self.token.exists())
        self.assertFalse((self.root / 'pending-220').exists())
        self.assertEqual(self.option_file().read_bytes()[3], 0)

    def test_revoke_keep_in_every_account_only_for_the_affected_game(self):
        self.setup_game()
        for operation in ('release', 'windows_reset', 'purge'):
            for owner in (OWNER, OWNER+1):
                self.options(keep=1, owner=owner)
                self.options(keep=1, owner=owner, app=330)
            self.g.h(operation, 4, game=self.g.game)
            for owner in (OWNER, OWNER+1):
                self.assertEqual(self.option_file(owner).read_bytes()[3], 0, operation)
                self.assertEqual(self.option_file(owner,330).read_bytes()[3], 1, operation)

    def test_logout_clears_consent_login_identity_and_client_account_data(self):
        self.setup_game()
        self.options(keep=1)
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        self.assertTrue((self.root / 'online.account').exists())
        self.assertNotIn(str(OWNER), str(list(self.root.iterdir())))
        other = self.root / f'account-{OWNER+1}'
        other.mkdir()
        (other / 'steam-330.online').write_bytes(self.option_file().read_bytes())
        for folder in ('config','userdata','logs'):
            path = self.root / 'client' / folder / str(OWNER)
            path.mkdir(parents=True)
            (path / 'info').write_text('sensitive')
        (self.root / 'client/steamclient.dll').write_bytes(b'installed')
        self.assertEqual(self.g.h('online-logout')['rc'], 0)
        self.assertFalse((self.root / 'online.account').exists())
        self.assertFalse(other.exists())
        self.assertEqual(self.option_file().read_bytes()[3], 0)
        self.assertEqual(self.option_file(OWNER+1,330).read_bytes()[3], 0)
        for name in ('logs','userdata','config'):
            self.assertFalse((self.root / 'client' / name).exists())
        self.assertEqual((self.root / 'client/steamclient.dll').read_bytes(), b'installed')
        self.assertTrue((self.root / 'client/steamapps').is_dir())
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        self.assertIn('keep=0', self.token.read_text())

    def test_incomplete_logout_cannot_resurrect_keep_on_the_next_launch(self):
        self.setup_game()
        self.options(keep=1)
        (self.root / 'logout.pending').write_bytes(b'1')
        result = self.launch()
        self.assertEqual(result['prepare']['rc'], 0, result)
        self.assertEqual(self.option_file().read_bytes()[3], 0)
        self.assertIn('keep=0', self.token.read_text())

    def test_switch_revokes_all_saved_choices(self):
        self.setup_game()
        self.options(keep=1)
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        self.options(keep=1, owner=OWNER+1)
        self.assertEqual(self.g.h('online-recover', steamid=OWNER+1)['rc'], 0)
        self.assertFalse(self.token.exists())
        for owner in (OWNER, OWNER+1):
            self.assertEqual(self.option_file(owner).read_bytes()[3], 0)

    def test_release_tolerates_removed_executable_folder_and_invalid_id_index(self):
        self.setup_game()
        for reason in (1,2,3,4):
            self.assertEqual(self.launch()['prepare']['rc'], 0)
            original = self.g.game / 'bin'
            old = self.g.game / 'saved'
            original.rename(old)
            if reason == 2:
                original.write_text('folder replaced by file')
            self.assertEqual(self.g.h('release', reason, game=self.g.game)['rc'], 0)
            self.assertFalse((self.root / 'ids-220').exists())
            if original.exists():
                original.unlink()
            old.rename(original)
        (self.root / 'ids-220').write_bytes(b'invalid')
        self.assertEqual(self.g.h('release', 4, game=self.g.game)['rc'], 0)
        self.token.mkdir()
        self.assertNotEqual(self.g.h('release', 4, game=self.g.game)['rc'], 0)

    def test_startup_defers_on_io_and_revokes_when_signed_out(self):
        self.setup_game()
        self.options(keep=1)
        self.assertEqual(self.launch()['prepare']['rc'], 0)
        for state in (-1, 1):
            out = self.g.h('online-startup', load=state)
            self.assertEqual(out['warning'], int(state == -1))
            self.assertEqual(self.token.exists(), state == -1)
            self.assertEqual((self.root / 'online.account').exists(), state == -1)
            self.assertEqual(self.option_file().read_bytes()[3], int(state == -1))

    def test_late_forget_cannot_revoke_the_current_preparation(self):
        self.setup_game()
        out = self.launch('start', late_forget=1)
        self.assertEqual(out['start']['rc'], 0, out)
        self.assertTrue(self.token.exists())
        self.assertTrue((self.root / 'pending-220').exists())
