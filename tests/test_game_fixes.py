"""Per-game fixes from Proton's community knowledge as data (PEERS C40): scripts/game_fixes_gen.py (table checks, extraction
of umu-protonfixes-shaped fix files with ast, the generated header), src/game_fixes.c (lookup by store and id, env lines inside
the title's families and graphics, DLL load orders, words, registry values; the order profile > recipe > table; limits).
The C harness runs under ASan + UBSan; the managed memory counter must return to zero."""
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SOURCES = ['tests/game_fixes_harness.c', 'src/game_fixes.c', 'src/runtime_prospero.c', 'src/app_paths.c', 'src/memory_budget.c']
spec = importlib.util.spec_from_file_location('game_fixes_gen', ROOT / 'scripts/game_fixes_gen.py')
gen = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gen)
HEAD = '\t'.join(gen.COLUMNS)


def table(*rows):
    return '# test\n' + HEAD + '\n' + ''.join('\t'.join(r) + '\n' for r in rows)


class GeneratorTests(unittest.TestCase):
    def test_checked_in_header_matches_table(self):
        """make test ratchet: src/game_fixes_data.h is what the table renders."""
        out = subprocess.run([sys.executable, str(ROOT / 'scripts/game_fixes_gen.py'), '--check'], capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr)

    def test_limits_agree_with_c_header(self):
        h = (ROOT / 'src/game_fixes.h').read_text()
        for name, value in [('PER_GAME', gen.PER_GAME_MAX), ('ENV_PER_GAME', gen.ENV_PER_GAME), ('ARGS_MAX', gen.ARGS_MAX),
                            ('DLL_MAX', gen.DLL_MAX), ('EPIC_NAME', gen.EPIC_NAME_MAX)]:
            self.assertRegex(h, rf'#define GAME_FIXES_{name} {value}u\b')
        kinds = dict(re.findall(r'GAME_FIX_([A-Z_]+)=(\d)', h))
        self.assertEqual({k.lower(): int(v) for k, v in kinds.items()}, gen.KINDS)
        ids = dict(re.findall(r'PROVIDER_([A-Z]+)=(\d)', (ROOT / 'src/game_id.h').read_text()))
        self.assertEqual({k: int(ids[k.upper()]) for k in gen.STORES}, gen.STORES)

    def test_rows_rendered_as_the_runtime_takes_them(self):
        text = table(('steam', '440', 'reg', 'HKCU\\Software\\Wine', 'Version', 'REG_SZ:win7', 's'),
                     ('steam', '440', 'reg', 'HKLM\\Software\\A "B"', 'v', 'REG_SZ:C:\\x "y"', 's'),
                     ('steam', '440', 'reg', 'HKCR\\nxl', '', '', 's'),
                     ('steam', '440', 'reg', 'HKLM\\Software\\A', 'n', 'REG_DWORD:0x300', 's'),
                     ('steam', '440', 'reg', 'HKLM\\Software\\A', 'b', 'REG_BINARY:2F746d', 's'),
                     ('steam', '440', 'dll', '*dsound', '', 'b', 's'), ('steam', '440', 'args', '', '', '+set a 1', 's'),
                     ('steam', '440', 'env', 'MESA_EXTENSION_MAX_YEAR', '', '2003', 's'),
                     ('gog', '1207658752', 'dll', 'winmm', '', 'n,b', 's'), ('epic', 'Fortnite', 'dll', 'dcomp', '', '', 's'))
        h = gen.render(text)
        self.assertIn('{4,"Software\\\\\\\\Wine","Version","\\"win7\\""}', h)
        self.assertIn('{5,"Software\\\\\\\\A \\"B\\"","v","\\"C:\\\\\\\\x \\\\\\"y\\\\\\"\\""}', h)
        self.assertIn('{5,"Software\\\\\\\\Classes\\\\\\\\nxl","",""}', h)
        self.assertIn('"dword:00000300"', h)
        self.assertIn('"hex:2f,74,6d"', h)
        self.assertIn('{0,440u,NULL,0u,8u},\n    {1,0u,"Fortnite",8u,1u},\n    {2,1207658752u,NULL,9u,1u},', h)
        self.assertIn('    {2,"dcomp","",""},\n    {2,"winmm","","n,b"},', h)   # rows follow the sorted index
        self.assertIn('BSD-2-Clause', h)
        self.assertIn('Chris Simons', h)
        self.assertIn('do not edit', h)

    def test_refused_rows(self):
        """Rows our runtime cannot take are refused by --check, not dropped."""
        bad = [
            ('steam', '0', 'args', '', '', '-a', 's'), ('steam', '268435456', 'args', '', '', '-a', 's'),
            ('gog', '4294967296', 'args', '', '', '-a', 's'), ('epic', 'a b', 'args', '', '', '-a', 's'),
            ('gog', '1207658752', 'args', '', '', '-a', 's'),                # GOG's line: the FileTask's and the player's words
            ('origin', '1', 'args', '', '', '-a', 's'),
            ('steam', '1', 'env', 'WINE_HEAP_DELAY_FREE', '', '1', 's'),     # outside the title's families
            ('steam', '1', 'env', 'LC_ALL', '', 'pl_PL.UTF-8', 's'),          # the player's game language decides
            ('steam', '1', 'env', 'PW_CHILDREN', '', '1', 's'),               # the app's own line (child_processes)
            ('steam', '1', 'env', 'PW_GAME_FIXES', '', '0', 's'), ('steam', '1', 'env', 'PW_MEDIA_GE', '', '1', 's'),
            ('steam', '1', 'env', 'DXVK_CONFIG', '', 'a=1', 's'),             # the app's DXVK budget line
            ('steam', '1', 'env', 'PW_X', '', 'a b', 's'),
            ('steam', '1', 'dll', 'd3d9', '', 'n', 's'), ('steam', '1', 'dll', 'xinput1_3', '', 'n,b', 's'),
            ('steam', '1', 'dll', 'opengl32', '', 'b', 's'), ('steam', '1', 'dll', 'a;b', '', 'b', 's'),
            ('steam', '1', 'dll', 'winmm', '', 'd', 's'), ('steam', '1', 'dll', 'vulkan-1', '', 'n,b', 's'),
            ('steam', '1', 'args', '', '', ' -a', 's'), ('steam', '1', 'args', '', '', '-a "b"', 's'),
            ('steam', '1', 'args', '', '', '-a  -b', 's'),
            ('steam', '1', 'reg', 'HKU\\x', '', '', 's'), ('steam', '1', 'reg', 'HKLM\\System\\MountedDevices', 'a', 'REG_SZ:1', 's'),
            ('steam', '1', 'reg', 'HKLM\\System\\CurrentControlSet\\Services\\winebus', 'Enable SDL', 'REG_DWORD:1', 's'),
            ('steam', '1', 'reg', 'HKLM\\A', 'a=b', 'REG_SZ:1', 's'), ('steam', '1', 'reg', 'HKLM\\A', 'a', 'REG_EXPAND_SZ:1', 's'),
            ('steam', '1', 'reg', 'HKLM\\A', 'a', 'REG_DWORD:4294967296', 's'), ('steam', '1', 'reg', 'HKLM\\A', 'a', 'REG_BINARY:abc', 's'),
            ('steam', '1', 'reg', 'HKLM\\A[1]', 'a', 'REG_SZ:1', 's'), ('steam', '1', 'reg', 'HKLM\\A', 'a', 'REG_SZ:\u017c', 's'),
            ('steam', '1', 'bogus', '', '', '', 's'),
        ]
        for row in bad:
            with self.subTest(row=row):
                with self.assertRaises(gen.TableError):
                    gen.render(table(row))
        with self.assertRaises(gen.TableError):
            gen.render('# no header\nsteam\t1\targs\t\t\t-a\ts\n')
        with self.assertRaises(gen.TableError):
            gen.render(table(('steam', '1', 'args', '', '', '-a')))   # six columns

    def test_runtime_23_switches_as_hand_rows(self):
        """The .23 switches meant per game may be table rows (the night plan's per-game path, GAME_PROFILES 2g)."""
        for name, value in (('PW_REAL_NETTABLES', '1'), ('PW_SAFE_SUSPEND', '1'), ('PW_SMALL_SECTIONS', '1'),
                            ('PW_THREAD_PRIORITY_CEILING', '767'), ('PW_XINPUT_HID', '1'), ('RADV_PS5_X', '0')):
            gen.render(table(('steam', '646570', 'env', name, '', value, 'manual: x')))
        self.assertIn('{1,"PW_REAL_NETTABLES","","1"}', (ROOT / 'src/game_fixes_data.h').read_text())

    def test_per_game_limits(self):
        many = [('steam', '7', 'args', '', '', f'-a{i}', 's') for i in range(gen.PER_GAME_MAX + 1)]
        with self.assertRaisesRegex(gen.TableError, 'rows'):
            gen.render(table(*many))
        gen.render(table(*many[:gen.PER_GAME_MAX]))
        envs = [('steam', '7', 'env', f'PW_A{i}', '', '1', 's') for i in range(gen.ENV_PER_GAME + 1)]
        with self.assertRaisesRegex(gen.TableError, 'env'):
            gen.render(table(*envs))
        with self.assertRaisesRegex(gen.TableError, 'env'):
            gen.render(table(('steam', '7', 'env', 'PW_A', '', '1', 's'), ('steam', '7', 'env', 'PW_A', '', '2', 's')))
        words = 'x' * (gen.ARGS_MAX + 1)
        with self.assertRaisesRegex(gen.TableError, 'arguments'):
            gen.render(table(('steam', '7', 'args', '', '', words, 's')))
        gen.render(table(('steam', '7', 'args', '', '', words[:gen.ARGS_MAX], 's')))
        with self.assertRaisesRegex(gen.TableError, 'twice'):
            gen.render(table(('steam', '7', 'dll', 'winmm', '', 'n', 's'), ('steam', '7', 'dll', '*winmm', '', 'b', 's')))
        dlls = [('steam', '7', 'dll', f'longdllname{i:02d}', '', 'n,b', 's') for i in range(12)]
        with self.assertRaisesRegex(gen.TableError, 'DLL overrides longer'):
            gen.render(table(*dlls))
        with self.assertRaisesRegex(gen.TableError, 'twice'):
            gen.render(table(('steam', '7', 'reg', 'HKCU\\A', 'v', 'REG_SZ:1', 's'), ('steam', '7', 'reg', 'HKEY_CURRENT_USER\\a', 'V', 'REG_SZ:2', 's')))

    def test_check_detects_a_stale_header(self):
        with tempfile.TemporaryDirectory() as d:
            t, h = Path(d) / 't.tsv', Path(d) / 'h.h'
            t.write_text(table(('steam', '1', 'args', '', '', '-a', 's')))
            run = lambda *a: subprocess.run([sys.executable, str(ROOT / 'scripts/game_fixes_gen.py'), '--table', str(t), '--header', str(h), *a],
                                            capture_output=True, text=True)
            self.assertEqual(run('--check').returncode, 1)
            self.assertEqual(run().returncode, 0)
            self.assertEqual(run('--check').returncode, 0)
            t.write_text(table(('steam', '1', 'args', '', '', '-b', 's')))
            self.assertEqual(run('--check').returncode, 1)
            t.write_text(table(('steam', '1', 'env', 'WINEDEBUG', '', '1', 's')))
            out = run()
            self.assertEqual(out.returncode, 1)
            self.assertIn('line 3', out.stderr)


class ExtractTests(unittest.TestCase):
    """The extraction from a protonfixes-shaped tree (ast only: a fix file that would raise when run is still read)."""

    FILES = {
        'gamefixes-steam/__init__.py': '',
        'gamefixes-steam/default.py': 'from protonfixes import util\ndef main():\n    util.set_environment("PW_ALL", "1")\n',
        'gamefixes-steam/100.py': '''
            """Game"""
            from protonfixes import util
            raise SystemExit("never executed")
            def main() -> None:
                """doc"""
                util.protontricks('d3dcompiler_47')
                util.protontricks('winxp')
                util.protontricks('sound=alsa')
                util.set_environment('PROTON_OLD_GL_STRING', '1')
                util.set_environment('PULSE_LATENCY_MSEC', '60')
                util.set_environment('WINE_HEAP_DELAY_FREE', '1')
                util.set_environment('DXVK_ASYNC', '1')
                util.set_environment('LC_ALL', 'C.UTF-8')
                util.winedll_override('ddraw', util.OverrideOrder.NATIVE_BUILTIN)
                util.winedll_override('d3d9', util.OverrideOrder.NATIVE)
                util.winedll_override('libGLESv2', util.OverrideOrder.DISABLED)
                util.append_argument('-dx11')
                util.regedit_add('HKLM\\\\Software\\\\X', 'Lang', 'REG_DWORD', '1')
                util.regedit_add('HKLM\\\\System\\\\CurrentControlSet\\\\Services\\\\winebus', 'DisableHidraw', 'REG_DWORD', '1')
                util.disable_esync()
                util.set_cpu_topology_limit(4)
                if util.get_game_install_path():
                    util.append_argument('-cond')
                util.append_argument('-after-condition')
            ''',
        'gamefixes-steam/200.py': '''
            from protonfixes import util
            def main():
                util.replace_command('Launcher.exe', 'Game.exe')
                util.append_argument('-nolauncher')
            ''',
        'gamefixes-steam/300.py': '''
            from protonfixes import util
            def main():
                util.create_dosbox_conf('x.conf', {})
                util.append_argument('-conf x.conf')
            ''',
        'gamefixes-steam/400.py': '''
            from protonfixes import util
            def main_with_id(game_id):
                util.append_argument('-x')
            ''',
        'gamefixes-steam/500.py': '''
            from protonfixes import util
            def main():
                width = 1280
                util.regedit_add('HKCU\\\\Software\\\\G', 'W', 'REG_DWORD', hex(width))
                util.regedit_add('HKCU\\\\Software\\\\G', 'Full', 'REG_DWORD', '1')
            ''',
        'gamefixes-gog/umu-1207658752.py': 'from protonfixes import util\ndef main():\n    util.winedll_override("winmm", util.OverrideOrder.NATIVE_BUILTIN)\n',
        'gamefixes-gog/umu-100.py': 'from protonfixes import util\ndef main():\n    util.append_argument("-g")\n',
        'gamefixes-egs/umu-0123456789abcdef0123456789abcdef.py': 'from protonfixes import util\ndef main():\n    util.append_argument("-e")\n',
        'gamefixes-egs/umu-100.py': 'from protonfixes import util\ndef main():\n    util.append_argument("-s")\n',
        'gamefixes-umu/umu-x.py': 'from protonfixes import util\ndef main():\n    util.append_argument("-u")\n',
    }

    def test_extract_translates_only_what_maps(self):
        with tempfile.TemporaryDirectory() as d:
            clone = Path(d) / 'pf'
            for rel, text in self.FILES.items():
                p = clone / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(textwrap.dedent(text))
            (clone / 'gamefixes-steam/101.py').symlink_to('100.py')
            out = Path(d) / 't.tsv'
            out.write_text(table(('steam', '646570', 'env', 'PW_REAL_NETTABLES', '', '1', 'manual: hand row'),
                                 ('steam', '9', 'args', '', '', '-gone', 'gamefixes-steam/9.py')))   # an old extracted row goes
            r = subprocess.run([sys.executable, '-I', str(ROOT / 'scripts/game_fixes_gen.py'), 'extract', str(clone), '--commit', 'abc',
                                '--out', str(out)], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            text = out.read_text()
            rows = [l.split('\t') for l in text.splitlines() if l and not l.startswith('#')][1:]
            got = [(r[0], r[1], r[2], r[3], r[4], r[5]) for r in rows]
            game100 = [('steam', '100', 'reg', 'HKCU\\Software\\Wine', 'Version', 'REG_SZ:winxp'),
                       ('steam', '100', 'env', 'MESA_EXTENSION_MAX_YEAR', '', '2003'),
                       ('steam', '100', 'env', 'DXVK_ASYNC', '', '1'),
                       ('steam', '100', 'dll', 'ddraw', '', 'n,b'), ('steam', '100', 'dll', 'libglesv2', '', ''),
                       ('steam', '100', 'args', '', '', '-dx11'), ('steam', '100', 'reg', 'HKLM\\Software\\X', 'Lang', 'REG_DWORD:1')]
            self.assertEqual(got, game100 + [(s, '101', *rest) for s, _, *rest in game100] +
                             [('steam', '646570', 'env', 'PW_REAL_NETTABLES', '', '1'),
                              ('epic', '0123456789abcdef0123456789abcdef', 'args', '', '', '-e'),
                              ('gog', '1207658752', 'dll', 'winmm', '', 'n,b')])
            self.assertIn('# Hand rows (source "manual..."): 1', text)
            self.assertIn('gamefixes-steam/101.py -> gamefixes-steam/100.py', text)
            skipped = dict(re.findall(r'(\w+) (\d+)', re.search(r'^# Skipped calls: (.*)$', text, re.M).group(1)))
            for key, n in {'winetricks_verb': 2, 'winetricks_setting': 2, 'env_linux_only': 2, 'env_proton_or_wine': 2,
                           'env_locale': 2, 'dll_reserved': 2, 'registry_linux_pad': 2, 'proton_switch': 2, 'cpu_topology': 2,
                           'conditional': 2 * 2 + 0, 'args_with_start_file_replacement': 1, 'start_file_replacement': 1,
                           'args_with_host_step': 1, 'host_step': 1, 'per_id_code': 1, 'registry_computed': 2}.items():
                self.assertEqual(int(skipped.get(key, 0)), n, key)
            self.assertIn('gog_keyed_by_steam_id 1', text)
            self.assertIn('epic_keyed_by_steam_id 1', text)
            self.assertIn('other_store 1', text)
            self.assertIn('store_defaults 1', text)
            self.assertIn('umu-protonfixes', text)
            self.assertIn('abc', text)
            gen.render(text)   # what extract writes, --check takes


class LookupApplyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / 'game-fixes'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-DGAME_FIXES_TEST', '-DAPP_PATHS_TEST', '-DRUNTIME_PROSPERO_TEST',
                        '-I', str(ROOT / 'src'), *[str(ROOT / s) for s in SOURCES], '-o', str(cls.bin)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_scenario(self, name, work=False):
        folder = Path(tempfile.mkdtemp(dir=self.tmp.name)) if work else None
        try:
            out = subprocess.run([str(self.bin), name, *([str(folder)] if folder else [])], capture_output=True, text=True, env=ENV, timeout=120)
            self.assertEqual(out.returncode, 0, out.stderr)
            result = json.loads(out.stdout.strip().splitlines()[-1])
            self.assertTrue(result['ok'], f"{result['failed']} (line {result['line']})")
            self.assertEqual(result['managed_end'], 0)
        finally:
            if folder:
                shutil.rmtree(folder, ignore_errors=True)

    def test_generated_table_sorted_within_limits_and_valid(self):
        """Every row of src/game_fixes_data.h is one the runtime takes; the index is sorted and every game is found."""
        self.run_scenario('table')

    def test_lookup_by_store_and_id(self):
        """Steam app id, GOG product id, Epic appName (exact); bad keys and local games find nothing; an index over the limit is refused."""
        self.run_scenario('lookup')

    def test_env_lines_order_graphics_and_reserve(self):
        """Profile line wins; recipe DXVK options win; only the graphics a line acts on; reserved lines kept; refused lines never written."""
        self.run_scenario('env')

    def test_dll_overrides_native_presence_and_player_ddraw(self):
        self.run_scenario('dll')

    def test_words_order_limits_and_player_choice(self):
        self.run_scenario('args')

    def test_profile_render_keeps_graphics_table_first_and_ddraw_last(self):
        self.run_scenario('render')

    def test_registry_rows_in_prefix_hives_recipe_wins(self):
        self.run_scenario('prefix', work=True)

    def test_no_names_or_ids_in_diagnostics(self):
        """The module neither logs nor emits diagnostics: the caller reports GAME_FIXES_* bits only."""
        text = (ROOT / 'src/game_fixes.c').read_text()
        for word in ('diag_emit', 'printf(', 'fprintf', 'diagnostics.h', 'log_'):
            self.assertNotIn(word, text.replace('snprintf(', ''))


if __name__ == '__main__':
    unittest.main()
