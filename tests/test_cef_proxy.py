"""CEF switches proxy (PEERS C39 P0): pe_helpers/cef/cef_proxy.c + cef_rule.h -> src/cef_proxy_data.h (x86 and x64), the export
table src/cef_proxy.c writes for a real libcef.dll, the folder sync (install, update, rollback) and the proxy's own switch
logic (compiled for the host with kernel32 stubs). Fake libcef.dll files are built with the pinned LLVM (skipped without it)."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / 'src/cef_proxy_data.h'
FIX = ROOT / 'tests/fixtures/cef_proxy'
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'tests'))
import pe_helpers_build as B  # noqa: E402
import make_cef_pe as C  # noqa: E402

STEM = 'libcef_pcgl_real'
OWN = {'cef_initialize', 'cef_execute_process'}
MARKER_EXPORT = 'PS5PCGL_CEF_PROXY'
CC = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
      '-fno-sanitize-recover=undefined']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'}


def arrays(text):
    out = {}
    for name, body in re.findall(r'static const unsigned char (cef_proxy_\w+_dll)\[\w+\]=\{(.*?)\};', text, re.S):
        out[name] = bytes(int(v) for v in re.findall(r'\d+', body))
    return out


def define(text, name):
    return re.search(rf'#define {name} "?([0-9a-fu]+)"?', text).group(1)


class Pe:
    """Minimal PE reader for the assertions (sections, directories, exports with forwarders)."""

    def __init__(self, data):
        self.d = data
        pe = struct.unpack_from('<I', data, 0x3c)[0]
        assert data[pe:pe + 4] == b'PE\0\0'
        self.machine, self.nsec, _, _, _, self.opt_size, self.chars = struct.unpack_from('<HHIIIHH', data, pe + 4)
        self.opt = pe + 24
        self.magic = struct.unpack_from('<H', data, self.opt)[0]
        self.size_of_image, self.size_of_headers = struct.unpack_from('<II', data, self.opt + 56)
        self.salign, self.falign = struct.unpack_from('<II', data, self.opt + 32)
        dirs = self.opt + (96 if self.magic == 0x10b else 112)
        self.dirs = [struct.unpack_from('<II', data, dirs + 8 * i) for i in range(16)]
        self.secs = []
        for i in range(self.nsec):
            name, vsize, va, rsize, raw = struct.unpack_from('<8sIIII', data, self.opt + self.opt_size + 40 * i)
            chars = struct.unpack_from('<I', data, self.opt + self.opt_size + 40 * i + 36)[0]
            self.secs.append((name.rstrip(b'\0').decode(), vsize, va, rsize, raw, chars))

    def off(self, rva):
        for _, vsize, va, rsize, raw, _ in self.secs:
            if va <= rva < va + max(vsize, rsize):
                return raw + rva - va
        raise AssertionError(hex(rva))

    def section_of(self, rva):
        for name, vsize, va, rsize, _, _ in self.secs:
            if va <= rva < va + max(vsize, rsize):
                return name
        return None

    def cstr(self, rva):
        o = self.off(rva)
        return self.d[o:self.d.index(b'\0', o)].decode()

    def exports(self):
        """(base, {name: index}, [entry]) - entry is ('fwd', text), ('rva', rva) or None."""
        rva, size = self.dirs[0]
        e = self.off(rva)
        base, nf, nn, eat, names, ords = struct.unpack_from('<IIIIII', self.d, e + 16)
        entries = []
        for i in range(nf):
            v = struct.unpack_from('<I', self.d, self.off(eat) + 4 * i)[0]
            entries.append(None if not v else ('fwd', self.cstr(v)) if rva <= v < rva + size else ('rva', v))
        named, order = {}, []
        for i in range(nn):
            n = self.cstr(struct.unpack_from('<I', self.d, self.off(names) + 4 * i)[0])
            named[n] = struct.unpack_from('<H', self.d, self.off(ords) + 2 * i)[0]
            order.append(n)
        return base, named, entries, order


class CefProxyDataTests(unittest.TestCase):
    def test_header_matches_sources_and_holds_both_proxies(self):
        text = HEADER.read_text()
        self.assertTrue(text.startswith('/* SPDX-License-Identifier: GPL-3.0-or-later'))
        self.assertEqual(define(text, 'CEF_PROXY_SOURCE_SHA256'), hashlib.sha256((ROOT / 'pe_helpers/cef/cef_proxy.c').read_bytes()).hexdigest(),
                         'pe_helpers/cef/cef_proxy.c changed: run scripts/pe_helpers_build.py')
        self.assertEqual(define(text, 'CEF_PROXY_RULE_SHA256'), hashlib.sha256((ROOT / 'pe_helpers/cef/cef_rule.h').read_bytes()).hexdigest())
        self.assertEqual(define(text, 'CEF_PROXY_SINGLE_PROCESS_BELOW'), '138u')
        dlls = arrays(text)
        for arch, machine, magic in (('x86', 0x14c, 0x10b), ('x64', 0x8664, 0x20b)):
            dll = dlls[f'cef_proxy_{arch}_dll']
            self.assertEqual(define(text, f'CEF_PROXY_{arch.upper()}_SIZE'), f'{len(dll)}u')
            self.assertEqual(define(text, f'CEF_PROXY_{arch.upper()}_SHA256'), hashlib.sha256(dll).hexdigest())
            self.assertIn(b'ps5pcgl-cef/', dll)
            self.assertLess(len(dll), 64 * 1024)
            pe = Pe(dll)
            self.assertEqual((pe.machine, pe.chars & 0x2000, pe.magic), (machine, 0x2000, magic))
            _, named, entries, _ = pe.exports()
            self.assertEqual(set(named), OWN | {MARKER_EXPORT})
            for n in OWN:
                self.assertEqual(pe.section_of(entries[named[n]][1]), '.text')
            self.assertGreaterEqual(B.section_room(dll), 40)   # one more section header fits
            # imports: kernel32 only
            rva, _ = pe.dirs[1]
            dlls_imported, i = [], 0
            while True:
                desc = struct.unpack_from('<5I', dll, pe.off(rva) + 20 * i)
                if not any(desc):
                    break
                dlls_imported.append(pe.cstr(desc[3]).lower())
                i += 1
            self.assertEqual(dlls_imported, ['kernel32.dll'])

    def test_rebuild_gives_identical_bytes_when_the_toolchain_is_present(self):
        out = subprocess.run([sys.executable, str(ROOT / 'scripts/pe_helpers_build.py'), '--check'], capture_output=True, text=True, timeout=300)
        if out.returncode == 77:
            self.skipTest('pinned LLVM clang/lld-link/llvm-dlltool not present')
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)


class CefRuleTests(unittest.TestCase):
    """cef_rule.h: the version rule (--single-process below Chromium 138) and the struct layouts."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        src = Path(cls.tmp.name) / 'rule.c'
        src.write_text('#include <stdio.h>\n#include <stdlib.h>\n#include "cef_rule.h"\nint main(int c,char **v){(void)c;\n'
                       'int e0=atoi(v[1]),e2=atoi(v[2]);unsigned long ms=strtoul(v[3],0,0);size_t size=strtoul(v[4],0,0),word=strtoul(v[5],0,0);\n'
                       'unsigned ch=cef_rule_chrome_major(e0,e2),fm=cef_rule_file_major(ms);\n'
                       'printf("%u %u %u %u %u %u %u\\n",ch,cef_rule_switches(ch),fm,cef_rule_app_base(size,word,ch),cef_rule_cmd_base(size,word,ch),'
                       'cef_rule_own_app_base(ch),cef_rule_switches(fm));return 0;}\n')
        cls.exe = Path(cls.tmp.name) / 'rule'
        subprocess.run([*CC, '-I', str(ROOT / 'pe_helpers/cef'), str(src), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def rule(self, e0, e2, ms=0, size=0, word=8):
        out = subprocess.run([str(self.exe), str(e0), str(e2), str(ms), str(size), str(word)], capture_output=True, text=True, check=True)
        return [int(v) for v in out.stdout.split()]

    def test_version_rule_single_process_only_below_chromium_138(self):
        SINGLE, LIMIT = 1, 2
        for e0, e2, chrome, switches in ((3, 57, 57, SINGLE), (3, 72, 72, SINGLE), (3, 0, 0, SINGLE), (3, 99, 0, SINGLE),
                                         (73, 5, 73, SINGLE), (120, 1, 120, SINGLE), (137, 9, 137, SINGLE), (138, 0, 138, LIMIT),
                                         (150, 2, 150, LIMIT), (0, 0, 0, SINGLE), (-1, 0, 0, SINGLE), (40, 0, 0, SINGLE),
                                         (10000, 0, 0, SINGLE)):
            got = self.rule(e0, e2)
            self.assertEqual((got[0], got[1]), (chrome, switches), (e0, e2))
        # libcef.dll file version (dwFileVersionMS): CEF 3 -> unknown (single), 120 -> single, 138/139 -> limit
        for ms, major, switches in ((3 << 16 | 2623, 0, SINGLE), (120 << 16 | 1, 120, SINGLE), (137 << 16, 137, SINGLE),
                                    (138 << 16 | 3, 138, LIMIT), (139 << 16, 139, LIMIT), (0, 0, SINGLE)):
            got = self.rule(0, 0, ms)
            self.assertEqual((got[2], got[6]), (major, switches), hex(ms))

    def test_struct_layouts_from_object_sizes(self):
        for word in (4, 8):
            # cef_app_t: 1 + base + 5 words
            self.assertEqual(self.rule(3, 57, 0, 9 * word, word)[3], 3)
            self.assertEqual(self.rule(120, 0, 0, 9 * word, word)[3], 0)       # modern CEF never has the 3-function base
            self.assertEqual(self.rule(120, 0, 0, 10 * word, word)[3], 4)
            self.assertEqual(self.rule(150, 0, 0, 12 * word, word)[3], 4)      # callbacks added at the end later
            self.assertEqual(self.rule(120, 0, 0, 8 * word, word)[3], 0)
            self.assertEqual(self.rule(120, 0, 0, 10 * word + 1, word)[3], 0)
            # cef_command_line_t: 1 + base + 20 (+ remove_switch) words
            self.assertEqual(self.rule(3, 57, 0, 24 * word, word)[4], 3)
            self.assertEqual(self.rule(120, 0, 0, 24 * word, word)[4], 0)
            self.assertEqual(self.rule(120, 0, 0, 25 * word, word)[4], 4)
            self.assertEqual(self.rule(130, 0, 0, 26 * word, word)[4], 4)
            self.assertEqual(self.rule(130, 0, 0, 65 * word, word)[4], 0)
        self.assertEqual(self.rule(120, 0)[5], 4)     # our own cef_app_t only for a modern CEF
        self.assertEqual(self.rule(3, 60)[5], 0)


class CefProxyLogicTests(unittest.TestCase):
    """pe_helpers/cef/cef_proxy.c for the host with kernel32 stubs (tests/fixtures/cef_proxy/cef_logic_harness.c)."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / 'logic'
        subprocess.run([*CC, '-Wno-ignored-attributes', '-fms-extensions', f'-DCEF_PROXY_SOURCE="{ROOT / "pe_helpers/cef/cef_proxy.c"}"',
                        str(FIX / 'cef_logic_harness.c'), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_logic(self, e0, e2, app='game', app_base=4, cmd_base=4, extra=0, features='-', *more):
        out = subprocess.run([str(self.exe), str(e0), str(e2), app, str(app_base), str(cmd_base), str(extra), features, *more],
                             capture_output=True, text=True, timeout=60, env=ENV)
        self.assertEqual(out.returncode, 0, out.stderr)
        return json.loads(out.stdout)

    IN_PROCESS = ['in-process-gpu', 'no-sandbox', 'disable-gpu-sandbox', 'disable-gpu', 'disable-gpu-compositing']

    def test_switches_below_138_run_everything_in_the_game_process(self):
        r = self.run_logic(120, 0)
        self.assertEqual(r['switches'][:8], ['single-process', *self.IN_PROCESS, 'enable-features=NetworkServiceInProcess,NetworkServiceInProcess2',
                                             'disable-features=AudioServiceOutOfProcess'])
        self.assertEqual(r['own'], 1)            # the game's own callback ran, with its own object
        self.assertEqual(r['slot_kept'], 1)
        self.assertFalse(r['sandbox'])           # the sandbox information never reaches the real library
        self.assertEqual((r['execute'], r['initialize']), (-1, 1))
        self.assertEqual(r['log'], 'ps5pcgl-cef: 01\n')
        # the second call (cef_initialize after cef_execute_process) finds the features there and does not repeat them
        self.assertEqual(r['switches'][8:], ['single-process', *self.IN_PROCESS])
        self.assertEqual(r['frees'], 2)   # the values CEF gave back (second call) are freed with CEF's own function

    def test_the_command_line_is_never_used_after_the_game_released_it(self):
        """CEF hands the callee one reference; the game's C++ wrapper releases it when its callback returns. The proxy gives
        the game a reference of its own and its own back afterwards (Antstream Arcade, CEF 75, 2026-11-17: get_switch_value
        read freed memory at libcef+0xd334)."""
        for case in [(120, 0), (138, 0), (3, 57, 'game', 3, 3), (125, 0, 'none'), (120, 0, 'game', 4, 4, 0, '-', 'rewrap'),
                     (125, 0, 'odd'), (125, 0, 'game', 4, 3)]:
            with self.subTest(case=case):
                r = self.run_logic(*case)
                self.assertEqual((r['uaf'], r['refs_left']), (0, 0), r)

    def test_from_138_no_single_process_and_one_renderer(self):
        r = self.run_logic(138, 0, extra=1, features='Foo,Bar')
        self.assertNotIn('single-process', r['switches'])
        self.assertEqual(r['switches'][:8], [*self.IN_PROCESS, 'renderer-process-limit=1',
                                             'enable-features=Foo,Bar,NetworkServiceInProcess,NetworkServiceInProcess2',
                                             'disable-features=AudioServiceOutOfProcess'])
        self.assertEqual(r['log'], 'ps5pcgl-cef: 02\n')

    def test_helper_processes_keep_chromium_multi_process_with_the_gpu_in_the_game(self):
        """C39 with helper processes (PW_CHILDREN=1 in the game's environment): no --single-process and no renderer limit,
        the GPU in the game's process and off all the same (runtime .30, Antstream Arcade: the GPU process crashed in DXVK in a
        helper, which has no display)."""
        for version in (120, 138):
            with self.subTest(version=version):
                out = subprocess.run([str(self.exe), str(version), '0', 'game', '4', '4', '1', '-'], capture_output=True,
                                     text=True, timeout=60, env={**ENV, 'PW_CHILDREN': '1'})
                self.assertEqual(out.returncode, 0, out.stderr); r = json.loads(out.stdout)
                self.assertEqual(r['switches'][:7], [*self.IN_PROCESS, 'enable-features=NetworkServiceInProcess,NetworkServiceInProcess2',
                                                     'disable-features=AudioServiceOutOfProcess'])
                self.assertFalse(any(x.startswith(('single-process', 'renderer-process-limit')) for x in r['switches']), r)
                self.assertEqual(r['log'], 'ps5pcgl-cef: 10\n')
                # Chromium's own log to the debugger only (1.2.7: a file carried a page's Epic exchange code)
                self.assertEqual(r['switches'][7:10], ['enable-logging', 'log-severity=info', 'log-file=NUL'], r)
                self.assertFalse(any('ps5pcgl-chromium' in x or x.startswith('vmodule') for x in r['switches']), r)
                self.assertEqual((r['uaf'], r['refs_left']), (0, 0), r)
        r = self.run_logic(120, 0); self.assertIn('single-process', r['switches'])   # PW_CHILDREN unset: as before

    def test_one_renderer_only_with_both_helper_switches(self):
        for children, budget, expected in [('1', '1', '11'), ('1', '0', '10'), ('1', '11', '10'), ('0', '1', '01')]:
            version = 150 if children == '1' else 120
            out = subprocess.run([str(self.exe), str(version), '0', 'game', '4', '4', '1', '-'], capture_output=True,
                                 text=True, check=True, env={**ENV, 'PW_CHILDREN': children, 'PW_CEF_BUDGET': budget})
            r = json.loads(out.stdout)
            self.assertEqual(r['log'], f'ps5pcgl-cef: {expected}\n')
            self.assertEqual('renderer-process-limit=1' in r['switches'], expected == '11')
            self.assertEqual('single-process' in r['switches'], expected == '01')
            self.assertEqual('enable-logging' in r['switches'], expected == '10')
            self.assertEqual((r['uaf'], r['refs_left']), (0, 0))

    def test_beamng_renderer_with_filtered_runtime(self):
        def run(major=120, **env):
            settings = {**ENV, 'PW_CHILDREN': '1', 'PW_CEF_BUDGET': '1', 'PS5PCGL_CEF_DIAG': '1', **env}
            result = subprocess.run([str(self.exe), str(major), '0', 'game', '4', '4', '1', 'Existing'],
                                    capture_output=True, text=True, check=True, env=settings)
            data = json.loads(result.stdout)
            self.assertEqual((data['uaf'], data['refs_left']), (0, 0))
            return data

        browser = run()['switches']
        self.assertIn('process-per-site', browser)
        self.assertIn('renderer-process-limit=1', browser)
        self.assertIn('disable-features=AudioServiceOutOfProcess,SpareRendererForSitePerProcess', browser)
        self.assertIn('enable-features=Existing,NetworkServiceInProcess,NetworkServiceInProcess2', browser)
        self.assertNotIn('enable-logging=stderr', browser)
        renderer = run(TEST_RENDERER='1')
        self.assertEqual(renderer['switches'][-3:], ['log-file=NUL', 'log-severity=error', 'enable-logging=stderr'])
        self.assertNotIn('process-per-site', renderer['switches'])
        self.assertEqual(renderer['log'], 'ps5pcgl-cef: 12\nps5pcgl-cef: 11\npcgl-bp=1:00000abc\n'
                         'pcgl-bp=1:00000fff\npcgl-bp=0:00000000\npcgl-bp=2:00000000\n')
        # The USB copy of BeamNG 0.41 has CEF 150.0.20.0. Only its browser gets the extra switches.
        current = run(150, TEST_RENDERER='1')
        self.assertEqual(current['log'], renderer['log'])
        self.assertEqual(current['switches'], renderer['switches'])
        self.assertEqual(run(TEST_RENDERER='1', TEST_INVALID_STDERR='1')['log'], 'ps5pcgl-cef: 12\nps5pcgl-cef: 11\n')
        self.assertEqual(run(TEST_RENDERER='1', TEST_NO_HANDLER='1')['log'], 'ps5pcgl-cef: 13\nps5pcgl-cef: 11\n')
        for case in [dict(TEST_UTILITY='1'), dict(TEST_RENDERER='1', PS5PCGL_CEF_DIAG=''),
                     dict(TEST_RENDERER='1', PW_CHILDREN='0'), dict(TEST_RENDERER='1', PW_CEF_BUDGET='0')]:
            other = run(**case)
            self.assertNotIn('enable-logging=stderr', other['switches'])
            self.assertNotIn('pcgl-bp', other['log'])
            self.assertNotIn('ps5pcgl-cef: 12', other['log'])
        self.assertNotIn('process-per-site', run(PS5PCGL_CEF_DIAG='0')['switches'])

    def test_cef150_observer_precedes_the_callback_and_survives_missing_type(self):
        def run(line, major=150, **env):
            settings = {**ENV, 'PW_CHILDREN': '1', 'PW_CEF_BUDGET': '1', 'PS5PCGL_CEF_DIAG': '1',
                        'TEST_CMDLINE': line, **env}
            result = json.loads(subprocess.check_output([self.exe, str(major), '0', 'game', '4', '4', '1', '-'],
                                                        text=True, env=settings))
            self.assertEqual((result['uaf'], result['refs_left']), (0, 0))
            self.assertNotIn('private-value', str(result))
            return result

        line = '"Folder name/game.exe" --type=renderer --opaque=private-value'
        early = run(line, TEST_NO_CALLBACK='1')
        self.assertEqual(early['stages'].splitlines(),
                         ['pcgl-cef150=1:1:01', 'pcgl-cef150=1:4:2f', 'pcgl-cef150=1:3:03'])
        self.assertIn('pcgl-cef150=1:4:28', run(line, TEST_LIMIT='1')['stages'])
        self.assertTrue(early['log'].startswith('ps5pcgl-cef: 12\npcgl-bp=1:00000abc\n'))
        self.assertEqual(early['switches'], [])
        for cmd in (line, 'game.exe\t"--type=renderer"', 'game.exe --a="opaque value" --type=renderer'):
            r = run(cmd)
            self.assertEqual(r['log'].count('ps5pcgl-cef: 12'), 1)
            self.assertIn('pcgl-cef150=1:2:6d', r['stages'])
            self.assertIn('enable-logging=stderr', r['switches'])
            self.assertNotIn('process-per-site', r['switches'])
        self.assertIn('pcgl-cef150=1:2:6b', run(line, TEST_RENDERER='1')['stages'])
        without_sink = run(line, PS5PCGL_CEF_DIAG='0')
        self.assertIn('pcgl-cef150=1:1:00', without_sink['stages'])
        self.assertIn('pcgl-bp=1:00000abc', without_sink['log'])
        self.assertNotIn('enable-logging=stderr', without_sink['switches'])
        self.assertIn('pcgl-cef150=1:3:00', run(line, TEST_NO_HANDLER='1')['stages'])
        for cmd in ('game --type=renderer2', 'game --type=utility --type=renderer',
                    'game -- --type=renderer', 'game "--type=renderer', 'game --name="x --type=renderer y"',
                    'game --type=', '--type=renderer', 'game ' + 'x' * 32762):
            self.assertNotIn('pcgl-bp=', run(cmd)['log'])
        for extra in ({'PW_CHILDREN': '0'}, {'PW_CEF_BUDGET': '0'}, {'major': 149}, {'major': 151}):
            self.assertEqual(run(line, **extra)['stages'], '')
        custom = run('game.exe', TEST_NARROW='1')
        self.assertIn('pcgl-cef150=0:5:01', custom['stages'])
        self.assertIn('in-process-gpu', custom['switches'])
        self.assertIn('enable-features=NetworkServiceInProcess2', custom['switches'])
        for bits, flags in enumerate(({}, {'TEST_PER_SITE': '1'}, {'TEST_EXISTING_LIMIT': '1'},
                                      {'TEST_PER_SITE': '1', 'TEST_EXISTING_LIMIT': '1'})):
            browser = run('game.exe', TEST_NARROW='1', **flags)
            self.assertIn(f'pcgl-cef150=0:6:0{bits}', browser['stages'])
            self.assertNotIn('process-per-site', browser['switches'])
            self.assertEqual([x for x in browser['switches'] if x.startswith('renderer-process-limit')],
                             [] if bits & 2 else ['renderer-process-limit=2'])
            self.assertEqual([x for x in browser['switches'] if x.startswith('force-gpu-mem-available-mb')],
                             ['force-gpu-mem-available-mb=96'])
            self.assertNotIn('disable-partial-raster', browser['switches'])
            self.assertEqual(browser['switches'].count('enable-low-end-device-mode'), 1)
            self.assertIn('pcgl-cef150=0:7:3e' if bits & 2 else 'pcgl-cef150=0:7:3f', browser['stages'])
            self.assertNotIn('single-process', browser['switches'])
        for flag, code in [('TEST_LOW_END', '2f'), ('TEST_NORMAL', '0f')]:
            explicit = run('game.exe', TEST_NARROW='1', **{flag: '1'})
            self.assertNotIn('enable-low-end-device-mode', explicit['switches'])
            self.assertIn('pcgl-cef150=0:7:' + code, explicit['stages'])
        repaint = run('game.exe', TEST_NARROW='1', TEST_REPAINT='1')
        self.assertNotIn('disable-partial-raster', repaint['switches'])
        tiles = run('game.exe', TEST_NARROW='1', TEST_EXISTING_TILES='1')
        self.assertFalse(any(x.startswith('force-gpu-mem-available-mb') for x in tiles['switches']))
        self.assertIn('renderer-process-limit=2', tiles['switches'])
        self.assertIn('pcgl-cef150=0:7:3d', tiles['stages'])
        unbounded = run('game.exe', TEST_NARROW='1', PS5PCGL_CEF_DIAG='0')
        self.assertNotIn('disable-partial-raster', unbounded['switches'])
        self.assertNotIn('enable-low-end-device-mode', unbounded['switches'])
        for override in ({'TEST_EXISTING_LIMIT': '1', 'TEST_EXISTING_TILES': '1'}, {'PS5PCGL_CEF_DIAG': '0'}):
            preserved = run('game.exe', TEST_NARROW='1', **override)
            self.assertFalse(any(x.startswith(('renderer-process-limit', 'force-gpu-mem-available-mb'))
                                 for x in preserved['switches']))
        utility = run('game.exe --type=utility', TEST_NARROW='1', TEST_UTILITY='1')
        self.assertEqual(utility['switches'], [])
        self.assertNotIn(':6:', utility['stages'])
        child = run(line, TEST_NARROW='1', TEST_RENDERER='1')
        self.assertIn('pcgl-cef150=1:5:03', child['stages'])
        self.assertNotIn(':6:', child['stages'])
        self.assertEqual(child['switches'], [])
        self.assertIn('pcgl-bp=1:00000abc', child['log'])

    def test_beamng_isolation_is_browser_only_and_preserves_feature_limits(self):
        def run(major, **env):
            settings = {**ENV, 'PW_CHILDREN': '1', 'PW_CEF_BUDGET': '1', 'PS5PCGL_CEF_DIAG': '1', **env}
            return json.loads(subprocess.check_output([self.exe, str(major), '0', 'game', '4', '4', '1', '-'],
                                                       text=True, env=settings))

        for major in (138, 150):
            switches = run(major, TEST_DISABLED='Existing,SitePerProcess')['switches']
            self.assertIn('disable-site-isolation-trials', switches)
            self.assertIn('renderer-process-limit=1', switches)
            self.assertNotIn('single-process', switches)
            self.assertEqual([s for s in switches if s.startswith('disable-features=')],
                             ['disable-features=Existing,SitePerProcess,AudioServiceOutOfProcess,SpareRendererForSitePerProcess'])
        self.assertIn('disable-features=AudioServiceOutOfProcess,SpareRendererForSitePerProcess,SitePerProcess',
                      run(138)['switches'])
        for major, extra in [(137, {}), (-1, {}), (138, dict(TEST_RENDERER='1')), (138, dict(TEST_UTILITY='1')),
                             (138, dict(PS5PCGL_CEF_DIAG='0')), (138, dict(PW_CHILDREN='0')), (138, dict(PW_CEF_BUDGET='0'))]:
            switches = run(major, **extra)['switches']
            self.assertNotIn('disable-site-isolation-trials', switches)
            self.assertFalse(any('SitePerProcess' in s.split('=', 1)[-1].split(',') for s in switches))
        full = run(138, TEST_DISABLED='X' * 1000)
        self.assertIn('ps5pcgl-cef: 09', full['log'])
        self.assertFalse(any(s.startswith('disable-features=') for s in full['switches']))

    def test_feature_already_named_by_the_game_is_kept_once(self):
        r = self.run_logic(125, 0, features='NetworkServiceInProcess')
        self.assertIn('enable-features=NetworkServiceInProcess,NetworkServiceInProcess2', r['switches'])
        self.assertEqual(sum(s.startswith('enable-features=') for s in r['switches']), 1)

    def test_old_cef3_layout_and_version(self):
        r = self.run_logic(3, 57, app_base=3, cmd_base=3)
        self.assertEqual(r['switches'][0], 'single-process')
        self.assertEqual(r['own'], 1)

    def test_no_cef_version_info_means_old_cef_single_process(self):
        r = self.run_logic(-1, 0)
        self.assertEqual(r['switches'][0], 'single-process')

    def test_without_an_app_ours_only_for_a_modern_cef(self):
        r = self.run_logic(125, 0, app='none')
        self.assertEqual(r['switches'][0], 'single-process')
        self.assertEqual(r['log'], 'ps5pcgl-cef: 07\nps5pcgl-cef: 01\n')
        r = self.run_logic(3, 70, app='none')
        self.assertEqual(r['switches'], [])
        self.assertEqual(r['log'], 'ps5pcgl-cef: 06\n')

    def test_an_app_wrapped_anew_at_the_same_address_calls_its_own_callback(self):
        """CEF's C++ wrapper wraps the game's CefApp anew for cef_execute_process and cef_initialize; the second wrapper can
        reuse the freed address with another callback: that one runs (review 2026-11-16), not the stale entry's."""
        r = self.run_logic(120, 0, 'game', 4, 4, 0, '-', 'rewrap')
        self.assertEqual((r['own'], r['own2'], r['slot_kept']), (0, 1, 1), r)
        self.assertEqual(r['switches'][8:], ['single-process', *self.IN_PROCESS])

    def test_unknown_layouts_are_left_alone(self):
        r = self.run_logic(125, 0, app='odd')
        self.assertEqual((r['switches'], r['slot_kept'], r['log']), ([], 0, 'ps5pcgl-cef: 04\n'))
        r = self.run_logic(125, 0, cmd_base=3)     # a 3-function command line in a modern CEF: not one we know
        self.assertEqual((r['switches'], r['log']), ([], 'ps5pcgl-cef: 05\n'))


def compile_build_harness(out):
    subprocess.run([*CC, '-I', str(ROOT / 'src'), str(FIX / 'cef_build_harness.c'), str(ROOT / 'src/cef_proxy.c'),
                    str(ROOT / 'src/pe_image.c'), str(ROOT / 'src/memory_budget.c'), '-o', str(out)], check=True)


class CefProxySyntheticTests(unittest.TestCase):
    """src/cef_proxy.c with synthetic libcef.dll files (tests/make_cef_pe.py, no toolchain): forwarding of every kind of
    export, the limits, the version resource."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.work = Path(cls.tmp.name)
        cls.harness = cls.work / 'build_harness'
        compile_build_harness(cls.harness)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_h(self, *args):
        out = subprocess.run([str(self.harness), *map(str, args)], capture_output=True, text=True, timeout=120, env=ENV)
        self.assertEqual(out.returncode, 0, out.stderr)
        return json.loads(out.stdout)

    def write(self, name, data):
        path = self.work / name
        path.write_bytes(data)
        return path

    def test_forwarders_for_named_noname_and_forwarded_exports(self):
        for arch in (32, 64):
            real = self.write(f'syn{arch}.dll', C.libcef(arch=arch, extra=3000, noname=(5000, 5001), base=3,
                                                          forwarders=(('cef_fwd_one', 'chrome_elf.Func'),)))
            out = self.work / f'syn{arch}_proxy.dll'
            r = self.run_h('build', real, out)
            self.assertEqual((r['rc'], r['memory_current']), (0, 0), r)
            p, rp = Pe(out.read_bytes()), Pe(real.read_bytes())
            base, named, entries, order = p.exports()
            rbase, rnamed, rentries, _ = rp.exports()
            self.assertEqual((base, len(entries)), (3, len(rentries) + 1))   # + the marker after the real functions
            self.assertEqual(order, sorted(order, key=lambda s: s.encode()))
            for n, i in rnamed.items():
                self.assertEqual(named[n], i)
                self.assertEqual(entries[i], ('rva', entries[i][1]) if n in OWN else ('fwd', f'{STEM}.{n}'), n)
            self.assertEqual(entries[5000 - 3], ('fwd', f'{STEM}.#5000'))
            self.assertEqual(entries[5001 - 3], ('fwd', f'{STEM}.#5001'))
            self.assertEqual(sum(e is None for e in entries), sum(e is None for e in rentries))
            self.assertEqual(named[MARKER_EXPORT], len(rentries))
            self.assertEqual(self.run_h('major', real)['major'], 120)

    def test_version_resource_of_synthetic_libraries(self):
        for version, major in (((3, 2623, 1401, 0), 0), ((137, 0, 1, 0), 137), ((138, 0, 1, 0), 138), ((150, 1, 0, 0), 150)):
            self.assertEqual(self.run_h('major', self.write('v.dll', C.libcef(version=version)))['major'], major, version)
        self.assertEqual(self.run_h('major', self.write('nov.dll', C.libcef(version=None)))['major'], 0)

    def test_limits_and_bad_libraries(self):
        cases = {
            'no exports': C.libcef(names=(), noname=()),
            'hash name': C.libcef(names=('#evil',)),
            'dotted name': C.libcef(names=('cef.dotted',)),
            'space name': C.libcef(names=('cef bad',)),
            'too many': C.libcef(names=(), noname=(20000,)),
            'not a dll': C.libcef(dll=False),
            # CEF 1: no cef_execute_process (cef_initialize takes two arguments) - never proxied (review 2026-11-16)
            'cef 1': C.libcef(names=tuple(n for n in C.CEF_NAMES if n != 'cef_execute_process')),
            'no cef_initialize': C.libcef(names=tuple(n for n in C.CEF_NAMES if n != 'cef_initialize')),
        }
        for what, data in cases.items():
            r = self.run_h('build', self.write('bad.dll', data), self.work / 'bad_out.dll')
            self.assertEqual(r['rc'], -1, what)
            self.assertEqual(r['memory_current'], 0, what)
        r = self.run_h('build', self.write('dup.dll', C.libcef(names=('cef_a', 'cef_a'))), self.work / 'dup_out.dll')
        self.assertEqual((r['rc'], r['errno']), (-1, 22))

    def test_sync_with_a_synthetic_library_and_rollback(self):
        d = self.work / 'game'
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir()
        real = C.libcef(arch=32, version=(139, 0, 0, 0))
        (d / 'libcef.dll').write_bytes(real)
        r = self.run_h('sync', d, 1)
        self.assertEqual((r['rc'], r['chrome']), (1, 139))
        self.assertEqual((d / f'{STEM}.dll').read_bytes(), real)
        self.assertEqual(self.run_h('ours', d / 'libcef.dll')['rc'], 1)
        r = self.run_h('sync', d, 0)
        self.assertEqual((r['rc'], r['chrome']), (3, 139))
        self.assertEqual((d / 'libcef.dll').read_bytes(), real)

    def test_a_cef1_library_and_a_cut_short_sync_keep_or_get_back_the_real_library(self):
        """Review 2026-11-16: CEF 1 is refused with the folder unchanged; a sync cut short after the rename (only
        libcef_pcgl_real.dll left) whose library cannot be proxied puts it back under libcef.dll, not leaving the game without
        one."""
        cef1 = C.libcef(arch=32, names=tuple(n for n in C.CEF_NAMES if n != 'cef_execute_process'), version=None)
        d = self.work / 'cef1'
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir()
        (d / 'libcef.dll').write_bytes(cef1)
        r = self.run_h('sync', d, 1)
        self.assertEqual((r['rc'], r['errno'], r['memory_current']), (-1, 22, 0), r)
        self.assertEqual(sorted(x.name for x in d.iterdir()), ['libcef.dll'])
        self.assertEqual((d / 'libcef.dll').read_bytes(), cef1)
        (d / 'libcef.dll').rename(d / f'{STEM}.dll')                     # cut short after the rename
        r = self.run_h('sync', d, 1)
        self.assertEqual((r['rc'], r['errno']), (-1, 22), r)
        self.assertEqual(sorted(x.name for x in d.iterdir()), ['libcef.dll'])
        self.assertEqual((d / 'libcef.dll').read_bytes(), cef1)
        # a cut-short sync with a library we can proxy is completed
        real = C.libcef(arch=64, version=(120, 1, 0, 0))
        (d / 'libcef.dll').unlink()
        (d / f'{STEM}.dll').write_bytes(real)
        r = self.run_h('sync', d, 1)
        self.assertEqual((r['rc'], r['chrome']), (2, 120), r)                 # UPDATED: the proxy written again
        self.assertEqual(self.run_h('ours', d / 'libcef.dll')['rc'], 1)
        self.assertEqual((d / f'{STEM}.dll').read_bytes(), real)


FAKE_SOURCE = r'''
typedef unsigned short wchar;
static int version_entry[8];
__declspec(dllexport) int cef_version_info(int e){return e>=0&&e<8?version_entry[e]:0;}
__declspec(dllexport) int cef_initialize(const void *a,const void *s,void *app,void *sb){(void)a;(void)s;(void)app;(void)sb;return 7;}
__declspec(dllexport) int cef_execute_process(const void *a,void *app,void *sb){(void)a;(void)app;(void)sb;return -1;}
__declspec(dllexport) void cef_string_userfree_utf16_free(void *p){(void)p;}
__declspec(dllexport) int cef_data_value=5;
int hidden_by_ordinal(void){return 9;}
%s
int __stdcall DllEntry(void *i,unsigned r,void *x){(void)i;(void)r;(void)x;return 1;}
'''
DUMMIES = 300


class CefProxyBuildTests(unittest.TestCase):
    """src/cef_proxy.c with fake libcef.dll files (x86 and x64): export forwarding, version resource, folder sync."""

    @classmethod
    def setUpClass(cls):
        cls.tools = B.toolchain()
        if not cls.tools or not cls.tools[3]:
            raise unittest.SkipTest('pinned LLVM clang/lld-link/llvm-dlltool not present')
        cls.tmp = tempfile.TemporaryDirectory()
        cls.work = Path(cls.tmp.name)
        cls.harness = cls.work / 'build_harness'
        compile_build_harness(cls.harness)
        cls.fakes = {}
        for arch, target, machine, _, _ in B.CEF_ARCHES:
            for version in ((3, 2623, 1401, 0), (120, 1, 10, 0), (138, 2, 1, 0)):
                cls.fakes[(arch, version[0])] = cls.fake(arch, target, machine, version)

    @classmethod
    def fake(cls, arch, target, machine, version, extra=''):
        clang, lld = cls.tools[0], cls.tools[1]
        rc_bin = Path(clang).parent / 'llvm-rc'
        d = cls.work / f'fake_{arch}_{version[0]}{extra and "_x"}'
        d.mkdir()
        dummies = '\n'.join(f'__declspec(dllexport) int cef_dummy_{i:03d}(void){{return {i};}}' for i in range(DUMMIES))
        (d / 'fake.c').write_text(FAKE_SOURCE % (dummies + extra))
        (d / 'fake.def').write_text('LIBRARY libcef.dll\nEXPORTS\nhidden_by_ordinal @700 NONAME\n')
        v = ','.join(map(str, version))
        (d / 'fake.rc').write_text('1 VERSIONINFO\nFILEVERSION %s\nPRODUCTVERSION %s\nBEGIN\nBLOCK "StringFileInfo"\nBEGIN\n'
                                   'BLOCK "040904b0"\nBEGIN\nVALUE "FileVersion", "%s"\nEND\nEND\nEND\n' % (v, v, '.'.join(map(str, version))))
        subprocess.run([clang, f'--target={target}', '-O1', '-ffreestanding', '-fno-builtin', '-c', 'fake.c', '-o', 'fake.obj'], cwd=d, check=True)
        subprocess.run([str(rc_bin), '/fo', 'fake.res', 'fake.rc'], cwd=d, check=True, capture_output=True)
        subprocess.run([lld, '/dll', '/nodefaultlib', '/entry:DllEntry', f'/machine:{machine}', '/Brepro', '/def:fake.def',
                        '/out:libcef.dll', 'fake.obj', 'fake.res'], cwd=d, check=True, capture_output=True)
        return d / 'libcef.dll'

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_h(self, *args):
        out = subprocess.run([str(self.harness), *map(str, args)], capture_output=True, text=True, timeout=120, env=ENV)
        self.assertEqual(out.returncode, 0, out.stderr)
        return json.loads(out.stdout)

    def build(self, real, out):
        r = self.run_h('build', real, out)
        self.assertEqual((r['rc'], r['errno']), (0, 0), r)
        self.assertEqual(r['memory_current'], 0)   # every buffer freed
        return Pe(Path(out).read_bytes())

    def test_every_export_forwarded_and_ours_kept(self):
        for (arch, major), real in self.fakes.items():
            with self.subTest(arch=arch, major=major):
                rp = Pe(real.read_bytes())
                rbase, rnamed, rentries, _ = rp.exports()
                out = self.work / f'proxy_{arch}_{major}.dll'
                p = self.build(real, out)
                self.assertEqual(p.machine, rp.machine)
                own = Pe(arrays(HEADER.read_text())[f'cef_proxy_{arch}_dll'])
                self.assertEqual(p.nsec, own.nsec + 1)
                self.assertEqual(p.secs[:-1], own.secs)
                last = p.secs[-1]
                self.assertEqual((last[0], last[5]), ('.edata', 0x40000040))
                self.assertEqual(p.dirs[0][0], last[2])
                self.assertEqual(p.size_of_image, last[2] + -(-last[1] // p.salign) * p.salign)
                self.assertEqual(len(out.read_bytes()), last[4] + last[3])
                base, named, entries, order = p.exports()
                self.assertEqual(order, sorted(order, key=lambda s: s.encode()))   # binary search of the loader
                self.assertEqual(base, rbase)
                self.assertEqual(set(named), set(rnamed) | {MARKER_EXPORT})
                self.assertGreaterEqual(len(named), DUMMIES + 6)
                for n, i in rnamed.items():
                    if n in OWN:
                        self.assertEqual(entries[i][0], 'rva')
                        self.assertEqual(p.section_of(entries[i][1]), '.text')
                    else:
                        self.assertEqual(entries[i], ('fwd', f'{STEM}.{n}'), n)
                    self.assertEqual(i, rnamed[n])                        # ordinals unchanged
                self.assertEqual(p.section_of(entries[named[MARKER_EXPORT]][1]), '.rdata')
                # the NONAME export: forwarded by ordinal
                hidden = [i for i, e in enumerate(rentries) if e and i not in rnamed.values()]
                self.assertEqual(len(hidden), 1)
                self.assertEqual(entries[hidden[0]], ('fwd', f'{STEM}.#{rbase + hidden[0]}'))
                self.assertEqual(sum(1 for e in entries if e is None), sum(1 for e in rentries if e is None))
                # llvm-readobj reads the result as a valid DLL with the forwarders
                ro = subprocess.run([str(Path(self.tools[0]).parent / 'llvm-readobj'), '--coff-exports', str(out)],
                                    capture_output=True, text=True)
                self.assertEqual(ro.returncode, 0, ro.stderr)
                self.assertIn(f'{STEM}.cef_dummy_000', ro.stdout)
                # deterministic
                again = self.work / f'proxy_{arch}_{major}_again.dll'
                self.build(real, again)
                self.assertEqual(out.read_bytes(), again.read_bytes())

    def test_machine_mismatch_and_non_dll_are_refused(self):
        x86, x64 = self.fakes[('x86', 120)], self.fakes[('x64', 120)]
        proxy64 = self.work / 'proxy64.dll'
        proxy64.write_bytes(arrays(HEADER.read_text())['cef_proxy_x64_dll'])
        r = self.run_h('build', x86, self.work / 'mismatch.dll', proxy64)
        self.assertEqual((r['rc'], r['errno']), (-1, 95 if sys.platform != 'darwin' else 45))   # ENOTSUP
        self.assertEqual(r['memory_current'], 0)
        junk = self.work / 'junk.dll'
        junk.write_bytes(b'MZ' + b'\0' * 200)
        r = self.run_h('build', junk, self.work / 'junk_out.dll')
        self.assertEqual(r['rc'], -1)
        r = self.run_h('build', x64, self.work / 'ok64.dll', proxy64)
        self.assertEqual(r['rc'], 0)

    def test_bad_export_names_are_refused(self):
        # a name with '.' would split the forwarder wrong: built through a .def alias
        d = self.work / 'dotted'
        d.mkdir(exist_ok=True)
        real = self.fakes[('x64', 120)]
        data = bytearray(real.read_bytes())
        pe = Pe(bytes(data))
        _, named, _, _ = pe.exports()
        rva, _ = pe.dirs[0]
        e = pe.off(rva)
        nn, names = struct.unpack_from('<I', data, e + 24)[0], struct.unpack_from('<I', data, e + 32)[0]
        for i in range(nn):
            at = pe.off(struct.unpack_from('<I', data, pe.off(names) + 4 * i)[0])
            if data[at:at + 13] == b'cef_dummy_000':
                data[at + 3] = ord('.')
        bad = d / 'libcef.dll'
        bad.write_bytes(bytes(data))
        r = self.run_h('build', bad, d / 'out.dll')
        self.assertEqual((r['rc'], r['errno']), (-1, 22))   # EINVAL
        self.assertEqual(r['memory_current'], 0)

    def test_version_resource(self):
        for (arch, major), real in self.fakes.items():
            self.assertEqual(self.run_h('major', real)['major'], 0 if major == 3 else major, (arch, major))
        self.assertEqual(self.run_h('major', self.work / 'missing.dll')['major'], 0)
        proxy = self.work / 'p.dll'
        proxy.write_bytes(arrays(HEADER.read_text())['cef_proxy_x86_dll'])
        self.assertEqual(self.run_h('major', proxy)['major'], 0)       # no resource at all

    def folder(self, name, real):
        d = self.work / name
        if d.exists():
            shutil.rmtree(d)
        d.mkdir()
        shutil.copyfile(real, d / 'libcef.dll')
        (d / 'game.exe').write_bytes(b'MZ')
        return d

    def test_sync_install_update_rollback(self):
        real120, real138 = self.fakes[('x86', 120)], self.fakes[('x86', 138)]
        d = self.folder('game1', real120)
        lib, kept = d / 'libcef.dll', d / f'{STEM}.dll'
        self.assertEqual(self.run_h('ours', lib)['rc'], 0)
        r = self.run_h('sync', d, 1)
        self.assertEqual((r['rc'], r['chrome'], r['memory_current']), (1, 120, 0))            # INSTALLED
        self.assertEqual(kept.read_bytes(), real120.read_bytes())
        self.assertEqual(self.run_h('ours', lib)['rc'], 1)
        first = lib.read_bytes()
        self.assertEqual(self.run_h('sync', d, 1)['rc'], 0)                                  # UNCHANGED
        self.assertEqual(lib.read_bytes(), first)
        self.assertEqual(sorted(p.name for p in d.iterdir()), ['game.exe', 'libcef.dll', f'{STEM}.dll'])   # no temporary file left
        # a game update brings a new libcef.dll: it becomes the real one, the proxy is rebuilt for it
        shutil.copyfile(real138, lib)
        r = self.run_h('sync', d, 1)
        self.assertEqual((r['rc'], r['chrome']), (1, 138))
        self.assertEqual(kept.read_bytes(), real138.read_bytes())
        # rollback (PW_CEF_PROXY=0): the real library back under its name
        r = self.run_h('sync', d, 0)
        self.assertEqual((r['rc'], r['chrome']), (3, 138))                                  # RESTORED
        self.assertEqual(lib.read_bytes(), real138.read_bytes())
        self.assertFalse(kept.exists())
        self.assertEqual(self.run_h('sync', d, 0)['rc'], 0)
        # a stale copy after a game update while the proxy was off... and a verify that restored libcef.dll
        self.run_h('sync', d, 1)
        shutil.copyfile(real120, lib)
        r = self.run_h('sync', d, 0)
        self.assertEqual(r['rc'], 4)                                                        # REMOVED_STALE
        self.assertEqual(lib.read_bytes(), real120.read_bytes())
        self.assertFalse(kept.exists())

    def test_sync_edge_cases(self):
        real = self.fakes[('x64', 120)]
        # no libcef.dll at all
        d = self.work / 'empty'
        d.mkdir(exist_ok=True)
        self.assertEqual(self.run_h('sync', d, 1)['rc'], 5)                                 # ABSENT
        self.assertEqual(self.run_h('sync', d, 0)['rc'], 0)
        # another letter case is kept
        d = self.folder('case', real)
        (d / 'libcef.dll').rename(d / 'LibCef.DLL')
        self.assertEqual(self.run_h('sync', d, 1)['rc'], 1)
        self.assertEqual(self.run_h('ours', d / 'LibCef.DLL')['rc'], 1)
        self.assertEqual(self.run_h('sync', d, 0)['rc'], 3)
        self.assertEqual((d / 'LibCef.DLL').read_bytes(), real.read_bytes())
        # two spellings, a link, our proxy under the real name: foreign, untouched
        d = self.folder('two', real)
        shutil.copyfile(real, d / 'LIBCEF.dll')
        if (d / 'LIBCEF.dll').exists() and len(list(d.iterdir())) == 3:
            self.assertEqual(self.run_h('sync', d, 1)['rc'], 6)
        d = self.folder('link', real)
        (d / 'libcef.dll').rename(d / 'other.dll')
        (d / 'libcef.dll').symlink_to('other.dll')
        self.assertEqual(self.run_h('sync', d, 1)['rc'], 6)
        self.assertTrue((d / 'libcef.dll').is_symlink())
        # the real copy missing (deleted by hand): our orphan proxy is removed, error ENOENT
        d = self.folder('orphan', real)
        self.assertEqual(self.run_h('sync', d, 1)['rc'], 1)
        (d / f'{STEM}.dll').unlink()
        r = self.run_h('sync', d, 1)
        self.assertEqual((r['rc'], r['errno']), (-1, 2))
        self.assertFalse((d / 'libcef.dll').exists())
        # the real library is not a PE / has no exports: nothing changes (rolled back)
        d = self.work / 'notpe'
        d.mkdir(exist_ok=True)
        (d / 'libcef.dll').write_bytes(b'MZ' + b'\0' * 4096)
        r = self.run_h('sync', d, 1)
        self.assertEqual(r['rc'], -1)
        self.assertEqual((d / 'libcef.dll').read_bytes(), b'MZ' + b'\0' * 4096)
        self.assertFalse((d / f'{STEM}.dll').exists())
        self.assertEqual(r['memory_current'], 0)


if __name__ == '__main__':
    unittest.main()
