"""Native D3DX (src/d3dx_native.c, docs/D3DX_NATIVE.md) under ASan/UBSan: the names taken (d3dx9_24..43, d3dx10, d3dx11_42/43,
d3dcompiler_33..43) and the D3DCompiler a d3dx 40+ loads, the D3DX imports of the start file's folder by machine, and the
sync: a DLL taken out of a DirectX cabinet of this game or of a game folder beside it, checked as a PE DLL of the right
machine, cached and copied into the prefix's syswow64/system32; the cache used without cabinets; the marker's names removed
when no longer wanted; missing cabinets counted."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tests'))
import make_test_pe  # noqa: E402
import msi_fixture  # noqa: E402

ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
MSPACK = ['mspack_cabd.c', 'mspack_lzxd.c', 'mspack_mszipd.c', 'mspack_qtmd.c', 'mspack_system.c']
SRC = ['tests/d3dx_native_harness.c', 'src/d3dx_native.c', 'src/app_paths.c', 'src/cab_view.c', 'src/pe_image.c', 'src/memory_budget.c',
       *['src/' + m for m in MSPACK]]


def dll(arch=32, seed=1):
    return make_test_pe.make_game(arch=arch, imports=('kernel32.dll',), dll=True, seed=seed).build()


class D3dxNativeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.exe = Path(cls.tmp.name) / 'd3dx_native_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-I', 'src', '-idirafter', 'third_party/libmspack/mspack', *SRC, '-o', str(cls.exe)],
                       check=True, cwd=ROOT, stdin=subprocess.DEVNULL)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def h(self, *args):
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:]); return r.stdout.strip()

    def test_names_and_companions(self):
        for given, want in [('D3DX9_29.dll', 'd3dx9_29'), ('d3dx9_43', 'd3dx9_43'), ('d3dx9_24.DLL', 'd3dx9_24'), ('d3dx10.dll', 'd3dx10'),
                            ('d3dx10_33.dll', 'd3dx10_33'), ('d3dx11_42.dll', 'd3dx11_42'), ('D3DCompiler_43.dll', 'd3dcompiler_43'),
                            ('d3dx9_23.dll', '-'), ('d3dx9_44.dll', '-'), ('d3dx9_3.dll', '-'), ('d3dx11_41.dll', '-'), ('d3dcompiler_47.dll', '-'),
                            ('d3d9.dll', '-'), ('d3dx9_29x.dll', '-'), ('../d3dx9_29.dll', '-')]:
            self.assertEqual(self.h('name', given), want, given)
        self.assertEqual(self.h('add', 'd3dx9_29', 'D3DX9_29.dll', 'd3dx9_43', 'd3dx11_43', 'd3d9'),
                         '1 d3dx9_29 d3dx9_43 d3dcompiler_43 d3dx11_43')
        self.assertEqual(self.h('add', *[f'd3dx9_{n}' for n in range(24, 34)]), '2 ' + ' '.join(f'd3dx9_{n}' for n in range(24, 32)))

    def test_imports_by_machine(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            (d / 'Game.exe').write_bytes(make_test_pe.make_game(arch=32, imports=('kernel32.dll', 'd3d9.dll')).build())
            (d / 'Engine.dll').write_bytes(make_test_pe.make_game(arch=32, imports=('kernel32.dll', 'D3DX9_29.dll'), dll=True).build())
            (d / 'Tool64.exe').write_bytes(make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3dx9_43.dll')).build())
            (d / 'Delay.dll').write_bytes(make_test_pe.make_game(arch=32, imports=('kernel32.dll',), delay=('d3dx9_41.dll',), dll=True).build())
            (d / 'readme.txt').write_text('x'); os.symlink(d / 'Engine.dll', d / 'Link.dll')
            out = self.h('imports', d, 32).split()
            self.assertEqual(out[0], '3'); self.assertEqual(sorted(out[1:]), ['d3dcompiler_41', 'd3dx9_29', 'd3dx9_41'])
            self.assertEqual(self.h('imports', d, 64).split(), ['1', 'd3dx9_43', 'd3dcompiler_43'])

    def test_sync_from_cabinets_cache_and_marker(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d); games = d / 'games'; cache = d / 'cache'; prefix = d / 'prefix'
            coj = games / 'gog-28'; coj.mkdir(parents=True); (coj / 'CoJ.exe').write_bytes(b'x')
            bib = games / 'gog-29' / 'DirectX'; bib.mkdir(parents=True)
            d29, d39 = dll(32, 1), dll(32, 2)
            (bib / 'Feb2006_d3dx9_29_x86.cab').write_bytes(msi_fixture.stored_cab({'d3dx9_29.dll': d29, 'dxdllreg_x86.inf': b'[x]'}))
            (bib / 'Feb2006_d3dx9_29_x64.cab').write_bytes(msi_fixture.stored_cab({'d3dx9_29.dll': dll(64, 3)}, compress=1))
            deep = games / 'gog-30' / 'Support' / 'DirectX' / 'Jun2010'; deep.mkdir(parents=True)
            (deep / 'Aug2008_d3dx9_39_x86.cab').write_bytes(msi_fixture.stored_cab({'d3dx9_39.dll': d39}, compress=1))
            (deep / 'Jun2010_d3dx9_43_x86.cab').write_bytes(msi_fixture.stored_cab({'d3dx9_43.dll': dll(64, 4)}))   # wrong machine
            (games / 'gog-31' / 'Data').mkdir(parents=True); (games / 'gog-31' / 'Data' / 'Apr2006_d3dx9_30_x86.cab').write_bytes(msi_fixture.stored_cab({'d3dx9_30.dll': dll()}))
            out = json.loads(self.h('sync', cache, prefix, 32, coj, games, 'd3dx9_29', 'd3dx9_39', 'd3dx9_30', 'd3dx9_43'))
            self.assertEqual((out['rc'], out['in_prefix'], out['present'], out['extracted'], out['copied'], out['missing'], out['memory']), (0, 2, 0b11, 2, 2, 3, 0), out)
            sys32 = prefix / 'drive_c/windows/syswow64'
            self.assertEqual((sys32 / 'd3dx9_29.dll').read_bytes(), d29); self.assertEqual((sys32 / 'd3dx9_39.dll').read_bytes(), d39)
            self.assertFalse((sys32 / 'd3dx9_43.dll').exists()); self.assertFalse((sys32 / 'd3dx9_30.dll').exists())   # "Data" is not a redist folder
            self.assertEqual((cache / 'syswow64' / 'd3dx9_29.dll').read_bytes(), d29)
            self.assertEqual((prefix / '.ps5steam-d3dx').read_text(), 'd3dx9_29\nd3dx9_39\n')
            # the cache alone: no roots; unchanged copies are left; d3dx9_39 no longer wanted -> removed
            out = json.loads(self.h('sync', cache, prefix, 32, '-', '-', 'd3dx9_29'))
            self.assertEqual((out['in_prefix'], out['cached'], out['copied'], out['removed']), (1, 1, 0, 1), out)
            self.assertFalse((sys32 / 'd3dx9_39.dll').exists())
            # 64-bit: system32 from the x64 cabinet
            out = json.loads(self.h('sync', cache, prefix, 64, coj, games, 'd3dx9_29'))
            self.assertEqual((out['in_prefix'], out['extracted']), (1, 1), out); self.assertTrue((prefix / 'drive_c/windows/system32/d3dx9_29.dll').is_file())
            # nothing wanted: the marker's names go, the marker too
            out = json.loads(self.h('sync', cache, prefix, 32, '-', '-'))
            self.assertEqual((out['rc'], out['removed']), (0, 1), out)
            self.assertFalse((sys32 / 'd3dx9_29.dll').exists()); self.assertFalse((prefix / '.ps5steam-d3dx').exists())
            (sys32 / 'd3dx9_31.dll').write_bytes(b'mine')   # not the app's: never removed
            self.h('sync', cache, prefix, 32, '-', '-'); self.assertTrue((sys32 / 'd3dx9_31.dll').exists())


if __name__ == '__main__':
    unittest.main()
