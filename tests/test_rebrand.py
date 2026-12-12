"""Item 67: rebranding ps5steam -> ps5pcgamelauncher with data migration (src/app_paths.c app_paths_rebrand,
app_paths_init, app_paths_rebrand_mount; docs/REBRAND.md). Temporary trees stand in for /data, /mnt/usbN and
/data/prospero-win: private store with a marker, games, the runtime bundle, managed prospero-win profiles and
prefix registries."""
import errno
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:abort_on_error=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
NONE, MIGRATED, RESUMED, CONFLICT, FALLBACK, FAILED = range(6)
RT_NONE, RT_MOVED, RT_CONFLICT, RT_FAILED = range(4)


def win(path, escaped=False):
    text = 'Z:' + str(path).replace('/', '\\')
    return text.replace('\\', '\\\\') if escaped else text


class RebrandTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / 'app_paths'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-DAPP_PATHS_TEST', '-I', str(ROOT / 'src'),
                        str(ROOT / 'tests/app_paths_harness.c'), str(ROOT / 'src/app_paths.c'), str(ROOT / 'src/memory_budget.c'),
                        '-o', str(cls.bin)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name)).resolve()

    def tearDown(self):
        shutil.rmtree(self.work, ignore_errors=True)

    def run_json(self, *args):
        out = subprocess.run([str(self.bin), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(out.returncode, 0, out.stderr)
        return json.loads(out.stdout)

    # ---- fixture: a console after section E-H builds -------------------------------------------------------
    def console(self, base):
        """<base>/data/ps5steam (marked private root with session, games), ps5steam-runtime and prospero-win."""
        data = base / 'data'
        old = data / 'ps5steam'
        old.mkdir(parents=True)
        made = self.run_json('migrate', base / 'none', old)  # a real marked root (app-root.bin)
        self.assertEqual(made['rc'], 0)
        files = {'settings.bin': os.urandom(40), 'steam-session.bin': os.urandom(300), 'epic-session.bin': os.urandom(200),
                 'profiles/steam-220.bin': b'profile', 'launch/0123.json': b'{}',
                 'games/steam-220/hl2.exe': os.urandom(5000), 'games/steam-220/.ps5steam/install.rec': b'rec',
                 'games/steam-220/bin/Game.ps5steam.exe': b'MZ', 'games/epic-3/game.exe': b'MZ'}
        for name, content in files.items():
            (old / name).parent.mkdir(parents=True, exist_ok=True)
            (old / name).write_bytes(content)
        files['app-root.bin'] = (old / 'app-root.bin').read_bytes()
        runtime = data / 'ps5steam-runtime/runtime/template/0.2.0-ps5steam.3'
        runtime.mkdir(parents=True)
        (runtime / 'template.json').write_text('{}')
        pw = data / 'prospero-win'
        (pw / 'profiles').mkdir(parents=True)
        (pw / 'prefixes/steam-220/drive_c').mkdir(parents=True)
        (pw / 'prefixes/epic-3').mkdir(parents=True)
        games = old / 'games'
        texts = {
            'profiles/steam-220.profile':
                '; PS5Steam: Steam app 220.\n[application]\nid = steam-220\n'
                f'executable = {win(games)}\\steam-220\\hl2.exe\nworking_directory = {win(games)}\\steam-220\n',
            'profiles/epic-3.profile': f'executable = {win(games)}\\epic-3\\game.exe\n',
            # not managed (foreign name): never touched even though it names the old folder
            'profiles/my-own.profile': f'executable = {win(games)}\\steam-220\\hl2.exe\n',
            'profiles/profiles.lst': 'steam-220.profile\n',
            'prefixes/steam-220/user.reg':
                'WINE REGISTRY Version 2\n\n[Software\\\\Valve\\\\Steam\\\\ActiveProcess] 1\n'
                f'"SteamClientDll64"="{win(games, True)}\\\\steam-220\\\\.ps5steam-steamclient\\\\steamclient64.dll"\n'
                f'"Other"="{win(data, True)}\\\\ps5steamx\\\\keep"\n'
                f'"Backup"="{win(data, True)}\\\\ps5steam.bak"\n'
                '"Foreign"="C:\\\\games\\\\ps5steam\\\\keep"\n'
                f'"Upper"="{win(data, True).upper()}\\\\PS5STEAM\\\\games"\n',
            'prefixes/steam-220/system.reg':
                f'WINE REGISTRY Version 2\n"Unix"="{data}/ps5steam/games/steam-220"\n'
                f'"Runtime"="{data}/ps5steam-runtime/runtime"\n"Nested"="/x{data}/ps5steam/keep"\n',
            'prefixes/epic-3/userdef.reg': f'"Path"="{win(games, True)}\\\\epic-3"\n',
            'prefixes/steam-220/drive_c/notes.txt': f'{win(games)}\\steam-220 untouched (not a registry file)\n',
        }
        for name, text in texts.items():
            (pw / name).write_text(text)
        (pw / 'prefixes/steam-220/user.reg').chmod(0o666)
        return {'data': data, 'old': old, 'new': data / 'ps5pcgamelauncher', 'pw': pw, 'files': files, 'texts': texts}

    def assert_migrated(self, c, runtime_moved=True):
        data, new, pw = c['data'], c['new'], c['pw']
        self.assertFalse(c['old'].exists())
        for name, content in c['files'].items():
            self.assertEqual((new / name).read_bytes(), content, name)  # session, cache, games, .ps5steam/ kept as they were
        self.assertFalse((new / 'rebrand.pending').exists())
        self.assertTrue((new / 'rebrand.done').is_file())
        games = new / 'games'
        profile = (pw / 'profiles/steam-220.profile').read_text()
        self.assertIn(f'executable = {win(games)}\\steam-220\\hl2.exe\n', profile)
        self.assertIn(f'working_directory = {win(games)}\\steam-220\n', profile)
        self.assertNotIn('\\ps5steam\\', profile)
        self.assertEqual((pw / 'profiles/epic-3.profile').read_text(), f'executable = {win(games)}\\epic-3\\game.exe\n')
        self.assertEqual((pw / 'profiles/my-own.profile').read_text(), c['texts']['profiles/my-own.profile'])
        self.assertEqual((pw / 'profiles/profiles.lst').read_text(), 'steam-220.profile\n')
        user = (pw / 'prefixes/steam-220/user.reg').read_text()
        self.assertIn(f'"SteamClientDll64"="{win(games, True)}\\\\steam-220\\\\.ps5steam-steamclient\\\\steamclient64.dll"', user)
        self.assertIn(f'"Other"="{win(data, True)}\\\\ps5steamx\\\\keep"', user)
        self.assertIn(f'"Backup"="{win(data, True)}\\\\ps5steam.bak"', user)
        self.assertIn('"Foreign"="C:\\\\games\\\\ps5steam\\\\keep"', user)
        self.assertIn(f'"Upper"="{win(data, True).upper()}\\\\ps5pcgamelauncher\\\\games"', user)
        self.assertEqual((pw / 'prefixes/steam-220/user.reg').stat().st_mode & 0o777, 0o666)
        system = (pw / 'prefixes/steam-220/system.reg').read_text()
        self.assertIn(f'"Unix"="{data}/ps5pcgamelauncher/games/steam-220"', system)
        self.assertIn(f'"Nested"="/x{data}/ps5steam/keep"', system)
        runtime_ref = 'ps5pcgamelauncher-runtime' if runtime_moved else 'ps5steam-runtime'
        self.assertIn(f'"Runtime"="{data}/{runtime_ref}/runtime"', system)
        self.assertEqual((pw / 'prefixes/epic-3/userdef.reg').read_text(), f'"Path"="{win(games, True)}\\\\epic-3"\n')
        self.assertEqual((pw / 'prefixes/steam-220/drive_c/notes.txt').read_text(), c['texts']['prefixes/steam-220/drive_c/notes.txt'])
        self.assertFalse([p for p in pw.rglob('*') if p.name.endswith('.rebrand-tmp')])
        if runtime_moved:
            self.assertTrue((data / 'ps5pcgamelauncher-runtime/runtime/template/0.2.0-ps5steam.3/template.json').is_file())
            self.assertFalse((data / 'ps5steam-runtime').exists())

    # ---- tests ---------------------------------------------------------------------------------------------
    def test_start_migrates_root_runtime_profiles_and_registries(self):
        c = self.console(self.work)
        r = self.run_json('init-rebrand', 1, self.work / 'd0', c['new'], c['old'], c['pw'])
        self.assertEqual((r['state'], r['runtime'], r['result'], r['kind']), (MIGRATED, RT_MOVED, 1, 1), r)  # 1: DATA_READY
        self.assertEqual(r['root'], str(c['new']))
        self.assertEqual(r['runtime_dir'], str(c['data'] / 'ps5pcgamelauncher-runtime/runtime'))
        self.assertEqual((r['profiles'], r['registries'], r['managed_end']), (2, 3, 0))
        self.assert_migrated(c)
        again = self.run_json('init-rebrand', 1, self.work / 'd0', c['new'], c['old'], c['pw'])
        self.assertEqual((again['state'], again['runtime'], again['root']), (NONE, RT_NONE, str(c['new'])))
        self.assert_migrated(c)

    def test_every_interruption_point_resumes_without_losing_data(self):
        base = self.work / 'base'
        self.console(base)
        k = 1
        while True:
            case = self.work / f'k{k}'
            shutil.copytree(base, case, symlinks=True)
            c = self.console_paths(base, case)
            r = self.run_json('rebrand', c['old'], c['new'], c['pw'], k, errno.EIO)
            if r['rc'] == 0 and r['state'] == MIGRATED and r['runtime'] == RT_MOVED:
                self.assertGreater(k, 6)
                break
            self.assertEqual(r['managed_end'], 0)
            # Never both folders, never none: the data is always in exactly one place.
            self.assertNotEqual(c['old'].exists(), c['new'].exists(), (k, r))
            live = c['new'] if c['new'].exists() else c['old']
            for name, content in c['files'].items():
                self.assertEqual((live / name).read_bytes(), content, (k, name))
            if c['old'].exists():
                self.assertEqual(r['state'], FALLBACK, (k, r))
            done = self.run_json('rebrand', c['old'], c['new'], c['pw'])
            self.assertEqual(done['rc'], 0, (k, done))
            self.assertIn(done['state'], (MIGRATED, RESUMED, NONE), (k, done))
            self.assert_migrated(c)
            k += 1
            self.assertLess(k, 100)

    def console_paths(self, base, case):
        c = self.console_meta(base)
        rel = {key: case / value.relative_to(base) for key, value in c.items() if isinstance(value, Path)}
        rel['files'] = c['files']
        def moved(text):
            for old, new in ((win(base, True).upper(), win(case, True).upper()), (win(base, True), win(case, True)),
                             (win(base), win(case)), (str(base), str(case))):
                text = text.replace(old, new)
            return text
        rel['texts'] = {name: moved(text) for name, text in c['texts'].items()}
        # The copied registries name the base tree: rewrite them for this copy (as the console would have them).
        for name, text in rel['texts'].items():
            (rel['pw'] / name).write_text(text)
        return rel

    def console_meta(self, base):
        old = base / 'data/ps5steam'
        files = {p.relative_to(old).as_posix(): p.read_bytes() for p in old.rglob('*') if p.is_file()}
        pw = base / 'data/prospero-win'
        texts = {p.relative_to(pw).as_posix(): p.read_text() for p in pw.rglob('*') if p.is_file()}
        return {'data': base / 'data', 'old': old, 'new': base / 'data/ps5pcgamelauncher', 'pw': pw, 'files': files, 'texts': texts}

    def test_both_folders_exist_nothing_is_touched_and_the_new_one_is_used(self):
        c = self.console(self.work)
        c['new'].mkdir()
        self.run_json('migrate', self.work / 'none', c['new'])
        r = self.run_json('init-rebrand', 1, self.work / 'd0', c['new'], c['old'], c['pw'])
        self.assertEqual((r['state'], r['root']), (CONFLICT, str(c['new'])), r)
        for name, content in c['files'].items():
            self.assertEqual((c['old'] / name).read_bytes(), content)
        self.assertEqual((c['pw'] / 'profiles/steam-220.profile').read_text(), c['texts']['profiles/steam-220.profile'])
        self.assertTrue((c['data'] / 'ps5steam-runtime').is_dir())
        self.assertEqual(r['runtime_dir'], str(c['data'] / 'ps5steam-runtime/runtime'))  # only the old bundle exists
        direct = self.run_json('rebrand', c['old'], c['new'], c['pw'])
        self.assertEqual((direct['rc'], direct['state']), (1, CONFLICT))

    def test_new_name_taken_by_a_file_keeps_the_old_folder_in_use(self):
        # Review of item 67: a file (or link) under the new name is not our folder; the session must not fall
        # back to /download0 (an empty store: logged out) while the old folder holds the account and games.
        c = self.console(self.work)
        c['new'].write_text('not a folder')
        r = self.run_json('init-rebrand', 1, self.work / 'd0', c['new'], c['old'], c['pw'])
        self.assertEqual((r['state'], r['error'], r['root'], r['kind']), (FAILED, errno.ENOTDIR, str(c['old']), 1), r)
        for name, content in c['files'].items():
            self.assertEqual((c['old'] / name).read_bytes(), content)
        self.assertEqual(c['new'].read_text(), 'not a folder')
        self.assertEqual(self.run_json('games-dir', c['data'])['games'], str(c['old'] / 'games'))
        c['new'].unlink()
        os.symlink(self.work / 'elsewhere', c['new'])
        r = self.run_json('init-rebrand', 1, self.work / 'd0', c['new'], c['old'], c['pw'])
        self.assertEqual((r['state'], r['root']), (FAILED, str(c['old'])), r)
        self.assertEqual(self.run_json('games-dir', c['data'])['games'], str(c['old'] / 'games'))

    def test_failed_rename_keeps_the_old_folder_for_this_session_and_retries(self):
        c = self.console(self.work)
        # Checkpoint 2 sits right before rename(2): EXDEV as from a different file system.
        r = self.run_json('init-rebrand', 1, self.work / 'd0', c['new'], c['old'], c['pw'], 2, errno.EXDEV)
        self.assertEqual((r['state'], r['error'], r['root'], r['kind']), (FALLBACK, errno.EXDEV, str(c['old']), 1), r)
        self.assertEqual(r['runtime_dir'], str(c['data'] / 'ps5steam-runtime/runtime'))
        self.assertFalse(c['new'].exists())
        self.assertEqual((c['pw'] / 'profiles/steam-220.profile').read_text(), c['texts']['profiles/steam-220.profile'])
        r = self.run_json('init-rebrand', 1, self.work / 'd0', c['new'], c['old'], c['pw'])
        self.assertEqual((r['state'], r['root']), (MIGRATED, str(c['new'])), r)
        self.assert_migrated(c)

    def test_runtime_rename_failure_keeps_old_bundle_and_its_references(self):
        c = self.console(self.work)
        # 1 marker, 2 root rename, 3 runtime rename
        r = self.run_json('rebrand', c['old'], c['new'], c['pw'], 3, errno.EBUSY)
        self.assertEqual((r['rc'], r['state'], r['runtime']), (0, MIGRATED, RT_FAILED), r)
        self.assert_migrated(c, runtime_moved=False)
        self.assertTrue((c['data'] / 'ps5steam-runtime').is_dir())
        r = self.run_json('init-rebrand', 1, self.work / 'd0', c['new'], c['old'], c['pw'])
        self.assertEqual((r['runtime'], r['runtime_dir']), (RT_MOVED, str(c['data'] / 'ps5pcgamelauncher-runtime/runtime')), r)
        self.assert_migrated(c)

    def test_pending_marker_in_the_new_folder_finishes_the_rewrite(self):
        c = self.console(self.work)
        c['old'].rename(c['new'])
        (c['new'] / 'rebrand.pending').write_text('ps5pcgamelauncher rebrand 1\n')
        r = self.run_json('rebrand', c['old'], c['new'], c['pw'])
        self.assertEqual((r['rc'], r['state'], r['runtime'], r['profiles']), (0, RESUMED, RT_MOVED, 2), r)
        self.assert_migrated(c)

    def test_without_grant_or_without_old_folder_nothing_happens(self):
        c = self.console(self.work)
        r = self.run_json('init-rebrand', 0, self.work / 'd0', c['new'], c['old'], c['pw'])
        self.assertEqual((r['state'], r['root'], r['kind']), (NONE, str(self.work / 'd0'), 0))
        self.assertTrue(c['old'].is_dir())
        self.assertFalse(c['new'].exists())
        fresh = self.work / 'fresh'
        (fresh / 'data').mkdir(parents=True)
        r = self.run_json('init-rebrand', 1, fresh / 'd0', fresh / 'data/ps5pcgamelauncher', fresh / 'data/ps5steam', fresh / 'pw')
        self.assertEqual((r['state'], r['result'], r['root']), (NONE, 3, str(fresh / 'data/ps5pcgamelauncher')), r)
        self.assertEqual(r['runtime_dir'], str(fresh / 'data/ps5pcgamelauncher-runtime/runtime'))
        self.assertTrue((fresh / 'data/ps5pcgamelauncher/app-root.bin').is_file())
        self.assertFalse((fresh / 'data/ps5pcgamelauncher/rebrand.done').exists())

    def test_links_and_oversized_files_are_never_followed_or_rewritten(self):
        c = self.console(self.work)
        target = self.work / 'outside.profile'
        target.write_text(f'executable = {win(c["old"])}\\games\\x.exe\n')
        os.symlink(target, c['pw'] / 'profiles/steam-9.profile')
        big = c['pw'] / 'prefixes/epic-3/system.reg'
        big.write_bytes(f'"P"="{win(c["old"], True)}"\n'.encode() + b'x' * (8 * 1024 * 1024 + 1))
        r = self.run_json('rebrand', c['old'], c['new'], c['pw'])
        self.assertEqual((r['rc'], r['state'], r['skipped']), (0, MIGRATED, 2), r)
        self.assertIn('\\ps5steam\\games', target.read_text())
        self.assertTrue(big.read_bytes().startswith(f'"P"="{win(c["old"], True)}"'.encode()))
        # The old folder as a link is not ours: never renamed.
        other = self.work / 'linked'
        (other / 'real').mkdir(parents=True)
        os.symlink(other / 'real', other / 'ps5steam')
        r = self.run_json('rebrand', other / 'ps5steam', other / 'ps5pcgamelauncher', c['pw'])
        self.assertEqual((r['rc'], r['state']), (0, NONE))
        self.assertTrue((other / 'ps5steam').is_symlink())
        self.assertFalse((other / 'ps5pcgamelauncher').exists())

    def test_usb_drive_migrated_when_detected(self):
        c = self.console(self.work)
        self.run_json('init-rebrand', 1, self.work / 'd0', c['new'], c['old'], c['pw'])
        usb = self.work / 'mnt/usb0'
        (usb / 'ps5steam/games/steam-20').mkdir(parents=True)
        (usb / 'ps5steam/games/steam-20/game.exe').write_bytes(b'MZ')
        profile = c['pw'] / 'profiles/steam-20.profile'
        profile.write_text(f'executable = {win(usb)}\\ps5steam\\games\\steam-20\\game.exe\n'
                           f'; {win(c["data"])}\\ps5steam\\games (other drive: already rewritten form kept)\n')
        reg = c['pw'] / 'prefixes/steam-20'
        reg.mkdir()
        (reg / 'user.reg').write_text(f'"A"="{win(usb, True)}\\\\ps5steam\\\\games\\\\steam-20"\n')
        before = self.run_json('games-dir', usb)
        self.assertEqual(before['games'], str(usb / 'ps5steam/games'))
        r = self.run_json('rebrand-mount', usb, c['pw'])
        self.assertEqual((r['rc'], r['state'], r['profiles'], r['registries'], r['managed_end']), (0, MIGRATED, 1, 1, 0), r)
        self.assertEqual(r['games'], str(usb / 'ps5pcgamelauncher/games'))
        self.assertEqual((usb / 'ps5pcgamelauncher/games/steam-20/game.exe').read_bytes(), b'MZ')
        self.assertFalse((usb / 'ps5steam').exists())
        text = profile.read_text()
        self.assertIn(f'{win(usb)}\\ps5pcgamelauncher\\games\\steam-20\\game.exe', text)
        self.assertIn(f'{win(c["data"])}\\ps5steam\\games', text)  # /data references belong to the /data rename
        self.assertEqual((reg / 'user.reg').read_text(), f'"A"="{win(usb, True)}\\\\ps5pcgamelauncher\\\\games\\\\steam-20"\n')
        again = self.run_json('rebrand-mount', usb, c['pw'])
        self.assertEqual((again['rc'], again['state']), (0, NONE))
        # A drive whose rename fails stays usable under the old name.
        usb1 = self.work / 'mnt/usb1'
        (usb1 / 'ps5steam/games').mkdir(parents=True)
        failed = self.run_json('rebrand-mount', usb1, c['pw'], 2, errno.EXDEV)
        self.assertEqual((failed['rc'], failed['state'], failed['games']), (-1, FALLBACK, str(usb1 / 'ps5steam/games')))
        # Empty drive: the new folder name.
        usb2 = self.work / 'mnt/usb2'
        usb2.mkdir()
        self.assertEqual(self.run_json('games-dir', usb2)['games'], str(usb2 / 'ps5pcgamelauncher/games'))


if __name__ == '__main__':
    unittest.main()
