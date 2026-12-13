"""Local games: scan, .exe ranking, ids, limits (src/local_games.c, docs/LOCAL_GAMES.md section 7)."""
import errno
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_test_pe as M  # noqa: E402

SOURCES = ['local_games.c', 'local_batch.c', 'pe_image.c', 'storage_targets.c', 'i18n.c', 'i18n_plural.c', 'app_paths.c', 'private_store.c', 'memory_budget.c', 'settings_platform.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=1' if sys.platform != 'darwin' else 'detect_leaks=0',
       'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
LOCAL = 3 << 28
DIAG_LOCAL_SCAN = None
NO_EXE, UNSUPPORTED = 1, 2
MIB = 1024 * 1024


def diag_index():
    import re
    header = (ROOT / 'src/diagnostics.h').read_text()
    names = re.findall(r'\bDIAG_[A-Z_0-9]+\b', header.split('typedef enum {', 1)[1].split('}', 1)[0])
    return names.index('DIAG_LOCAL_SCAN')


def pe(arch=64, size=0, **kw):
    data = M.make_game(arch=arch, imports=kw.pop('imports', ("kernel32.dll", "d3d11.dll")), **kw).build()
    if size > len(data):
        data += b'\0' * (size - len(data))
    return data


class LocalGamesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.harness = Path(cls.tmp.name) / 'local_games_harness'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-D_DARWIN_C_SOURCE', '-DLOCAL_GAMES_TEST',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'),
                        str(ROOT / 'tests/local_games_harness.c'), *[str(ROOT / 'src' / s) for s in SOURCES],
                        '-lpthread', '-o', str(cls.harness)], check=True)
        cls.diag = diag_index()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.case = tempfile.TemporaryDirectory()
        self.w = Path(self.case.name)
        (self.w / 'data').mkdir()
        (self.w / 'mnt').mkdir()
        (self.w / 'priv').mkdir(mode=0o700)

    def tearDown(self):
        self.case.cleanup()

    def usb(self, slot, games='Games'):
        d = self.w / 'mnt' / ('usb%d' % slot) / games
        d.mkdir(parents=True, exist_ok=True)
        return d

    def put(self, path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def run_h(self, *args):
        r = subprocess.run([str(self.harness), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=300)
        self.assertEqual(r.returncode, 0, r.stderr)
        diags = [json.loads(l) for l in r.stderr.splitlines() if l.startswith('{"diag"')]
        self.last_stderr = r.stderr
        return [json.loads(l) for l in r.stdout.splitlines()], diags

    def scan(self, *extra, local='-', registry=None, times=1):
        reg = str(self.w / 'priv') if registry is None else registry
        out, diags = self.run_h('scan', self.w / 'data', self.w / 'mnt', local, reg, times, *extra)
        for o in out:
            self.assertEqual(o['rc'], 0, o)
            self.assertEqual(o['memory'], 0)
        self.diags = [(d['result'], d['error']) for d in diags if d['diag'] == self.diag]
        return out if times > 1 else out[0]

    def by_name(self, scan):
        return {g['name']: g for g in scan['games']}

    # 1
    def test_scan_usb_games_folder(self):
        g = self.usb(1)
        self.put(g / 'Alpha' / 'Alpha.exe', pe(size=2 * MIB))
        self.put(g / 'Beta' / 'bin' / 'Beta.exe', pe(arch=32, size=3 * MIB))
        s = self.scan()
        self.assertEqual(len(s['games']), 2)
        ids = [x['id'] for x in s['games']]
        self.assertEqual(ids, sorted(ids))
        for x in s['games']:
            self.assertEqual(x['id'] >> 28, 3)
            self.assertEqual((x['target'], x['root'], x['problem'], x['complete'], x['found']), (17, 1, 0, 1, 1))
        n = self.by_name(s)
        self.assertEqual((n['Alpha']['exe'], n['Alpha']['arch']), ('Alpha.exe', 64))
        self.assertEqual((n['Beta']['exe'], n['Beta']['arch']), ('bin/Beta.exe', 32))
        self.assertEqual(s['apps'], 2)
        self.assertIn((2, 2), self.diags)

    # 2
    def test_scan_data_local_folder(self):
        local = self.w / 'priv' / 'local'
        self.put(local / 'Gamma' / 'Gamma.exe', pe(size=2 * MIB))
        s = self.scan(local=local)
        self.assertEqual([(x['name'], x['root'], x['target']) for x in s['games']], [('Gamma', 0, 1)])

    # 3
    def test_games_folder_case_insensitive(self):
        self.put(self.usb(0, 'GAMES') / 'A' / 'a.exe', pe(size=2 * MIB))
        self.put(self.usb(2, 'games') / 'B' / 'b.exe', pe(size=2 * MIB))
        s = self.scan()
        self.assertEqual(sorted((x['name'], x['target']) for x in s['games']), [('A', 16), ('B', 18)])

    # 4
    def test_skips_system_and_own_folders(self):
        g = self.usb(0)
        for name in ('$RECYCLE.BIN', '.hidden', 'ps5pcgamelauncher', 'PS5STEAM', 'System Volume Information', 'Real'):
            self.put(g / name / 'x.exe', pe(size=2 * MIB))
        self.put(g / 'loose.exe', pe(size=2 * MIB))   # a file, not a folder
        s = self.scan()
        self.assertEqual([x['name'] for x in s['games']], ['Real'])

    # 5
    def test_folder_without_exe_listed_with_problem(self):
        self.put(self.usb(0) / 'Docs' / 'readme.txt', b'hello')
        s = self.scan()
        self.assertEqual([(x['name'], x['exe'], x['problem']) for x in s['games']], [('Docs', '', NO_EXE)])
        self.assertEqual(s['stats']['no_exe'], 1)
        self.assertIn((10, 1), self.diags)

    # 6
    def test_rank_prefers_shipping_over_stub(self):
        g = self.usb(0) / 'X'
        self.put(g / 'X.exe', pe(size=200 * 1024))
        self.put(g / 'X' / 'Binaries' / 'Win64' / 'X-Win64-Shipping.exe', pe(size=3 * MIB))
        self.put(g / 'Engine' / 'Binaries' / 'Win64' / 'CrashReportClient.exe', pe(size=4 * MIB))
        s = self.scan()
        self.assertEqual(s['games'][0]['exe'], 'X/Binaries/Win64/X-Win64-Shipping.exe')

    # 7
    def test_rank_rejects_uninstaller_crash_launcher_tools(self):
        g = self.usb(0) / 'Quest'
        for name in ('unins000.exe', 'CrashReporter.exe', 'UnityCrashHandler64.exe', 'vc_redist.x64.exe',
                     '_CommonRedist/DirectX/DXSETUP.exe'):
            self.put(g / name, pe(size=8 * MIB))
        self.put(g / 'Game.exe', pe(size=2 * MIB))
        self.assertEqual(self.scan()['games'][0]['exe'], 'Game.exe')
        self.put(self.usb(1) / 'Lone' / 'Launcher.exe', pe(size=2 * MIB))
        n = self.by_name(self.scan())
        self.assertEqual((n['Lone']['exe'], n['Lone']['problem']), ('Launcher.exe', 0))

    # 8
    def test_rank_rejects_non_pe_and_dll_and_arm64(self):
        g = self.usb(0) / 'Odd'
        self.put(g / 'Odd.exe', b'not a program' * 1000)
        self.put(g / 'OddLib.exe', pe(size=2 * MIB, dll=True))
        self.put(g / 'OddArm.exe', pe(size=2 * MIB, machine=0xaa64))
        self.put(g / 'sub' / 'real.exe', pe(arch=32, size=2 * MIB))
        x = self.scan()['games'][0]
        self.assertEqual((x['exe'], x['arch'], x['problem']), ('sub/real.exe', 32, 0))
        (g / 'sub' / 'real.exe').unlink()
        x = self.scan()['games'][0]
        self.assertEqual((x['exe'], x['problem']), ('', NO_EXE))

    def test_anticheat_import_marks_unsupported(self):
        g = self.usb(0) / 'Arena'
        self.put(g / 'Arena.exe', pe(size=4 * MIB, imports=('kernel32.dll', 'EasyAntiCheat_x64.dll')))
        x = self.scan()['games'][0]
        self.assertEqual(x['problem'], UNSUPPORTED)

    # 9
    def test_rank_prefers_name_like_folder_and_shallow(self):
        g = self.usb(0) / 'Moon Lander'
        self.put(g / 'other.exe', pe(size=2 * MIB))
        self.put(g / 'MoonLander.exe', pe(size=2 * MIB))
        self.assertEqual(self.scan()['games'][0]['exe'], 'MoonLander.exe')
        g2 = self.usb(1) / 'Deep'
        self.put(g2 / 'a' / 'tool1.exe', pe(size=2 * MIB))
        self.put(g2 / 'zz.exe', pe(size=2 * MIB))
        self.assertEqual(self.by_name(self.scan())['Deep']['exe'], 'zz.exe')
        g3 = self.usb(2) / 'Size'
        self.put(g3 / 'a.exe', pe(size=2 * MIB))
        self.put(g3 / 'b.exe', pe(size=3 * MIB))   # same score (floor(log2(2)) == floor(log2(3))), larger wins
        self.assertEqual(self.by_name(self.scan())['Size']['exe'], 'b.exe')

    # 10
    def test_depth_and_entry_limits(self):
        g = self.usb(0) / 'Nest'
        deep6 = g.joinpath(*['d%d' % i for i in range(6)])
        deep7 = deep6 / 'd6'
        self.put(deep7 / 'deep.exe', pe(size=8 * MIB))
        self.put(deep6 / 'six.exe', pe(size=2 * MIB))
        x = self.scan()['games'][0]
        self.assertEqual(x['exe'], '/'.join('d%d' % i for i in range(6)) + '/six.exe')
        self.assertEqual(x['complete'], 0)
        many = self.usb(1) / 'Many' / 'data'
        many.mkdir(parents=True)
        for i in range(50001):
            (many / ('f%05d' % i)).write_bytes(b'')
        self.put(self.usb(1) / 'Many' / 'Many.exe', pe(size=2 * MIB))
        s = self.scan()
        n = self.by_name(s)
        self.assertEqual(n['Many']['complete'], 0)
        self.assertGreaterEqual(s['stats']['limit_entries'], 1)
        self.assertTrue(any(r == 5 for r, _ in self.diags))

    # 11
    def test_games_limit(self):
        g = self.usb(0)
        for i in range(513):
            (g / ('G%03d' % i)).mkdir()
        s = self.scan()
        self.assertEqual((len(s['games']), s['stats']['limit_games']), (512, 1))
        self.assertIn((4, 1), self.diags)
        self.assertEqual(len({x['id'] for x in s['games']}), 512)

    # 12
    def test_symlinks_skipped(self):
        g = self.usb(0)
        real = self.w / 'elsewhere'
        self.put(real / 'Hidden.exe', pe(size=2 * MIB))
        os.symlink(real, g / 'Linked')
        self.put(g / 'Plain' / 'Plain.exe', pe(size=2 * MIB))
        os.symlink(real / 'Hidden.exe', g / 'Plain' / 'zzz.exe')
        s = self.scan()
        self.assertEqual([(x['name'], x['exe']) for x in s['games']], [('Plain', 'Plain.exe')])
        self.assertEqual(s['stats']['symlinks'], 1)
        out, _ = self.run_h('walk', g / 'Plain')
        self.assertEqual([f['path'] for f in out[0]['files']], ['Plain.exe'])

    # 13
    def test_id_stable_across_slot_and_rescan(self):
        self.put(self.usb(0) / 'Foo' / 'Foo.exe', pe(size=2 * MIB))
        first = self.scan()['games'][0]
        again = self.scan()['games'][0]
        os.rename(self.w / 'mnt' / 'usb0', self.w / 'mnt' / 'usb3')
        moved = self.scan()['games'][0]
        self.assertEqual(first['id'], again['id'])
        self.assertEqual((moved['id'], moved['target']), (first['id'], 19))
        self.assertTrue((self.w / 'priv' / 'local-ids.bin').exists())
        self.assertEqual(oct((self.w / 'priv' / 'local-ids.bin').stat().st_mode & 0o777), '0o600')

    # 13b (docs/EXTENDED_STORAGE.md): <mount>/Games of extended storage (/mnt/ext0, /mnt/ext1 M.2) is scanned like a
    # USB drive's (root kind 1, one key space): a game moved from USB to the M.2 keeps its number.
    def test_extended_storage_games_folder_scanned_and_id_kept(self):
        self.put(self.usb(0) / 'Foo' / 'Foo.exe', pe(size=2 * MIB))
        first = self.scan()['games'][0]
        (self.w / 'mnt' / 'ext1').mkdir(parents=True)
        os.rename(self.w / 'mnt' / 'usb0' / 'Games', self.w / 'mnt' / 'ext1' / 'Games')
        self.put(self.w / 'mnt' / 'ext0' / 'games' / 'Bar' / 'Bar.exe', pe(size=2 * MIB))
        s = self.scan()
        n = self.by_name(s)
        self.assertEqual((n['Foo']['id'], n['Foo']['target'], n['Foo']['root']), (first['id'], 33, 1))
        self.assertEqual((n['Bar']['target'], n['Bar']['root']), (32, 1))

    # 14
    def test_id_case_fold(self):
        self.put(self.usb(0) / 'Foo' / 'Foo.exe', pe(size=2 * MIB))
        a = self.scan()['games'][0]['id']
        os.rename(self.usb(0) / 'Foo', self.usb(0) / 'FOO')
        b = self.scan()['games'][0]['id']
        self.assertEqual(a, b)
        self.put(self.usb(1) / 'foo' / 'foo.exe', pe(size=2 * MIB))
        s = self.scan()
        self.assertEqual((len(s['games']), s['stats']['duplicates'], s['games'][0]['target']), (1, 1, 16))
        self.assertIn((6, 1), self.diags)

    # 15
    def test_id_collision_probe(self):
        for n in ('A', 'B', 'C'):
            self.put(self.usb(0) / n / (n + '.exe'), pe(size=2 * MIB))
        s = self.scan('collide')
        ids = {x['name']: x['id'] for x in s['games']}
        self.assertEqual(len(set(ids.values())), 3)
        self.assertEqual(s['stats']['collisions'], 2)
        again = self.scan()   # real hash now: the registry keeps the probed numbers
        self.assertEqual({x['name']: x['id'] for x in again['games']}, ids)
        self.assertIn(LOCAL + 7, ids.values())

    # 16
    def test_registry_corrupt_and_full(self):
        self.put(self.usb(0) / 'Foo' / 'Foo.exe', pe(size=2 * MIB))
        good = self.scan()['games'][0]['id']
        (self.w / 'priv' / 'local-ids.bin').write_bytes(b'LCID\x01\0\0\0\xff\xff\xff\xff')
        s = self.scan()
        self.assertEqual((s['corrupt'], s['games'][0]['id']), (1, good))   # same numbers without collisions
        self.assertTrue((self.w / 'priv' / 'local-ids.bin.bad').exists())
        self.assertTrue(any(r == 7 for r, _ in self.diags))
        self.assertEqual(self.scan()['corrupt'], 0)   # rewritten fresh, .bad kept
        keys = ['usb/k%d' % i for i in range(4096)]
        out, _ = self.run_h('assign', self.w / 'priv', *keys)
        self.assertEqual(out[0]['count'], 4096)
        self.put(self.usb(0) / 'Bar' / 'Bar.exe', pe(size=2 * MIB))
        s = self.scan()   # Foo keeps its number, Bar does not fit
        self.assertEqual(([x['name'] for x in s['games']], s['stats']['full']), (['Foo'], 1))
        self.assertIn((9, 1), self.diags)

    def test_registry_assign_and_reload(self):
        out, _ = self.run_h('assign', self.w / 'priv', 'usb/One', 'usb/ONE', 'data/One')
        nums = out[0]['numbers']
        self.assertEqual([n[0] for n in nums], [0, 0, 0])
        self.assertEqual(nums[0][1], nums[1][1])
        self.assertNotEqual(nums[0][1], nums[2][1])
        out2, _ = self.run_h('assign', self.w / 'priv', 'collide', 'data/One', 'usb/one')
        self.assertEqual([n[1] for n in out2[0]['numbers']], [nums[2][1], nums[0][1]])
        out3, _ = self.run_h('assign', '-', 'usb/' + 'x' * 800)
        self.assertEqual(out3[0]['numbers'][0][0], -1)

    def test_registry_numbers_read_only_for_the_data_cleanup(self):
        # docs/GAME_DATA_CLEANUP.md: every number of local-ids.bin, nothing renamed or written; damaged/too many: an error
        out, _ = self.run_h('assign', self.w / 'priv', 'usb/One', 'data/Two', 'usb/Three')
        nums = sorted(n[1] for n in out[0]['numbers'])
        r, _ = self.run_h('numbers', self.w / 'priv', 16)
        self.assertEqual((r[0]['rc'], sorted(r[0]['numbers'])), (0, nums))
        r, _ = self.run_h('numbers', self.w / 'priv', 2)
        self.assertEqual((r[0]['rc'], r[0]['errno']), (-1, errno.ENOSPC))
        before = sorted(p.name for p in (self.w / 'priv').iterdir())
        (self.w / 'priv' / 'local-ids.bin').write_bytes(b'LCID\x01\0\0\0\xff\xff\xff\xff')
        r, _ = self.run_h('numbers', self.w / 'priv', 16)
        self.assertEqual((r[0]['rc'], r[0]['errno']), (-1, errno.EBADMSG))
        self.assertFalse((self.w / 'priv' / 'local-ids.bin.bad').exists())    # never renamed here
        self.assertEqual(sorted(p.name for p in (self.w / 'priv').iterdir()), before)
        (self.w / 'priv' / 'local-ids.bin').unlink()
        r, _ = self.run_h('numbers', self.w / 'priv', 16)
        self.assertEqual((r[0]['rc'], r[0]['numbers']), (1, []))

    # 17
    def test_usb_removed_mid_scan(self):
        g = self.usb(0)
        self.put(g / 'Keep' / 'Keep.exe', pe(size=2 * MIB))
        self.put(g / 'Gone' / 'Gone.exe', pe(size=2 * MIB))
        s = self.scan('remove=%s' % (g / 'Gone'))
        self.assertEqual([x['name'] for x in s['games']], ['Keep'])

    def test_readdir_error_mid_walk_is_not_a_complete_listing(self):
        # Review: a read error of the listing (drive pulled during the walk) must not publish a partial size marked complete
        # or a "no program" verdict; the folder fails this scan, the next folder is scanned normally.
        g = self.usb(0)
        self.put(g / 'Alpha' / 'Alpha.exe', pe(size=2 * MIB))
        self.put(g / 'Alpha' / 'data' / 'level.pak', b'P' * 1000)
        self.put(g / 'Beta' / 'Beta.exe', pe(size=2 * MIB))
        s = self.scan('readdirfail=3')
        self.assertEqual([(x['name'], x['complete'], x['problem']) for x in s['games']], [('Beta', 1, 0)])

    # 18
    def test_names_cleaned(self):
        out, _ = self.run_h('clean', '  A\x01B\tC  ')
        self.assertEqual(out[0]['name'], 'A B C')
        r = subprocess.run([str(self.harness), 'clean', b'Ok\xffX'], capture_output=True, env=ENV)
        self.assertEqual(json.loads(r.stdout)['name'], 'Ok?X')
        out, _ = self.run_h('clean', 'ż' * 200)
        self.assertLessEqual(out[0]['len'], 256)
        self.assertEqual(out[0]['len'] % 2, 0)   # cut at a character boundary
        long = 'Ł' * 255   # 255 UTF-16 units, 510 bytes
        self.put(self.usb(0) / long / 'g.exe', pe(size=2 * MIB))
        x = self.scan()['games'][0]
        self.assertTrue(long.startswith(x['name']))
        self.assertLessEqual(len(x['name'].encode()), 256)

    # 19
    def snapshot(self, root):
        result = {}
        for p in sorted(root.rglob('*')):
            st = p.lstat()
            result[str(p.relative_to(root))] = (st.st_mtime_ns, st.st_size,
                                                hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else None)
        return result

    def test_no_writes_in_game_folder(self):
        g = self.usb(0)
        self.put(g / 'Foo' / 'Foo.exe', pe(size=2 * MIB))
        self.put(g / 'Foo' / 'data' / 'pak.bin', b'x' * 1000)
        before = self.snapshot(g)
        self.scan(times=2)
        out, _ = self.run_h('walk', g / 'Foo')
        self.assertEqual(sorted(f['path'] for f in out[0]['files']), ['Foo.exe', 'data/pak.bin'])
        self.assertEqual(self.snapshot(g), before)

    # 20
    def test_memory_returns_to_zero(self):
        for i in range(20):
            self.put(self.usb(i % 8) / ('G%d' % i) / 'g.exe', pe(size=2 * MIB))
        for s in self.scan(times=3):
            self.assertEqual(s['memory'], 0)
            self.assertEqual(len(s['games']), 20)

    # 21
    def test_diagnostics_have_no_names(self):
        self.put(self.usb(0) / 'SecretTitle' / 'SecretTitle.exe', pe(size=2 * MIB))
        self.put(self.usb(1) / 'Other' / 'notes.txt', b'x')
        (self.w / 'mnt' / 'usb2').mkdir()   # drive without Games
        self.scan()
        self.assertNotIn('Secret', self.last_stderr)
        self.assertNotIn(str(self.w), self.last_stderr)
        for line in self.last_stderr.splitlines():
            if line.startswith('{"diag"'):
                self.assertEqual(sorted(json.loads(line)), ['diag', 'error', 'result'])
        self.assertIn((3, 2), self.diags)   # usb2 without Games: ENOENT


if __name__ == '__main__':
    unittest.main()
