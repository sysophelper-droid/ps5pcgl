"""Game data outside the game folder (src/game_data.c, docs/GAME_DATA_CLEANUP.md): "Usuń grę i dane" removes exactly the
game's prefix, profiles and Cloud state; the cleanup scan finds data of games that are no longer installed. ASan + UBSan;
links are never followed, paths outside the roots are refused, the managed memory counter returns to zero."""
import errno
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
LOCAL = 3 << 28
EPIC = 1 << 28
GOG = 2 << 28
PREFIX, PW_PROFILE, PROFILE, CLOUD = 1, 2, 4, 8
D_PURGED, D_PURGE_FAILED, D_REFUSED, D_SCAN, D_SKIPPED = 1, 2, 4, 10, 14


class GameDataTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        flags = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                 '-fno-sanitize-recover=undefined', '-DAPP_PATHS_TEST', '-I', str(ROOT / 'src'),
                 '-include', str(ROOT / 'tests/tracked_at.h')]
        files = [str(ROOT / 'tests/tracked_at.c'), str(ROOT / 'tests/game_data_harness.c'), str(ROOT / 'src/game_data.c'), str(ROOT / 'src/app_paths.c'),
                 str(ROOT / 'src/memory_budget.c')]
        cls.bin = Path(cls.tmp.name) / 'game_data'
        subprocess.run([*flags, *files, '-o', str(cls.bin)], check=True)
        cls.small = Path(cls.tmp.name) / 'game_data_small'   # walk cap of 10 entries: "co najmniej"
        subprocess.run([*flags, '-DGAME_DATA_WALK_MAX=10u', *files, '-o', str(cls.small)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        self.private = self.work / 'private'; self.pw = self.work / 'pw'
        for d in [self.private / 'profiles', self.private / 'cloud', self.pw / 'prefixes', self.pw / 'profiles']:
            d.mkdir(parents=True)

    def tearDown(self):
        shutil.rmtree(self.work, ignore_errors=True)

    def run_cmd(self, *args, binary=None):
        out = subprocess.run([str(binary or self.bin), args[0], str(self.work), *map(str, args[1:])], capture_output=True, text=True,
                             env=ENV, timeout=120)
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertNotIn('runtime error', out.stderr)
        r = json.loads(out.stdout)
        self.assertEqual(r['managed_end'], 0); self.assertEqual(r['diag_bad'], 0)
        return r

    def write(self, path, size):
        path.parent.mkdir(parents=True, exist_ok=True); path.write_bytes(os.urandom(size)); return size

    def prefix(self, stem, files=(('drive_c/users/steamuser/Saved Games/save.dat', 3000), ('user.reg', 500), ('system.reg', 700))):
        total = 0
        for rel, size in files:
            total += self.write(self.pw / 'prefixes' / stem / rel, size)
        return total

    def test_purge_removes_only_that_games_data_and_never_follows_links(self):
        keep = self.work / 'outside'; keep.mkdir(); (keep / 'precious.txt').write_bytes(b'x' * 1000)
        size = self.prefix('steam-220')
        p = self.pw / 'prefixes' / 'steam-220'
        common = p / 'drive_c/Program Files (x86)/Steam/steamapps/common'
        common.mkdir(parents=True)
        size += (common / '.pw-symlinks').write_text(f'Game\t{keep}\n')
        (p / 'drive_c' / 'outside').symlink_to(keep); (p / 'file-link').symlink_to(keep / 'precious.txt')
        (p / 'deep' / 'a' / 'b' / 'c').mkdir(parents=True); size += self.write(p / 'deep' / 'a' / 'b' / 'c' / 'x.bin', 64)
        size += self.write(self.pw / 'profiles' / 'steam-220.profile', 300)
        size += self.write(self.private / 'profiles' / 'steam-220.bin', 200) + self.write(self.private / 'profiles' / 'steam-220.bin.tmp', 10)
        # Profile settings and executable choices, with their staging copies.
        beside = [self.private / 'profiles' / f'steam-220{s}'
                  for s in ('.x.bin', '.x.bin.tmp', '.y.bin', '.y.bin.tmp', '.exe.bin', '.exe.bin.tmp', '.d.bin', '.d.bin.tmp', '.h.bin', '.h.bin.tmp', '.l.bin', '.l.bin.tmp')]
        for f in beside: size += self.write(f, 56)
        size += self.write(self.private / 'cloud' / '220' / 'baseline.txt', 50) + self.write(self.private / 'cloud' / '220' / 'backup' / 's.sav', 40)
        # neighbours with similar names stay
        self.prefix('steam-2200'); self.write(self.pw / 'profiles' / 'steam-2200.profile', 10); self.write(self.pw / 'profiles' / 'profiles.lst', 30)
        self.write(self.private / 'profiles' / 'steam-22.bin', 10); self.write(self.private / 'profiles' / 'steam-22.y.bin', 10); self.write(self.private / 'cloud' / '2200' / 'baseline.txt', 5)
        self.write(self.private / 'cloud' / 'epic-220' / 'epic-baseline.bin', 5)
        r = self.run_cmd('purge', 220)
        self.assertEqual((r['rc'], r['parts'], r['failed'], r['bytes']), (0, PREFIX | PW_PROFILE | PROFILE | CLOUD, 0, size))
        self.assertFalse(p.exists()); self.assertFalse((self.private / 'cloud' / '220').exists())
        self.assertFalse((self.pw / 'profiles' / 'steam-220.profile').exists())
        self.assertFalse((self.private / 'profiles' / 'steam-220.bin').exists()); self.assertFalse((self.private / 'profiles' / 'steam-220.bin.tmp').exists())
        for f in beside: self.assertFalse(f.exists(), f)
        self.assertEqual((keep / 'precious.txt').read_bytes(), b'x' * 1000)   # link targets untouched
        for kept in [self.pw / 'prefixes' / 'steam-2200' / 'user.reg', self.pw / 'profiles' / 'steam-2200.profile', self.pw / 'profiles' / 'profiles.lst',
                     self.private / 'profiles' / 'steam-22.bin', self.private / 'profiles' / 'steam-22.y.bin', self.private / 'cloud' / '2200' / 'baseline.txt',
                     self.private / 'cloud' / 'epic-220' / 'epic-baseline.bin']:
            self.assertTrue(kept.exists(), kept)
        self.assertEqual(r['codes'][D_PURGED], 1)
        again = self.run_cmd('purge', 220)   # nothing left: fine, no part reported
        self.assertEqual((again['rc'], again['parts'], again['bytes']), (0, 0, 0))

    def test_purge_of_epic_gog_and_local_games_uses_their_stems(self):
        for gid, stem in [(EPIC | 5, 'epic-5'), (GOG | 9, 'gog-9'), (LOCAL | 7, 'local-7')]:
            self.prefix(stem); self.write(self.pw / 'profiles' / (stem + '.profile'), 10); self.write(self.private / 'profiles' / (stem + '.bin'), 10)
            self.write(self.private / 'cloud' / stem / 'x.bin', 10)
            r = self.run_cmd('purge', gid)
            self.assertEqual((r['rc'], r['parts']), (0, 15), stem)
            self.assertEqual(list((self.pw / 'prefixes').iterdir()), []); self.assertEqual(list((self.private / 'cloud').iterdir()), [])
        r = self.run_cmd('purge', 0)
        self.assertEqual((r['rc'], r['errno']), (-1, errno.EINVAL))
        r = self.run_cmd('purge', 7 << 28 | 1)   # unknown provider
        self.assertEqual((r['rc'], r['errno']), (-1, errno.EINVAL))

    def test_remove_refuses_paths_outside_the_roots_and_names_that_are_not_stems(self):
        outside = self.work / 'elsewhere' / 'steam-220'; self.write(outside / 'f', 10)
        for path in [outside, self.pw / 'prefixes' / '..' / 'steam-220', self.pw / 'prefixes' / 'default', self.pw / 'prefixes' / 'steam-0220',
                     self.pw / 'prefixes' / 'steam-220x', self.pw / 'profiles' / 'steam-220', self.private / 'cloud' / '0220', self.work / 'steam-1',
                     'steam-220', self.pw / 'prefixes' / 'steam-220' / 'drive_c']:
            if isinstance(path, Path) and path.parent.name in ('prefixes', 'profiles', 'cloud') and path.name != '..':
                self.write(path / 'f', 10)
            r = self.run_cmd('remove', path)
            self.assertEqual((r['rc'], r['errno']), (-1, errno.EPERM), path)
        self.assertTrue((outside / 'f').exists()); self.assertTrue((self.pw / 'prefixes' / 'default' / 'f').exists())
        self.assertTrue((self.pw / 'prefixes' / 'steam-0220' / 'f').exists())
        # a file named like a stem is not a prefix: refused, kept
        self.write(self.pw / 'prefixes' / 'steam-221', 10)
        r = self.run_cmd('remove', self.pw / 'prefixes' / 'steam-221')
        self.assertEqual((r['rc'], r['errno']), (-1, errno.ENOTDIR)); self.assertTrue((self.pw / 'prefixes' / 'steam-221').exists())
        # a prefix that is a link: the link goes, its target stays
        target = self.work / 'target'; self.write(target / 'keep.bin', 10)
        (self.pw / 'prefixes' / 'steam-222').symlink_to(target)
        r = self.run_cmd('remove', self.pw / 'prefixes' / 'steam-222')
        self.assertEqual((r['rc'], r['bytes']), (0, 0)); self.assertFalse((self.pw / 'prefixes' / 'steam-222').is_symlink())
        self.assertTrue((target / 'keep.bin').exists())
        # absent: nothing to do
        self.assertEqual(self.run_cmd('remove', self.pw / 'prefixes' / 'steam-223')['rc'], 0)
        # the prefixes root itself a link: nothing below it is removed
        real = self.work / 'real-prefixes'; self.write(real / 'steam-224' / 'f', 10)
        shutil.rmtree(self.pw / 'prefixes'); (self.pw / 'prefixes').symlink_to(real)
        r = self.run_cmd('remove', self.pw / 'prefixes' / 'steam-224')
        self.assertEqual((r['rc'], r['errno']), (-1, errno.ENOTDIR)); self.assertTrue((real / 'steam-224' / 'f').exists())
        self.assertGreaterEqual(r['codes'][D_REFUSED], 1)

    def test_purge_never_follows_a_profiles_root_that_is_a_link_and_scan_finds_orphan_beside_files(self):
        """Review N5 (120 Hz leftovers): the "profiles" roots are directories of files; one that is a link (to another place) is
        refused - none of the game's record, staging copy or files beside it is removed through it - and the other parts still go.
        A game with only files beside a record ("<stem>.x.bin"/"<stem>.y.bin" left after a failed removal) is found by the
        cleanup scan, measured and purged."""
        elsewhere = self.work / 'elsewhere'
        victims = [elsewhere / f'steam-220{s}' for s in ('.bin', '.bin.tmp', '.x.bin', '.x.bin.tmp', '.y.bin', '.y.bin.tmp')]
        for f in victims: self.write(f, 20)
        shutil.rmtree(self.private / 'profiles'); (self.private / 'profiles').symlink_to(elsewhere)
        pw_else = self.work / 'pw-elsewhere'; self.write(pw_else / 'steam-220.profile', 20)
        shutil.rmtree(self.pw / 'profiles'); (self.pw / 'profiles').symlink_to(pw_else)
        self.prefix('steam-220')
        r = self.run_cmd('purge', 220)
        self.assertEqual((r['rc'], r['errno'], r['failed']), (-1, errno.ENOTDIR, 2))
        self.assertEqual(r['parts'] & PREFIX, PREFIX)                         # the prefix still went
        for f in victims + [pw_else / 'steam-220.profile']: self.assertTrue(f.exists(), f)
        self.assertGreaterEqual(r['codes'][D_REFUSED], 2)
        # a real directory again: a game with only orphan files beside a record
        (self.private / 'profiles').unlink(); (self.private / 'profiles').mkdir(); (self.pw / 'profiles').unlink(); (self.pw / 'profiles').mkdir()
        size = sum(self.write(self.private / 'profiles' / f'steam-330{s}', n) for s, n in (('.x.bin', 56), ('.y.bin', 56), ('.y.bin.tmp', 7)))
        self.write(self.private / 'profiles' / 'steam-331.z.bin', 5)            # not ours: skipped
        self.write(self.private / 'profiles' / 'steam-332.exe.bin', 20)
        self.write(self.private / 'profiles' / 'steam-333.h.bin', 56)
        r = self.run_cmd('scan', 0, 1)
        items = {i['appid']: i for i in r['items']}
        self.assertEqual((items[330]['parts'], items[330]['bytes']), (PROFILE, size))
        self.assertNotIn(331, items)
        self.assertEqual((items[332]['parts'], items[332]['bytes']), (PROFILE, 20))
        self.assertEqual((items[333]['parts'], items[333]['bytes']), (PROFILE, 56))
        r = self.run_cmd('purge', 330)
        self.assertEqual((r['rc'], r['parts'], r['bytes']), (0, PROFILE, size))
        r = self.run_cmd('purge', 332)
        self.assertEqual((r['rc'], r['parts'], r['bytes']), (0, PROFILE, 20))
        r = self.run_cmd('purge', 333)
        self.assertEqual((r['rc'], r['parts'], r['bytes']), (0, PROFILE, 56))
        self.assertEqual(sorted(p.name for p in (self.private / 'profiles').iterdir()), ['steam-331.z.bin'])

    def scan_tree(self):
        sizes = {}
        sizes[220] = self.prefix('steam-220')                              # installed: kept
        sizes[330] = self.prefix('steam-330') + self.write(self.pw / 'profiles' / 'steam-330.profile', 100)
        sizes[EPIC | 5] = self.prefix('epic-5') + self.write(self.private / 'cloud' / 'epic-5' / 'epic-baseline.bin', 77)
        sizes[LOCAL | 7] = self.prefix('local-7')                          # in the local registry: kept
        sizes[LOCAL | 8] = self.prefix('local-8')
        sizes[GOG | 9] = self.write(self.pw / 'profiles' / 'gog-9.profile', 33)
        sizes[440] = self.write(self.private / 'profiles' / 'steam-440.bin', 44)
        sizes[550] = self.write(self.private / 'cloud' / '550' / 'baseline.txt', 55)
        for junk in ['default', 'steam-0x', 'tmp', 'steam-', 'epic-12a']:
            self.write(self.pw / 'prefixes' / junk / 'f', 1)
        self.write(self.pw / 'profiles' / 'profiles.lst', 5); self.write(self.private / 'profiles' / 'profiles.lock', 0)
        self.write(self.private / 'cloud' / 'junk' / 'f', 1); self.write(self.private / 'cloud' / 'steam-660' / 'f', 1)
        # a link inside a candidate's prefix to a big file outside is never measured nor followed
        big = self.work / 'big.bin'; self.write(big, 5_000_000); (self.pw / 'prefixes' / 'steam-330' / 'big').symlink_to(big)
        return sizes

    def test_scan_keeps_installed_and_local_registry_games_and_skips_unknown_names(self):
        sizes = self.scan_tree()
        r = self.run_cmd('scan', 0, 1, 220, LOCAL | 7)
        items = {i['appid']: i for i in r['items']}
        want = {330: PREFIX | PW_PROFILE, 440: PROFILE, 550: CLOUD, EPIC | 5: PREFIX | CLOUD, GOG | 9: PW_PROFILE, LOCAL | 8: PREFIX}
        self.assertEqual({k: v['parts'] for k, v in items.items()}, want)
        for k in want:
            self.assertEqual(items[k]['bytes'], sizes[k], k)
        self.assertEqual(r['bytes'], sum(sizes[k] for k in want))
        self.assertEqual([i['appid'] for i in r['items']], sorted(want))
        self.assertEqual((r['kept'], r['at_least'], r['more']), (2, 0, 0))
        self.assertEqual(r['skipped'], 9)   # 5 junk prefixes, profiles.lst, profiles.lock, cloud/junk, cloud/steam-660
        self.assertEqual(r['codes'][D_SCAN], 1); self.assertEqual(r['codes'][D_SKIPPED], 1)
        # registry unknown: every local game stays
        r = self.run_cmd('scan', 1, 1, 220)
        self.assertNotIn(LOCAL | 8, [i['appid'] for i in r['items']]); self.assertNotIn(LOCAL | 7, [i['appid'] for i in r['items']])
        # without sizes (the check right before the removal)
        r = self.run_cmd('scan', 0, 0, 220, LOCAL | 7)
        self.assertEqual((len(r['items']), r['bytes']), (6, 0))
        # nothing was removed by scanning
        self.assertTrue((self.pw / 'prefixes' / 'steam-330' / 'user.reg').exists())
        # then the cleanup removes each candidate with purge: only the candidates go
        for appid in want:
            self.assertEqual(self.run_cmd('purge', appid)['rc'], 0)
        self.assertEqual(sorted(p.name for p in (self.pw / 'prefixes').iterdir()), ['default', 'epic-12a', 'local-7', 'steam-', 'steam-0x', 'steam-220', 'tmp'])
        self.assertEqual(sorted(p.name for p in (self.private / 'cloud').iterdir()), ['junk', 'steam-660'])
        self.assertTrue((self.work / 'big.bin').exists())
        self.assertEqual(self.run_cmd('scan', 0, 1, 220, LOCAL | 7)['count'], 0)

    def test_scan_size_walk_is_bounded_and_reported_as_a_lower_bound(self):
        self.scan_tree()
        r = self.run_cmd('scan', 0, 1, 220, LOCAL | 7, binary=self.small)
        self.assertEqual(r['at_least'], 1)
        self.assertLess(r['bytes'], 5_000_000)
        self.assertEqual(r['count'], 6)

    def test_scan_of_missing_roots_finds_nothing(self):
        shutil.rmtree(self.pw); shutil.rmtree(self.private / 'cloud')
        r = self.run_cmd('scan', 0, 1)
        self.assertEqual((r['rc'], r['count'], r['bytes']), (0, 0, 0))


if __name__ == '__main__':
    unittest.main()
