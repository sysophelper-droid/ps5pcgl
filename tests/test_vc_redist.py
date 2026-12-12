"""Visual C++ runtime DLLs from the installers a game has (src/vc_redist.c, docs/VC_REDIST.md): containers nested like the
real VC++ 2005 redist (exe -> MS Cabinet -> MSI -> merge module -> cabinet -> DLL), a DLL recognised by its export name and
machine (MSI file keys never matter), the missing-import check against the program's folder and Wine's builtins, the stamp
that keeps a fruitless search from repeating, and every case that writes nothing. ASan/UBSan build with libmspack."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tests'))
import make_test_pe as mk  # noqa: E402
from test_physx_redist import stored_cab  # noqa: E402

ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SOURCES = ['tests/vc_redist_harness.c', 'src/vc_redist.c', 'src/redist_pool.c', 'src/cab_view.c', 'src/pe_image.c', 'src/memory_budget.c',
           'src/mspack_cabd.c', 'src/mspack_lzxd.c', 'src/mspack_mszipd.c', 'src/mspack_qtmd.c', 'src/mspack_system.c']
EXTRACTED, NO_INSTALLER, NOT_IN_INSTALLER, NOT_NEEDED, UNCHANGED = 1, 2, 3, 0, 5


def dll(export, arch=32, imports=('kernel32.dll',), seed=1):
    """A DLL whose export directory names `export` (the module name the loader matches)."""
    pe = mk.make_game(arch=arch, imports=imports, dll=True, seed=seed)
    rdata = pe.section('.rdata')
    at = 0xC00; name = export.encode() + b'\0'
    struct.pack_into('<IIHHIIIIIII', rdata.data, at, 0, 0, 0, 0, rdata.rva + at + 40, 1, 0, 0, 0, 0, 0)
    rdata.data[at + 40:at + 40 + len(name)] = name
    pe.dirs[0] = (rdata.rva + at, 40)
    return pe.build()


def exe(arch=32, imports=('kernel32.dll',)):
    return mk.make_game(arch=arch, imports=imports).build()


def cfb(streams):
    """A minimal OLE compound file (v3, 512-byte sectors) with regular-sector streams {name: bytes} (each >= 4096 B)."""
    ss, end, free, fatsect = 512, 0xFFFFFFFE, 0xFFFFFFFF, 0xFFFFFFFD
    items = list(streams.items())
    dir_entries = 1 + len(items); dir_sectors = (dir_entries * 128 + ss - 1) // ss
    data_sectors = [(len(b) + ss - 1) // ss for _, b in items]
    payload = dir_sectors + sum(data_sectors)
    nfat = 1
    while nfat * 128 < nfat + payload: nfat += 1
    assert nfat <= 109
    fat = [free] * (nfat * 128)
    for i in range(nfat): fat[i] = fatsect
    def chain(start, n):
        for k in range(n): fat[start + k] = start + k + 1 if k + 1 < n else end
    dir_start = nfat; chain(dir_start, dir_sectors)
    starts = []; at = dir_start + dir_sectors
    for n in data_sectors: starts.append(at); chain(at, n); at += n
    def entry(name, kind, start, size, child=free, right=free):
        raw = name.encode('utf-16-le') + b'\0\0'
        assert len(raw) <= 64   # 31 characters at most
        return (raw.ljust(64, b'\0') + struct.pack('<HBBIII', len(raw), kind, 1, free, right, child) + b'\0' * 36
                + struct.pack('<III', start, size, 0))
    dirs = entry('Root Entry', 5, end, 0, child=1 if items else free)
    for i, (name, body) in enumerate(items):
        dirs += entry(name, 2, starts[i], len(body), right=i + 2 if i + 1 < len(items) else free)
    dirs = dirs.ljust(dir_sectors * ss, b'\0')
    head = (b'\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1' + b'\0' * 16 + struct.pack('<HHHHH', 0x3E, 3, 0xFFFE, 9, 6) + b'\0' * 6
            + struct.pack('<IIIIIIIII', 0, nfat, dir_start, 0, 4096, end, 0, end, 0))
    head += b''.join(struct.pack('<I', i if i < nfat else free) for i in range(109))
    assert len(head) == 512
    body = b''.join(struct.pack('<I', x) for x in fat) + dirs + b''.join(b.ljust(n * ss, b'\0') for (_, b), n in zip(items, data_sectors))
    return head + body


def redist_2005(mfc=None, arch=32):
    """vcredist_x86.exe shaped like Microsoft's: exe -> cab{vcredist.msi, vcredis1.cab} -> msi{.msm streams} -> msm{cab} -> DLLs."""
    mfc = mfc or dll('MFC80.DLL', arch=arch, imports=('kernel32.dll', 'msvcr80.dll'))
    inner = stored_cab({'nosxs_mfc80.dll.9BAE13A2_E7AF': mfc, 'manifest.8.0.50727.6195.9BAE13A2': b'<assembly/>' * 50,
                        'mfcm80.dll.8.0.50727.6195.9BAE13A2': dll('MFCM80.DLL', arch=arch, seed=2)})
    msm = cfb({'MergeModule.CABinet': inner, '_Tables': b'\0' * 4096})
    crt = cfb({'MergeModule.CABinet': stored_cab({'msvcr80.dll.8.0.50727': dll('MSVCR80.dll', arch=arch, seed=3)}), 'x': b'\1' * 4096})
    msi = cfb({'_14248_VC80_MFC_x86.msm': msm, '_14241_VC80_CRT_x86.msm': crt, '!_StringData': b'\2' * 5000})
    outer = stored_cab({'vcredis1.cab': stored_cab({'FL_msdia71_dll': b'\3' * 9000}), 'vcredist.msi': msi})
    return exe() + b'\0' * 777 + outer + b'\0' * 100


class VcRedistTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.exe = Path(cls.tmp.name) / 'vcredist'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'), '-idirafter', str(ROOT / 'third_party/libmspack/mspack'),
                        *[str(ROOT / s) for s in SOURCES], '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))

    def run_tool(self, *args):
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        out = json.loads(r.stdout)
        self.assertEqual(out['memory'], 0, out)
        return out

    def test_nested_2005_layout_by_export_name_and_machine(self):
        mfc = dll('MFC80.DLL', imports=('kernel32.dll', 'msvcr80.dll'))
        inst = self.work / 'vcredist_x86.exe'; inst.write_bytes(redist_2005(mfc))
        out = self.work / 'out'; out.mkdir()
        r = self.run_tool('extract', inst, 32, out, self.work / 'w', 'mfc80.dll', 'mfcm80.dll', 'missing.dll')
        self.assertEqual((r['written'], r['found']), (2, 3), r)
        self.assertGreaterEqual(r['containers'], 5)                      # exe cab, msi, msm, inner cab (+ CRT msm)
        self.assertEqual((out / 'mfc80.dll').read_bytes(), mfc)
        self.assertEqual(sorted(p.name for p in out.iterdir()), ['mfc80.dll', 'mfcm80.dll'])
        self.assertEqual([p.name for p in (self.work / 'w').iterdir()], [])   # temporary files removed
        # The other machine: nothing. An existing file is kept (found, not written).
        r = self.run_tool('extract', inst, 64, out, self.work / 'w', 'mfc80.dll')
        self.assertEqual((r['written'], r['found']), (0, 0))
        (out / 'mfc80.dll').write_bytes(b'mine')
        r = self.run_tool('extract', inst, 32, out, self.work / 'w', 'mfc80.dll')
        self.assertEqual((r['written'], r['found']), (0, 1))
        self.assertEqual((out / 'mfc80.dll').read_bytes(), b'mine')

    def test_many_small_files_do_not_use_up_the_file_limit(self):
        """VC++ 2015-2022 (WiX Burn): ~17,000 small XML manifests in nested cabinets came before the cabinet with mfc140.dll and
        used up the 20,000-file limit. Files under 4 KiB are skipped without being unpacked or counted."""
        manifests = stored_cab({f'm{i}.xml': b'<Update/>' * 20 for i in range(21000)})
        mfc = dll('mfc140.dll', arch=64)
        bundle = exe(arch=64) + stored_cab({'a1': manifests, 'a11': stored_cab({'mfc140.dll_amd64': mfc})})
        inst = self.work / 'vc_redist.x64.exe'; inst.write_bytes(bundle)
        out = self.work / 'out'; out.mkdir()
        r = self.run_tool('extract', inst, 64, out, self.work / 'w', 'mfc140.dll')
        self.assertEqual((r['written'], r['found']), (1, 1), r)
        self.assertEqual((out / 'mfc140.dll').read_bytes(), mfc)

    def test_damaged_containers_write_nothing_and_do_not_crash(self):
        good = redist_2005()
        out = self.work / 'out'; out.mkdir()
        # Cut short: the stored test cabinets stay visible as raw bytes, so a DLL before the cut may still be found whole.
        for i, cut in enumerate((len(good) // 2, len(good) - 3000, 900)):
            inst = self.work / f'vcredist_{i}.exe'; inst.write_bytes(good[:cut])
            r = self.run_tool('extract', inst, 32, out, self.work / 'w', 'mfc80.dll')
            self.assertIn(r['written'], (0, 1))
            if r['written']: self.assertEqual((out / 'mfc80.dll').read_bytes()[:2], b'MZ'); (out / 'mfc80.dll').unlink()
        self.assertEqual(self.run_tool('extract', self.work / 'vcredist_2.exe', 32, out, self.work / 'w', 'mfc80.dll')['written'], 0)
        # A compound file whose FAT points everywhere (chains into themselves, sectors past the end).
        bad = bytearray(cfb({'MergeModule.CABinet': stored_cab({'a': dll('MFC80.DLL')})}))
        for k in range(512, 1024, 4): struct.pack_into('<I', bad, k, (k * 7) % 0xFFFF)
        inst = self.work / 'vc_red.msi'; inst.write_bytes(bytes(bad))
        self.assertEqual(self.run_tool('extract', inst, 32, out, self.work / 'w', 'mfc80.dll')['written'], 0)

    def game(self, imports=('kernel32.dll', 'MFC80.DLL', 'msvcr80.dll'), installer=True, beside=()):
        root = Path(tempfile.mkdtemp(dir=self.work)) / 'game'; (root / 'bin').mkdir(parents=True)
        program = root / 'bin' / 'FahrenheitSub.exe'; program.write_bytes(exe(imports=imports))
        for name, body in beside: (root / 'bin' / name).write_bytes(body)
        if installer:
            d = root / '_CommonRedist' / 'vcredist' / '2005'; d.mkdir(parents=True)
            (d / 'vcredist_x86.exe').write_bytes(redist_2005())
        builtin = self.work / 'i386-windows'; builtin.mkdir(exist_ok=True)
        for n in ('ntdll.dll', 'kernel32.dll', 'msvcr80.dll', 'msvcrt.dll'): (builtin / n).write_bytes(b'w')
        return root, program, builtin

    def test_prepare_writes_the_missing_dll_once(self):
        root, program, builtin = self.game(beside=[('helper.dll', dll('HELPER.DLL', imports=('kernel32.dll', 'mfcm80.dll')))])
        work = root / '.ps5steam' / 'vcredist'; (root / '.ps5steam').mkdir()
        r = self.run_tool('prepare', root, program, builtin, work)
        self.assertEqual((r['result'], r['files'], r['missing'], r['installers']), (EXTRACTED, 2, 2, 1), r)
        self.assertTrue((root / 'bin' / 'mfc80.dll').is_file() and (root / 'bin' / 'mfcm80.dll').is_file())
        r = self.run_tool('prepare', root, program, builtin, work)
        self.assertEqual(r['result'], NOT_NEEDED)                       # everything there now

    def test_nothing_missing_no_installer_and_not_in_installer(self):
        root, program, builtin = self.game(imports=('kernel32.dll', 'msvcr80.dll'))
        self.assertEqual(self.run_tool('prepare', root, program, builtin, self.work / 'w')['result'], NOT_NEEDED)
        root, program, builtin = self.game(installer=False)
        r = self.run_tool('prepare', root, program, builtin, self.work / 'w')
        self.assertEqual((r['result'], r['missing']), (NO_INSTALLER, 1))
        self.assertFalse((root / 'bin' / 'mfc80.dll').exists())

    def test_fruitless_search_is_stamped_until_something_changes(self):
        root, program, builtin = self.game(imports=('kernel32.dll', 'Qt5Core.dll'))
        work = root / 'w'
        r = self.run_tool('prepare', root, program, builtin, work)
        self.assertEqual((r['result'], r['missing'], r['files']), (NOT_IN_INSTALLER, 1, 0), r)
        self.assertEqual(self.run_tool('prepare', root, program, builtin, work)['result'], UNCHANGED)
        program.write_bytes(exe(imports=('kernel32.dll', 'Qt5Core.dll', 'MFC80.DLL')))   # a new missing name: searched again
        r = self.run_tool('prepare', root, program, builtin, work)
        self.assertEqual((r['result'], r['files']), (EXTRACTED, 1), r)

    def test_without_builtin_folder_only_mfc_counts(self):
        root, program, _ = self.game(imports=('kernel32.dll', 'MFC80.DLL', 'd3d9.dll'))
        r = self.run_tool('prepare', root, program, '-', self.work / 'w')
        self.assertEqual((r['result'], r['missing'], r['files']), (EXTRACTED, 1, 1), r)

    def test_found_dlls_go_to_the_shared_pool_which_then_serves_other_games(self):
        """M1 (docs/RUNTIME_INTEGRATION_19.md): with the redist pool (capability base_layers) every DLL found in an installer
        is also added to <prospero>/redist/windows/syswow64 (x86) in lower case; a game whose missing names the pool already
        has needs no installer (the profile names the pool as a base layer); Wine's builtins never go to the pool."""
        pool = self.work / 'redist' / 'windows'
        root, program, builtin = self.game(beside=[('helper.dll', dll('HELPER.DLL', imports=('kernel32.dll', 'mfcm80.dll')))])
        r = self.run_tool('prepare-pool', root, program, builtin, root / 'w', pool)
        self.assertEqual((r['result'], r['files'], r['pooled'], r['memory']), (EXTRACTED, 2, 2, 0), r)
        self.assertEqual(sorted(p.name for p in (pool / 'syswow64').iterdir()), ['mfc80.dll', 'mfcm80.dll'])
        self.assertEqual((pool / 'syswow64' / 'mfc80.dll').read_bytes(), (root / 'bin' / 'mfc80.dll').read_bytes())
        other, program2, builtin = self.game(installer=False)          # another game without the installer
        r = self.run_tool('prepare-pool', other, program2, builtin, other / 'w', pool)
        self.assertEqual((r['result'], r['missing'], r['pooled']), (NOT_NEEDED, 0, 0), r)
        r = self.run_tool('prepare', other, program2, builtin, other / 'w')  # without the pool: still missing
        self.assertEqual((r['result'], r['missing']), (NO_INSTALLER, 1))


if __name__ == '__main__':
    unittest.main()
