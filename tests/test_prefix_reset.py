"""'Reset Windows': a new Wine prefix that keeps the player's data (src/prefix_reset.c, docs/WINDOWS_RESET.md; night plan
2026-11-15 P3). Every case runs on a temporary tree shaped like a prospero-win prefix."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
USER = 'steamuser'


def write(path, text='x'):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def make_prefix(root, tag):
    """A prefix as the template makes it (tag marks whose files are whose)."""
    write(root / 'system.reg', f'WINE REGISTRY {tag}\n')
    write(root / 'user.reg', f'WINE REGISTRY {tag}\n')
    write(root / 'drive_c/.ps5steam-template', tag)
    write(root / 'drive_c/windows/system32/kernel32.dll', tag)
    write(root / 'drive_c/Program Files/Common Files/System/wine.txt', tag)
    write(root / 'drive_c/Program Files/Internet Explorer/iexplore.exe', tag)
    write(root / 'drive_c/Program Files (x86)/Windows NT/accessories/wordpad.exe', tag)
    write(root / 'drive_c/ProgramData/Microsoft/Windows/Start Menu/x.lnk', tag)
    write(root / f'drive_c/users/{USER}/AppData/Roaming/Microsoft/wine.txt', tag)
    write(root / f'drive_c/users/{USER}/Documents/template.txt', tag)
    write(root / f'drive_c/users/{USER}/Desktop/template.txt', tag)
    write(root / 'drive_c/users/Public/Documents/public.txt', tag)
    (root / 'dosdevices').mkdir(parents=True, exist_ok=True)
    os.symlink('../drive_c', root / 'dosdevices/c:')


def play(root):
    """What a game and its installers leave in the prefix."""
    write(root / f'drive_c/users/{USER}/AppData/Local/Game/save1.sav', 'progress')
    write(root / f'drive_c/users/{USER}/Documents/My Games/Game/settings.ini', 'fov=90')
    write(root / f'drive_c/users/{USER}/Saved Games/Game/slot0', 'slot')
    write(root / 'drive_c/users/Public/Documents/Game/shared.cfg', 'shared')
    write(root / 'drive_c/Program Files (x86)/NVIDIA Corporation/PhysX/Engine/PhysXCore.dll', 'physx')
    write(root / 'drive_c/Program Files/Common Files/System/game_codec.dll', 'codec')
    write(root / 'drive_c/Program Files/Common Files/System/wine.txt', 'changed by the game')
    write(root / 'drive_c/ProgramData/Game/profile.dat', 'pd')
    write(root / 'drive_c/windows/system32/d3dx9_43.dll', 'broken copy')
    write(root / 'drive_c/users/steamuser/Desktop/junk.lnk', 'junk')
    write(root / 'user.reg', 'WINE REGISTRY damaged\n')


class PrefixResetTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / 'reset'
        cls.small = Path(cls.tmp.name) / 'reset-small'
        base = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                '-fno-sanitize-recover=undefined', '-DAPP_PATHS_TEST', '-I', str(ROOT / 'src'), str(ROOT / 'tests/prefix_reset_harness.c'),
                str(ROOT / 'src/prefix_reset.c'), str(ROOT / 'src/app_paths.c'), str(ROOT / 'src/memory_budget.c')]
        subprocess.run([*base, '-o', str(cls.bin)], check=True)
        subprocess.run([*base, '-DPREFIX_RESET_REMOVE_MAX=10u', '-o', str(cls.small)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        self.prefixes = self.work / 'prefixes'
        self.prefix = self.prefixes / 'steam-220'
        self.old = self.prefixes / 'steam-220.reset-old'

    def tearDown(self):
        shutil.rmtree(self.work, ignore_errors=True)

    def h(self, *args, binary=None):
        out = subprocess.run([str(binary or self.bin), *map(str, args)], capture_output=True, env=ENV, timeout=60)
        self.assertEqual(out.returncode, 0, out.stderr.decode(errors='replace'))
        r = json.loads(out.stdout)
        self.assertEqual(r['managed_end'], 0)
        return r

    def full_reset(self):
        make_prefix(self.prefix, 'old')
        play(self.prefix)
        self.assertEqual(self.h('begin', self.prefix)['rc'], 0)
        self.assertFalse(self.prefix.exists())
        self.assertTrue(self.old.is_dir())
        self.assertEqual(self.h('pending', self.prefix)['rc'], 1)
        make_prefix(self.prefix, 'new')   # the next launch: runtime_prefix_prepare from the template
        return self.h('finish', self.prefix)

    def test_reset_keeps_saves_installed_programs_and_drops_the_rest(self):
        r = self.full_reset()
        self.assertEqual((r['rc'], r['error'], r['left_over']), (0, 0, 0))
        u = self.prefix / f'drive_c/users/{USER}'
        # user data: the old folders win as a whole
        self.assertEqual((u / 'AppData/Local/Game/save1.sav').read_text(), 'progress')
        self.assertEqual((u / 'AppData/Roaming/Microsoft/wine.txt').read_text(), 'old')
        self.assertEqual((u / 'Documents/My Games/Game/settings.ini').read_text(), 'fov=90')
        self.assertFalse((u / 'Documents/template.txt').read_text() == 'new')
        self.assertEqual((u / 'Saved Games/Game/slot0').read_text(), 'slot')
        self.assertEqual((self.prefix / 'drive_c/users/Public/Documents/Game/shared.cfg').read_text(), 'shared')
        # other user folders come from the new prefix
        self.assertEqual((u / 'Desktop/template.txt').read_text(), 'new')
        self.assertFalse((u / 'Desktop/junk.lnk').exists())
        # Program Files* / ProgramData: the new prefix wins, the old fills what it lacks
        pf = self.prefix / 'drive_c/Program Files'
        self.assertEqual((pf / 'Common Files/System/wine.txt').read_text(), 'new')
        self.assertEqual((pf / 'Common Files/System/game_codec.dll').read_text(), 'codec')
        self.assertEqual((pf / 'Internet Explorer/iexplore.exe').read_text(), 'new')
        self.assertEqual((self.prefix / 'drive_c/Program Files (x86)/NVIDIA Corporation/PhysX/Engine/PhysXCore.dll').read_text(), 'physx')
        self.assertEqual((self.prefix / 'drive_c/ProgramData/Game/profile.dat').read_text(), 'pd')
        # Windows itself and the registry are new
        self.assertEqual((self.prefix / 'user.reg').read_text(), 'WINE REGISTRY new\n')
        self.assertFalse((self.prefix / 'drive_c/windows/system32/d3dx9_43.dll').exists())
        self.assertEqual((self.prefix / 'drive_c/.ps5steam-template').read_text(), 'new')
        self.assertEqual(os.readlink(self.prefix / 'dosdevices/c:'), '../drive_c')
        # the old tree is gone
        self.assertFalse(self.old.exists())
        self.assertEqual(self.h('pending', self.prefix)['rc'], 0)
        self.assertGreaterEqual(r['kept'], 4)
        self.assertGreaterEqual(r['filled'], 3)
        self.assertGreater(r['removed'], 0)
        self.assertEqual(sorted(p.name for p in self.prefixes.iterdir()), ['steam-220'])

    def test_begin_without_a_prefix_and_twice(self):
        self.prefixes.mkdir()
        self.assertEqual(self.h('begin', self.prefix)['rc'], 1)   # nothing to reset
        make_prefix(self.prefix, 'old')
        self.assertEqual(self.h('begin', self.prefix)['rc'], 0)
        self.assertEqual(self.h('begin', self.prefix)['rc'], 1)   # already waiting for the next launch
        self.assertTrue(self.old.is_dir())

    def test_finish_without_the_new_prefix_waits(self):
        make_prefix(self.prefix, 'old')
        play(self.prefix)
        self.assertEqual(self.h('begin', self.prefix)['rc'], 0)
        r = self.h('finish', self.prefix)
        self.assertEqual(r['rc'], 1)
        self.assertTrue(self.old.is_dir())
        self.prefix.mkdir()   # the copy failed half-way: no drive_c yet
        self.assertEqual(self.h('finish', self.prefix)['rc'], 1)
        self.assertTrue((self.old / f'drive_c/users/{USER}/Saved Games/Game/slot0').is_file())

    def test_nothing_pending_is_a_no_op(self):
        make_prefix(self.prefix, 'new')
        r = self.h('finish', self.prefix)
        self.assertEqual((r['rc'], r['kept'], r['filled'], r['removed']), (0, 0, 0, 0))
        self.assertEqual((self.prefix / 'user.reg').read_text(), 'WINE REGISTRY new\n')

    def test_interrupted_finish_is_repeated_safely(self):
        make_prefix(self.prefix, 'old')
        play(self.prefix)
        self.assertEqual(self.h('begin', self.prefix)['rc'], 0)
        make_prefix(self.prefix, 'new')
        # Interrupted after the saves moved: the small build stops removing the old tree after 10 entries.
        r = self.h('finish', self.prefix, binary=self.small)
        self.assertEqual((r['rc'], r['errno'], r['left_over']), (-1, 7, 1))   # E2BIG: everything kept moved already
        self.assertTrue(self.old.exists())
        save = self.prefix / f'drive_c/users/{USER}/Saved Games/Game/slot0'
        self.assertEqual(save.read_text(), 'slot')
        # The next launch finishes the job; nothing kept is lost or duplicated.
        r = self.h('finish', self.prefix)
        self.assertEqual(r['rc'], 0)
        self.assertFalse(self.old.exists())
        self.assertEqual(save.read_text(), 'slot')
        self.assertEqual((self.prefix / 'drive_c/Program Files/Common Files/System/game_codec.dll').read_text(), 'codec')

    def test_second_reset_with_an_unfinished_first_one(self):
        make_prefix(self.prefix, 'old')
        play(self.prefix)
        self.assertEqual(self.h('begin', self.prefix)['rc'], 0)
        make_prefix(self.prefix, 'new')
        # the launch made the new prefix but never finished; the player resets again
        r = self.h('begin', self.prefix)
        self.assertEqual(r['rc'], 0)
        self.assertFalse(self.prefix.exists())
        self.assertEqual((self.old / f'drive_c/users/{USER}/Saved Games/Game/slot0').read_text(), 'slot')
        self.assertEqual((self.old / 'user.reg').read_text(), 'WINE REGISTRY new\n')
        make_prefix(self.prefix, 'newer')
        self.assertEqual(self.h('finish', self.prefix)['rc'], 0)
        self.assertEqual((self.prefix / f'drive_c/users/{USER}/Saved Games/Game/slot0').read_text(), 'slot')

    def test_broken_prefix_during_a_waiting_reset_goes_to_trash(self):
        make_prefix(self.prefix, 'old')
        play(self.prefix)
        self.assertEqual(self.h('begin', self.prefix)['rc'], 0)
        write(self.prefix / 'half-copied.txt')   # no drive_c
        r = self.h('begin', self.prefix)
        self.assertEqual(r['rc'], 1)
        self.assertFalse(self.prefix.exists())
        self.assertTrue((self.old / f'drive_c/users/{USER}/Saved Games/Game/slot0').is_file())
        make_prefix(self.prefix, 'new')
        self.assertEqual(self.h('finish', self.prefix)['rc'], 0)
        self.assertFalse(self.old.exists())

    def test_links_are_moved_or_unlinked_never_followed(self):
        outside = self.work / 'outside'
        write(outside / 'precious.txt', 'keep me')
        make_prefix(self.prefix, 'old')
        os.symlink(outside, self.prefix / 'drive_c/windows/escape')
        os.symlink(outside, self.prefix / f'drive_c/users/{USER}/Saved Games')
        self.assertEqual(self.h('begin', self.prefix)['rc'], 0)
        make_prefix(self.prefix, 'new')
        self.assertEqual(self.h('finish', self.prefix)['rc'], 0)
        self.assertEqual((outside / 'precious.txt').read_text(), 'keep me')
        self.assertTrue((self.prefix / f'drive_c/users/{USER}/Saved Games').is_symlink())   # the player's link moved as a link

    def test_old_tree_as_a_link_is_refused(self):
        outside = self.work / 'outside'
        write(outside / 'precious.txt', 'keep me')
        self.prefixes.mkdir()
        os.symlink(outside, self.old)
        self.assertEqual(self.h('pending', self.prefix)['rc'], -1)
        self.assertEqual(self.h('discard', self.prefix)['rc'], -1)
        self.assertEqual((outside / 'precious.txt').read_text(), 'keep me')

    def test_discard(self):
        make_prefix(self.prefix, 'old')
        self.assertEqual(self.h('begin', self.prefix)['rc'], 0)
        r = self.h('discard', self.prefix)
        self.assertEqual(r['rc'], 0)
        self.assertFalse(self.old.exists())
        self.assertEqual(self.h('discard', self.prefix)['rc'], 0)

    def test_bad_paths_are_refused(self):
        for bad in ['', 'relative/steam-220', '/', '/steam-220', '/a/../b', '/a/./b', '/a//b', '/a/b/', '/a/' + 'x' * 1100]:
            for cmd in ('begin', 'pending', 'finish', 'discard'):
                r = self.h(cmd, bad)
                self.assertEqual((r['rc'], r['errno']), (-1, 22), (cmd, bad))

    def test_prefix_that_is_a_file_is_refused(self):
        self.prefixes.mkdir()
        write(self.prefix, 'not a dir')
        r = self.h('begin', self.prefix)
        self.assertEqual((r['rc'], r['errno']), (-1, 20))


if __name__ == '__main__':
    unittest.main()
