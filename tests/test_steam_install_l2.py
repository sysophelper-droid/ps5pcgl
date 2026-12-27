"""Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): Steam install correctness on the host.

Per-install options (".ps5steam/options.bin": DLC turned off, steamapps path), one folder spelling per install, removal
plans that never delete a path another depot lists, the steamapps\\common link in the prefix and the Windows paths of the
.profile, Steam Cloud save folders before a launch and manifests larger than 16 MB. The C harness
(tests/steam_install_l2_harness.c) runs the production modules under ASan/UBSan; the managed memory counter must return
to 0. The end-to-end DLC on/off through the download queue is in tests/test_download_manager.py (test_l2_*)."""
import errno
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from tests.test_steam_manifest import b, mapping, metadata, sections, zipped  # noqa: E402

ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SOURCES = ['install_store.c', 'storage_targets.c', 'i18n.c', 'i18n_plural.c', 'memory_budget.c', 'runtime_prospero.c', 'app_paths.c',
           'steam_cloud.c', 'steam_wire.c', 'steam_inflate.c', 'steam_manifest.c', 'steam_crypto.c']
COMMON = 'drive_c/Program Files (x86)/Steam/steamapps/common'
WIN_COMMON = 'C:\\Program Files (x86)\\Steam\\steamapps\\common'
STEAMID = 76561198000000001
RUNTIME_E_INSTALL_DIR, RUNTIME_E_EXECUTABLE = 4, 5


class SteamInstallL2Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / 'l2'
        shim = ROOT / 'steam_online/tests'
        obj = Path(cls.tmp.name) / 'runtime.o'
        subprocess.run(['/usr/bin/clang', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-DAPP_PATHS_TEST', '-DRUNTIME_PROSPERO_TEST',
                        '-DSO_INTERPOSE', '-include', shim / 'fs_shim.h', '-I', ROOT / 'src',
                        '-c', ROOT / 'src/runtime_prospero.c', '-o', obj], check=True)
        subprocess.run(['/usr/bin/clang', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-DAPP_PATHS_TEST', '-DRUNTIME_PROSPERO_TEST', '-I', str(ROOT / 'src'),
                        '-I', str(ROOT / '.toolchain/mbedtls-3.6.7/include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(ROOT / 'tests/steam_install_l2_harness.c'), obj, shim / 'fs_shim.c',
                        *[str(ROOT / 'src' / s) for s in SOURCES if s != 'runtime_prospero.c'],
                        str(ROOT / '.toolchain/tls/host/libmbedtls.a'), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(dir=self.tmp.name)).resolve()

    def run_h(self, *args):
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=300)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-6000:])
        self.assertNotIn('runtime error', r.stderr)
        out = json.loads(r.stdout.strip().splitlines()[-1])
        if 'memory' in out:
            self.assertEqual(out['memory'], 0)
        return out

    def names(self, name, lines):
        p = self.dir / name
        p.write_text('\n'.join(lines) + '\n')
        return p

    # ------------------------------------------------------------------ options.bin
    def test_options_round_trip_unique_list_limit_and_damaged_file(self):
        game = self.dir / 'steam-220'
        (game / '.ps5steam').mkdir(parents=True)
        o = self.run_h('options', game)
        self.assertEqual((o['absent'], o['absent_zero']), (0, 1))             # no file: zeroed options, not an error
        self.assertEqual(o['set'], [0, 0, 0, 0])                              # off twice = once; on removes it
        self.assertEqual((o['saved'], o['loaded'], o['same']), (0, 0, 1))
        self.assertEqual((o['filled'], o['over'], o['over_enospc']), (1, -1, 1))   # INSTALL_DLC_OFF_MAX entries, then ENOSPC
        self.assertEqual((o['bad'], o['wrong_save'], o['wrong_einval']), (-1, -1, 1))
        self.assertEqual((o['damaged_rc'], o['damaged_zero']), (0, 1))        # CRC broken: the choices are forgotten, no error
        self.assertEqual((o['removed'], o['gone']), (0, 1))                   # nothing to keep: the file goes

    # ------------------------------------------------------------------ one spelling per folder
    def test_spell_takes_the_first_spelling_of_the_manifest_itself(self):
        t = self.names('t.txt', ['content/b.pak', 'Content/a.pak', 'CONTENT/sub/c.pak', 'D content', 'Other/x.bin'])
        o = self.run_h('spell', t, '-')
        self.assertEqual(o['rc'], 0)
        # case-insensitive order: "content" (folder entry) < "Content/a.pak" < "content/b.pak" < "CONTENT/sub/c.pak"
        self.assertEqual(o['names'], ['content/b.pak', 'content/a.pak', 'content/sub/c.pak', 'content', 'Other/x.bin'])
        self.assertEqual((o['changed'], o['diag']), (2, 2))

    def test_spell_prefers_the_installed_manifest_then_other_depots(self):
        prev = self.names('prev.txt', ['content/Maps/a.map', 'bin/Game.exe'])
        other = self.names('other.txt', ['Shared/Data/x.bin', 'content/maps/z.map'])
        t = self.names('t.txt', ['Content/maps/a.map', 'Content/maps/b.map', 'bin/game.exe', 'shared/data/y.bin', 'New/n.bin'])
        o = self.run_h('spell', t, '-', prev, other)
        self.assertEqual(o['names'], ['content/Maps/a.map', 'content/Maps/b.map', 'bin/Game.exe', 'Shared/Data/y.bin', 'New/n.bin'])
        self.assertEqual(o['changed'], 4)   # a file renamed by case only keeps its installed spelling (no delete after write)

    def test_spell_reuses_folders_already_in_the_game_folder(self):
        game = self.dir / 'steam-220'
        (game / 'Engine' / 'Binaries').mkdir(parents=True)
        t = self.names('t.txt', ['engine/binaries/Win64/game.exe', 'engine/Config/a.ini', 'Other/b.txt'])
        o = self.run_h('spell', t, game)
        self.assertEqual(o['names'], ['Engine/Binaries/Win64/game.exe', 'Engine/Config/a.ini', 'Other/b.txt'])

    def test_spell_leaves_non_ascii_case_variants_and_unique_names_alone(self):
        t = self.names('t.txt', ['Żółw/a.txt', 'żółw/b.txt', 'Data/x', 'Datas/y'])
        o = self.run_h('spell', t, '-')
        self.assertEqual(o['names'], ['Żółw/a.txt', 'żółw/b.txt', 'Data/x', 'Datas/y'])   # only same-length ASCII case variants
        self.assertEqual(o['changed'], 0)

    def test_spell_handles_a_large_manifest_quickly(self):
        lines = ['Content/Paks/d%03d/f%06d.pak' % (i % 300, i) for i in range(60000)] + ['content/paks/d001/extra.pak']
        o = self.run_h('spell', self.names('big.txt', lines), '-')
        self.assertEqual((o['rc'], o['changed']), (0, 1))
        self.assertEqual(o['names'][-1], 'Content/Paks/d001/extra.pak')

    # ------------------------------------------------------------------ removal plans
    def test_removal_keeps_paths_another_depot_lists(self):
        game = self.dir / 'steam-220'
        game.mkdir()
        prev = self.names('prev.txt', ['dlc/content.pak', 'shared/config.ini', 'data/level.bin'])
        other = self.names('other.txt', ['shared/CONFIG.ini', 'data/level.bin', 'game.exe'])
        o = self.run_h('keep', game, prev, other)
        self.assertEqual((o['plan'], o['before'], o['dropped']), (0, 3, 2))
        self.assertEqual(o['removed'], ['dlc/content.pak'])
        self.assertEqual((o['bad'], o['bad_einval']), (-1, 1))

    # ------------------------------------------------------------------ steamapps path
    def test_steam_link_points_the_prefix_at_the_game_folder(self):
        prefix, game, moved = self.dir / 'prefix', self.dir / 'data/games/steam-220', self.dir / 'usb/games/steam-220'
        prefix.mkdir(); game.mkdir(parents=True); moved.mkdir(parents=True)
        o = self.run_h('link', prefix, 'Half-Life 2', game)
        self.assertEqual((o['rc'], o['windows'], o['target']), (0, WIN_COMMON + '\\Half-Life 2', str(game)))
        self.assertEqual(o['common_mode'], 0o777)                     # the runtime title writes there
        self.assertEqual(self.run_h('link', prefix, 'Half-Life 2', game)['rc'], 0)   # again: unchanged
        o = self.run_h('link', prefix, 'Half-Life 2', moved)          # the game moved to USB: the link follows
        self.assertEqual((o['rc'], o['target']), (0, str(moved)))
        (prefix / COMMON / 'Installed By Hand').mkdir()               # a real folder is never replaced
        o = self.run_h('link', prefix, 'Installed By Hand', game)
        self.assertEqual((o['rc'], o['windows']), (1, ''))
        for bad in ['..', '.', 'trailing.', 'trailing ', 'a:b', 'a*b', 'a\\b']:
            with self.subTest(name=bad):
                self.assertEqual(self.run_h('link', prefix, bad, game)['rc'], 1)
        self.assertEqual(self.run_h('link', 'relative', 'X', game)['rc'], -1)

    def test_title_virtual_link_ownership_and_native_reconciliation(self):
        prefix = self.dir / 'prefix'
        common = prefix / COMMON
        common.mkdir(parents=True)
        table = common / '.pw-symlinks'
        foreign = b'Other\t../other\n# preserved\nAlias\t/original\n'
        table.write_bytes(foreign + b'Game\t/stale\nGame\t/duplicate\n')
        for error in (errno.EPERM, errno.ENOTSUP, errno.ENOSYS):
            target = f'/mnt/usb0/games/steam-{error}'
            for _ in range(2):
                out = self.run_h('link', prefix, 'Game', target, error)
                self.assertEqual((out['rc'], out['windows']), (0, WIN_COMMON + '\\Game'))
                self.assertFalse((common / 'Game').is_symlink())
                self.assertEqual(table.read_bytes().replace(f'Game\t{target}\n'.encode(), b''), foreign)
        self.assertEqual(self.run_h('unlink', prefix)['rc'], 0)
        self.assertEqual(table.read_bytes(), foreign)
        table.write_bytes(foreign.rstrip(b'\n'))
        self.assertEqual(self.run_h('link', prefix, 'Game', '/original', errno.EPERM)['rc'], 0)
        self.assertEqual(table.read_bytes(),b'Game\t/original\n'+foreign.rstrip(b'\n'))
        self.assertEqual(self.run_h('unlink', prefix)['rc'], 0)
        self.assertEqual(table.read_bytes(),foreign.rstrip(b'\n'))
        table.write_bytes(foreign + b'Game\t/wrong\n')
        (common / 'Game').symlink_to('/original')
        self.assertEqual(self.run_h('link', prefix, 'Game', '/original')['rc'], 0)
        self.assertEqual(table.read_bytes(), foreign)
        self.assertEqual(os.readlink(common / 'Game'), '/original')
        self.assertEqual(self.run_h('unlink', prefix)['rc'], 0)
        self.assertFalse((common / 'Game').is_symlink())
        table.write_bytes(foreign + b'Game\t/stale\n')
        (common / 'Game').mkdir()
        self.assertEqual(self.run_h('link', prefix, 'Game', '/new', errno.EPERM)['rc'], 1)
        self.assertTrue((common / 'Game').is_dir())
        self.assertEqual(table.read_bytes(), foreign)

    def test_title_table_atomic_limits_and_no_follow(self):
        prefix = self.dir / 'prefix'
        common = prefix / COMMON
        common.mkdir(parents=True)
        table = common / '.pw-symlinks'
        add = b'Game\t/game\n'
        rows = b''.join(f'k{i}\t/t\n'.encode() for i in range(64))
        full = b''.join(f'{i}\t/'.encode()+b'x'*1018+b'\n' for i in range(4))
        for prior in (rows, full, b'x'*4097, b'Game\t/a\0b\n'):
            table.write_bytes(prior)
            self.assertLess(self.run_h('link', prefix, 'Game', '/game', errno.EPERM)['rc'], 0)
            self.assertEqual(table.read_bytes(), prior)
            self.assertFalse((prefix / '.ps5pcgl-steam-link').exists())
        prior = full[:4096-len(add)-1]+b'\n'
        table.write_bytes(prior)
        self.assertEqual(self.run_h('link', prefix, 'Game', '/game', errno.EPERM)['rc'], 0)
        self.assertEqual(table.stat().st_size, 4096)
        prior = rows.split(b'k63\t')[0]+b'Game\t/old\n'
        table.write_bytes(prior)
        # Marker already matches, so failures below are in the table write.
        self.assertEqual(self.run_h('link', prefix, 'Game', '/game', errno.EPERM)['rc'], 0)
        table.write_bytes(prior)
        for step in (1, 2, 3):
            self.assertLess(self.run_h('link', prefix, 'Game', '/game', errno.EPERM, step)['rc'], 0)
            self.assertEqual(table.read_bytes(), prior)
            self.assertFalse((common / '.pw-symlinks.ps5steam-tmp').exists())
        self.assertEqual(self.run_h('link', prefix, 'Game', '/game', errno.EPERM)['rc'], 0)
        good = table.read_bytes()
        self.assertEqual(len(good.splitlines()), 64)
        self.assertIn(add, good)
        for bad in ('/foo\tbar', '/x\nOther\t/escape', '/'+'x'*1023):
            self.assertNotEqual(self.run_h('link', prefix, 'Game', bad, errno.EPERM)['rc'], 0)
        for bad in ('.pw-symlinks', '.pw-symlinks.new', '.pw-symlinks.ps5steam-tmp', 'bad\nname', 'bad\tname'):
            self.assertNotEqual(self.run_h('link', prefix, bad, '/game', errno.EPERM)['rc'], 0)
        self.assertLess(self.run_h('link', prefix, 'Game', '/game', errno.EIO)['rc'], 0)
        self.assertEqual(table.read_bytes(), good)
        table.unlink()
        victim = self.dir / 'victim'
        victim.write_bytes(b'precious')
        for kind in (os.symlink, os.link):
            kind(victim, table)
            self.assertLess(self.run_h('link', prefix, 'Game', '/game', errno.EPERM)['rc'], 0)
            self.assertEqual(victim.read_bytes(), b'precious')
            table.unlink()
        common.rmdir()
        common.symlink_to(self.dir)
        self.assertLess(self.run_h('link', prefix, 'Game', '/game', errno.EPERM)['rc'], 0)
        self.assertLess(self.run_h('unlink', prefix)['rc'], 0)
        self.assertFalse((self.dir / '.pw-symlinks').exists())

    def test_windows_paths_below_the_steam_folder(self):
        o = self.run_h('winpath', WIN_COMMON + '\\Game', 'bin/Win64/game.exe')
        self.assertEqual((o['rc'], o['path']), (0, WIN_COMMON + '\\Game\\bin\\Win64\\game.exe'))
        self.assertEqual(self.run_h('winpath', WIN_COMMON + '\\Game', '-')['path'], WIN_COMMON + '\\Game')
        self.assertEqual(self.run_h('winpath', WIN_COMMON + '\\Game', '../x.exe')['rc'], RUNTIME_E_EXECUTABLE)
        for bad in ['Z:', 'C:\\', 'C:\\a\\', 'C:\\a.\\b', '1:\\a', 'C:/a', 'C:\\a\\b:c']:
            with self.subTest(dir=bad):
                self.assertEqual(self.run_h('winpath', bad, 'x.exe')['rc'], RUNTIME_E_INSTALL_DIR)

    def test_profile_starts_the_game_from_steamapps_when_set(self):
        home = '/data/ps5pcgamelauncher/games/steam-220'
        o = self.run_h('render', home, 'bin/Game.exe', '-', WIN_COMMON + '\\Half-Life 2')
        self.assertEqual(o['rc'], 0)
        self.assertIn('executable = ' + WIN_COMMON + '\\Half-Life 2\\bin\\Game.exe\n', o['text'])
        self.assertIn('working_directory = ' + WIN_COMMON + '\\Half-Life 2\\bin\n', o['text'])
        o = self.run_h('render', home, 'bin/Game.exe', 'data', WIN_COMMON + '\\Half-Life 2')
        self.assertIn('working_directory = ' + WIN_COMMON + '\\Half-Life 2\\data\n', o['text'])
        o = self.run_h('render', home, 'bin/Game.exe', '-', '-')      # off: Z:\<folder> exactly as before
        self.assertIn('executable = Z:\\data\\ps5pcgamelauncher\\games\\steam-220\\bin\\Game.exe\n', o['text'])
        self.assertEqual(self.run_h('render', home, 'bin/Game.exe', '-', 'C:\\bad.\\x')['rc'], RUNTIME_E_INSTALL_DIR)

    # ------------------------------------------------------------------ Steam Cloud folders
    def test_cloud_folders_are_created_before_the_launch(self):
        prefix, game = self.dir / 'prefix', self.dir / 'steam-220'
        (prefix / 'drive_c/users/prospero/Documents').mkdir(parents=True); game.mkdir()
        rules = ['WinMyDocuments|My Games/Test Game/{64BitSteamID}|*.sav', 'WinAppDataLocal|Studio/Game/Saved|*',
                 'gameinstall|saves/slots|*.dat', 'WinMyDocuments|Mac Only|*|mac', 'gameinstall|.ps5steam/x|*']
        o = self.run_h('cloud', prefix, game, STEAMID, *rules)
        self.assertEqual(o['rc'], 0)
        user = prefix / 'drive_c/users/prospero'
        self.assertTrue((user / 'Documents/My Games/Test Game' / str(STEAMID)).is_dir())
        self.assertTrue((user / 'AppData/Local/Studio/Game/Saved').is_dir())
        self.assertTrue((game / 'saves/slots').is_dir())
        self.assertFalse((user / 'Documents/Mac Only').exists())      # another platform's rule
        self.assertFalse((game / '.ps5steam/x').exists())             # our metadata is never a save folder
        self.assertTrue((user / 'AppData/Local/Studio/Game/Saved').stat().st_mode & 0o777 == 0o777)
        self.assertEqual(o['created'], o['diag'])
        self.assertGreaterEqual(o['created'], 9)
        again = self.run_h('cloud', prefix, game, STEAMID, *rules)
        self.assertEqual((again['rc'], again['created']), (0, 0))

    def test_cloud_folders_never_replace_a_file_and_skip_games_without_ufs(self):
        prefix = self.dir / 'prefix'
        (prefix / 'drive_c/users/prospero/Documents').mkdir(parents=True)
        (prefix / 'drive_c/users/prospero/Documents/Blocked').write_text('x')
        o = self.run_h('cloud', prefix, '-', STEAMID, 'WinMyDocuments|Blocked/Saves|*', 'WinMyDocuments|Fine|*', 'gameinstall|saves|*')
        self.assertEqual(o['rc'], 0)
        self.assertTrue((prefix / 'drive_c/users/prospero/Documents/Blocked').is_file())
        self.assertTrue((prefix / 'drive_c/users/prospero/Documents/Fine').is_dir())
        self.assertEqual(self.run_h('cloud', prefix, '-', STEAMID)['created'], 0)           # no "ufs": nothing to create
        self.assertEqual(self.run_h('cloud', self.dir / 'missing', '-', STEAMID, 'WinMyDocuments|A|*')['rc'], -1)
        self.assertEqual(self.run_h('cloud', prefix, '-', 0, 'WinMyDocuments|A|*')['rc'], -1)   # no account: placeholders unknown

    # ------------------------------------------------------------------ very large manifests
    def test_manifest_larger_than_16_mb_parses_within_the_limits(self):
        """Playden: lists > 16 MB failed there. 3 files x 140 000 chunks of 4 KiB (random SHA-1: incompressible), stored ZIP."""
        per, maps = 140000, []
        for f in range(3):
            chunks = [b(1, os.urandom(20)) + bytes([2 * 8 + 5]) + struct.pack('<I', i) + bytes([3 * 8]) + _var(i * 4096) +
                      bytes([4 * 8]) + _var(4096) + bytes([5 * 8]) + _var(4200) for i in range(per)]
            maps.append(mapping(f'Content/Paks/big{f}.pak', per * 4096, chunks))
        payload = b''.join(b(1, m) for m in maps)
        body = zipped(sections(payload, metadata(payload)), stored=True)
        self.assertGreater(len(body), 16 << 20)
        p = self.dir / 'big.zip'; p.write_bytes(body)
        o = self.run_h('manifest', p)
        self.assertEqual((o['rc'], o['files'], o['chunks']), (0, 3, 3 * per))
        self.assertLess(o['peak'], 64 << 20)                          # the model fits the smallest managed budget

def _var(n):
    out = bytearray()
    while n > 127:
        out.append((n & 127) | 128); n >>= 7
    out.append(n)
    return bytes(out)


if __name__ == '__main__':
    unittest.main()
