"""Windows Installer packages and WiX Burn bundles installed into a prefix without running them (src/msi_package.c,
src/burn_bundle.c, src/redist_install.c, docs/MSI_PACKAGE.md, PEERS 2026-11-16 item C38). Fixtures are written by
tests/msi_fixture.py (compound files v3/v4 with mini stream, DIFAT and fragmented chains; MSI string pool with 2/3-byte
references and a long string; stored and MSZIP cabinets; Burn bundles with and without a ".wixburn" section). Covers the
compound file reader, tables, conditions, the install plan (folders, features, components, files from embedded / external
cabinets and uncompressed sources, GAC and per-user files left out, Wine builtins and existing files kept), registry values
(both views, HKCU, HKCR, dword, expandable, binary, PATH), Burn packages, Run Process classification, stamps, the way back,
and damaged inputs (fuzz-ish mutations) under ASan/UBSan with every managed byte freed."""
import json
import os
from pathlib import Path
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tests'))
import msi_fixture as fx  # noqa: E402
import make_test_pe as mk  # noqa: E402

ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SOURCES = ['tests/msi_package_harness.c', 'src/msi_package.c', 'src/burn_bundle.c', 'src/redist_install.c', 'src/physx_redist.c', 'src/cab_view.c',
           'src/memory_budget.c', 'src/runtime_prospero.c', 'src/app_paths.c', 'src/steam_vdf.c', 'src/steam_wire.c', 'src/steam_artwork.c',
           'src/mspack_cabd.c', 'src/mspack_lzxd.c', 'src/mspack_mszipd.c', 'src/mspack_qtmd.c', 'src/mspack_system.c']
HIVE = 'WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n#arch=win64\n\n[Software] 1700000000\n\n' \
       '[System\\\\CurrentControlSet\\\\Control\\\\Session Manager\\\\Environment] 1700000000\n' \
       '"PATH"=str(2):"C:\\\\windows\\\\system32;C:\\\\windows"\n"TEMP"=str(2):"C:\\\\temp"\n'
CODE = '{11111111-2222-3333-4444-555555555555}'
GAME_WIN = 'Z:\\data\\ps5pcgamelauncher\\games\\steam-1'
MSI, EXE, COVERED, NOT_RUN = 0, 1, 2, 3


def package(cab_name='#media1.cab', compress=0, fragment=False, ss=512, sizes=None, long_refs=False, extra_rows=True):
    """A package shaped like a vendor redistributable: files under Program Files (x86), SysWOW64, System32, a per-user folder,
    a GAC assembly, a disabled and a conditionally enabled feature, a 32-bit and a 64-bit component, a component that only
    installs on 32-bit Windows, registry values of every kind, PATH, a custom action. Returns (msi bytes, cabinet bytes,
    {target: bytes})."""
    body = {'f_core': b'C' * 5000, 'f_sys': b'S' * 4100, 'f_sys64': b'6' * 700, 'f_cfg': b'K' * 90, 'f_user': b'U' * 80,
            'f_gac': b'G' * 120, 'f_loop': b'L' * 10, 'f_x86only': b'X' * 33, 'f_opt': b'O' * 55, 'f_builtin': b'B' * 66, 'f_kept': b'N' * 77}
    m = fx.Msi(long_refs=long_refs)
    m.table('Property', [('ProductCode', CODE), ('ProductName', 'Demo Runtime'), ('ProductVersion', '2.5.1'), ('Manufacturer', 'Vendor'),
                         ('INSTALLLEVEL', '3'), ('ALLUSERS', '2'), ('CustomDir', 'C:\\Custom\\Place\\')])
    m.table('Directory', [('TARGETDIR', None, 'SourceDir'), ('ProgramFilesFolder', 'TARGETDIR', '.'), ('VendorDir', 'ProgramFilesFolder', 'VENDOR~1|Vendor Inc'),
                          ('AppDir', 'VendorDir', 'RUNTIME|Runtime:SRC|Source Runtime'), ('SystemFolder', 'TARGETDIR', '.'), ('System64Folder', 'TARGETDIR', '.'),
                          ('AppDataFolder', 'TARGETDIR', '.'), ('UserDir', 'AppDataFolder', 'Vendor'), ('CustomDir', 'TARGETDIR', 'ignored'),
                          ('Loop1', 'Loop2', 'a'), ('Loop2', 'Loop1', 'b')])
    m.table('Feature', [('Main', None, 'Main', None, 1, 1, None, 0), ('Child', 'Main', 'Child', None, 1, 2, None, 0),
                        ('Off', None, 'Off', None, 1, 0, None, 0), ('Later', None, 'Later', None, 1, 200, None, 0),
                        ('UnderOff', 'Off', 'x', None, 1, 1, None, 0)])
    m.table('Condition', [('Later', 1, 'VersionNT64 AND NOT Installed'), ('Main', 0, 'Bogus = "1"')])
    m.table('FeatureComponents', [('Main', 'C_core'), ('Main', 'C_sys'), ('Child', 'C_sys64'), ('Main', 'C_user'), ('Main', 'C_gac'),
                                  ('Main', 'C_x86only'), ('Later', 'C_opt'), ('Off', 'C_never'), ('UnderOff', 'C_never2'), ('Main', 'C_custom'), ('Main', 'C_loop')])
    m.table('Component', [('C_core', '{A}', 'AppDir', 0, None, 'f_core'), ('C_sys', '{B}', 'SystemFolder', 0, None, 'f_sys'),
                          ('C_sys64', '{C}', 'System64Folder', 0x100, 'VersionNT64', 'f_sys64'), ('C_user', '{D}', 'UserDir', 0, None, 'f_user'),
                          ('C_gac', '{E}', 'AppDir', 0, None, 'f_gac'), ('C_x86only', '{F}', 'AppDir', 0, 'NOT VersionNT64', 'f_x86only'),
                          ('C_opt', '{G}', 'AppDir', 0, '((', 'f_opt'), ('C_never', '{H}', 'AppDir', 0, None, None),
                          ('C_never2', '{I}', 'AppDir', 0, None, None), ('C_loop', '{L}', 'Loop1', 0, None, 'f_loop'), ('C_custom', '{J}', 'CustomDir', 0, None, 'f_cfg')])
    sz = dict((k, len(v)) for k, v in body.items())
    sz.update(sizes or {})
    files = [('f_core', 'C_core', 'core.dll', 1), ('f_sys', 'C_sys', 'vendorrt.dll', 2), ('f_sys64', 'C_sys64', 'vendorrt64.dll', 3),
             ('f_cfg', 'C_custom', 'settings.ini', 4), ('f_user', 'C_user', 'user.dat', 5), ('f_gac', 'C_gac', 'Vendor.Managed.dll', 6), ('f_loop', 'C_loop', 'loop.dat', 6),
             ('f_x86only', 'C_x86only', 'x86.dll', 7), ('f_opt', 'C_opt', 'optional.dat', 8), ('f_builtin', 'C_sys', 'kernel32.dll', 9),
             ('f_kept', 'C_sys', 'kept.dll', 10)]
    m.table('File', [(k, c, n, sz[k], None, None, None, s) for k, c, n, s in files])
    m.table('Media', [(1, 10, None, cab_name, None, None)])
    m.table('MsiAssembly', [('C_gac', 'Main', 'f_gac', None, 0)])
    m.table('Registry', [
        ('r1', 2, 'Software\\Vendor\\Runtime', 'InstallDir', '[AppDir]', 'C_core'),           # 32-bit component: Wow6432Node
        ('r2', 2, 'Software\\Vendor\\Runtime', 'Version', '#251', 'C_core'),
        ('r3', 2, 'Software\\Vendor\\Runtime64', 'Core', '[#f_sys64]', 'C_sys64'),          # 64-bit component: native view
        ('r4', 1, 'Software\\Vendor\\User', 'Seen', '#1', 'C_core'),                        # HKCU -> user.reg
        ('r5', 0, 'CLSID\\{0000-1}', 'ThreadingModel', 'Both', 'C_core'),                   # HKCR -> Software\Classes\Wow6432Node
        ('r6', -1, 'Software\\Vendor\\Runtime', 'Expand', '#%[%SystemRoot]\\x;[ProductVersion]', 'C_core'),
        ('r7', 2, 'Software\\Vendor\\Runtime', 'Blob', '#x0aFF10', 'C_core'),
        ('r8', 2, 'Software\\Vendor\\Runtime', 'Multi', 'a[~]b', 'C_core'),                 # multi-string: skipped
        ('r9', 2, 'Software\\Vendor\\Runtime', None, 'default', 'C_core'),                  # default value
        ('r10', 2, 'Software\\Vendor\\Empty', '+', None, 'C_core'),                         # the key alone
        ('r11', 3, 'S-1-5-18\\Software\\X', 'a', 'b', 'C_core'),                            # HKU: skipped
        ('r12', 2, 'Software\\Vendor\\Never', 'a', 'b', 'C_never'),                         # unselected component
        ('r13', 2, 'Software\\Vendor\\Runtime', 'Hash', '##literal', 'C_core'),
        ('r14', 2, 'Software\\Vendor\\Runtime', 'Version', '#252', 'C_core'),               # a later row of one name wins
    ])
    m.table('Environment', [('e1', '*=-PATH', '[~];[AppDir]', 'C_core'), ('e2', '=-PATH', '[AppDir]x;[~]', 'C_core'),
                            ('e3', '*=-OTHER', '1', 'C_core')])
    m.table('CustomAction', [('ca1', 51, 'X', 'y'), ('ca2', 1, 'dll', 'Entry')])
    m.table('SelfReg', [('f_core', None)])
    cab = fx.stored_cab({k: (body[k] if k != 'f_sys' else body[k]) for k in body}, compress=compress)
    extra = [('media1.cab', cab)] if cab_name.startswith('#') else []
    targets = {'Program Files (x86)/Vendor Inc/Runtime/core.dll': body['f_core'], 'windows/syswow64/vendorrt.dll': body['f_sys'],
               'windows/system32/vendorrt64.dll': body['f_sys64'], 'Custom/Place/settings.ini': body['f_cfg'],
               'Program Files (x86)/Vendor Inc/Runtime/optional.dat': body['f_opt']}
    return m.build(extra=extra, ss=ss, fragment=fragment), cab, targets


class MsiPackageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.exe = Path(cls.tmp.name) / 'msi'
        r = subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=undefined', '-DAPP_PATHS_TEST', '-I', str(ROOT / 'src'), '-idirafter',
                            str(ROOT / 'third_party/libmspack/mspack'), *[str(ROOT / s) for s in SOURCES], '-o', str(cls.exe)],
                           capture_output=True, text=True)
        assert r.returncode == 0, r.stderr[-3000:]

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))

    def run_tool(self, *args, memory=True):
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        out = json.loads(r.stdout)
        if memory:
            self.assertEqual(out['memory'], 0, out)
        return out

    def prefix(self, name='pfx'):
        p = self.work / name
        (p / 'drive_c/windows/syswow64').mkdir(parents=True)
        (p / 'drive_c/windows/system32').mkdir(parents=True)
        (p / 'drive_c/program files (x86)').mkdir(parents=True)      # another case than the package's: matched, not doubled
        (p / 'drive_c/windows/syswow64/KEPT.DLL').write_bytes(b'mine')
        (p / 'system.reg').write_text(HIVE)
        return p

    def builtins(self):
        b32, b64 = self.work / 'i386-windows', self.work / 'x86_64-windows'
        b32.mkdir(); b64.mkdir()
        (b32 / 'kernel32.dll').write_bytes(b'w'); (b64 / 'kernel32.dll').write_bytes(b'w')
        return b32, b64

    def install(self, msi, pfx, beside='-', b32='-', b64='-', offset=0, dry=False):
        return self.run_tool('install', msi, offset, pfx, self.work / 'w', beside, b32, b64, *(['dry'] if dry else []))

    # ---- compound file ----
    def test_compound_file_streams_mini_regular_v4_fragmented_difat(self):
        small, big, huge = b'm' * 100, bytes(range(256)) * 40, os.urandom(7_400_000)
        for ss, frag in ((512, False), (512, True), (4096, False), (4096, True)):
            f = self.work / f'c{ss}{frag}.bin'
            f.write_bytes(fx.cfb([('small', small), ('big', big), (fx.stream_name('_Tables', True), b'')], ss=ss, fragment=frag))
            out = self.run_tool('cfb', f, 0)
            self.assertEqual(out['rc'], 0, out)
            self.assertEqual(sorted(out['streams']), ['!_Tables', 'big', 'small'])
            self.assertEqual(out['streams']['small']['size'], 100)
            self.assertEqual(out['streams']['big']['size'], len(big))
            self.assertEqual(out['streams']['big']['contiguous'], int(not frag))
            self.assertEqual(out['streams']['small']['contiguous'], 0)      # a mini stream is never a file view
        # more than 109 FAT sectors: the DIFAT chain
        f = self.work / 'difat.bin'; f.write_bytes(fx.cfb([('huge', huge)]))
        out = self.run_tool('cfb', f, 0)
        self.assertEqual((out['rc'], out['streams']['huge']['size'], out['streams']['huge']['read']), (0, len(huge), 0), out)
        # at an offset (a package a setup program carries)
        f = self.work / 'offset.bin'; f.write_bytes(b'MZ' + b'\0' * 999 + fx.cfb([('small', small)]))
        self.assertEqual(self.run_tool('cfb', f, 1001)['streams']['small']['size'], 100)
        self.assertNotEqual(self.run_tool('cfb', f, 0)['rc'], 0)

    def test_packed_stream_names_and_tables(self):
        msi, _, _ = package()
        f = self.work / 'p.msi'; f.write_bytes(msi)
        out = self.run_tool('cfb', f, 0)
        for name in ('!_StringPool', '!_StringData', '!_Columns', '!File', '!Registry', 'media1.cab'):
            self.assertIn(name, out['streams'])
        t = self.run_tool('table', f, 'File')
        self.assertEqual(t['columns'][:4], ['File', 'Component_', 'FileName', 'FileSize'])
        self.assertEqual(t['rows'][0][:4], ['f_core', 'C_core', 'core.dll', 5000])
        self.assertIsNone(t['rows'][0][4])                                      # a null string cell
        t = self.run_tool('table', f, 'Registry')
        self.assertIn([None if v is None else v for v in ['r6', -1, 'Software\\Vendor\\Runtime', 'Expand', '#%[%SystemRoot]\\x;[ProductVersion]', 'C_core']], t['rows'])
        self.assertEqual(self.run_tool('table', f, 'NoSuchTable')['rows'], [])

    def test_three_byte_string_references_and_long_string(self):
        m = fx.Msi(long_refs=True)
        long_value = 'L' * 70000
        m.table('Property', [('Big', long_value), ('ProductCode', CODE)])
        f = self.work / 'l.msi'; f.write_bytes(m.build())
        t = self.run_tool('table', f, 'Property')
        self.assertEqual(t['rows'], [['Big', long_value], ['ProductCode', CODE]])

    def test_conditions(self):
        cases = [('', 1), ('VersionNT64', 1), ('NOT VersionNT64', 0), ('Missing', 0), ('A = "x"', 1), ('A = "X"', 0), ('A ~= "X"', 1),
                 ('N >= 600', 1), ('N < 600', 0), ('N = "601"', 1), ('A = 1', 0), ('A <> 1', 1), ('Z = ""', 1),
                 ('(A = "x" OR B) AND NOT (N < 5)', 1), ('A XOR N', 0), ('A EQV N', 1), ('Missing IMP A', 1), ('W >< "orl"', 1),
                 ('W << "hel"', 1), ('W >> "rld"', 1), ('W ~>> "RLD"', 1), ('M >< 4', 1), ('M << 1', 1), ('M >> 5', 1),
                 ('%PATH', 0), ('$Comp = 3', 0), ('-5 < 0', 1), ('Installed', 0), ('not A', 0), ('A and', -1), ('(A', -1),
                 ('"open', -1), ('A ~ B', -1), ('NOT ' * 40 + 'A', -1), ('(' * 40 + 'A' + ')' * 40, -1), ('A = "x" junk', -1),
                 # Burn's version literals (review): v6.1 = 601 = 64-bit Windows 7 here
                 ('VersionNT64 >= v6.1', 1), ('VersionNT64 >= v6.2', 0), ('VersionNT64 < v10.0', 1), ('VersionNT64 = v6.1.7601', 1),
                 ('NOT VersionNT64 >= v6.2', 1), ('Missing = v6.1', 0), ('v6', 0), ('v6.', 0)]
        props = ['A=x', 'B=1', 'N=601', 'W=helloworld', 'M=65541', 'VersionNT64=601', 'Z=']
        for text, want in cases:
            self.assertEqual(self.run_tool('cond', text, *props)['value'], want, text)

    # ---- the install ----
    def check_installed(self, pfx, targets):
        for rel, body in targets.items():
            self.assertEqual((pfx / 'drive_c' / rel).read_bytes(), body, rel)
        drive = pfx / 'drive_c'
        self.assertEqual(sorted(p.name for p in drive.iterdir()), ['Custom', 'program files (x86)', 'windows'])   # existing case kept
        self.assertFalse((drive / 'program files (x86)/Vendor Inc/Runtime/x86.dll').exists())
        self.assertFalse((drive / 'program files (x86)/Vendor Inc/Runtime/Vendor.Managed.dll').exists())   # GAC
        self.assertEqual((drive / 'windows/syswow64/KEPT.DLL').read_bytes(), b'mine')
        self.assertFalse(any(p.name.endswith('.ps5pcgl-tmp') for p in drive.rglob('*')))

    def test_install_plan_files_and_registry(self):
        msi, _, targets = package()
        f = self.work / 'p.msi'; f.write_bytes(msi)
        pfx = self.prefix(); b32, b64 = self.builtins()
        dry = self.install(f, pfx, b32=b32, b64=b64, dry=True)
        self.assertEqual((dry['rc'], dry['files'], dry['planned_files']), (0, 0, 7), dry)
        self.assertFalse((pfx / 'drive_c/Custom').exists())
        out = self.install(f, pfx, b32=b32, b64=b64)
        self.assertEqual(out['rc'], 0, out)
        self.assertEqual((out['files'], out['kept'], out['builtin']), (5, 1, 1), out)
        # per-user folder and a Directory loop (Loop1 <-> Loop2): not placeable
        self.assertEqual((out['per_user_files'], out['assembly_files'], out['custom_actions'], out['self_reg'], out['cabinets']), (2, 1, 2, 1, 1))
        self.check_installed(pfx, {k.replace('Program Files (x86)', 'program files (x86)'): v for k, v in targets.items()})
        self.assertFalse((pfx / 'drive_c/windows/syswow64/kernel32.dll').exists())   # Wine's builtin stays Wine's
        listed = out['targets'].split('\n')
        self.assertIn('windows/syswow64/kept.dll', listed)
        self.assertIn('Program Files (x86)/Vendor Inc/Runtime/core.dll', listed)
        reg = (pfx / 'system.reg').read_text()
        self.assertIn('[Software\\\\Wow6432Node\\\\Vendor\\\\Runtime]', reg)
        self.assertIn('"InstallDir"="C:\\\\Program Files (x86)\\\\Vendor Inc\\\\Runtime\\\\"', reg)
        self.assertIn('"Version"=dword:000000fc', reg)                       # r14 over r2
        self.assertNotIn('dword:000000fb', reg)
        self.assertIn('"Expand"=str(2):"\\\\x;2.5.1"', reg)
        self.assertIn('"Blob"=hex:0a,ff,10', reg)
        self.assertIn('"Hash"="#literal"', reg)
        self.assertNotIn('Multi', reg)
        self.assertIn('[Software\\\\Vendor\\\\Runtime64]', reg)
        self.assertIn('"Core"="C:\\\\windows\\\\system32\\\\vendorrt64.dll"', reg)
        self.assertIn('[Software\\\\Classes\\\\Wow6432Node\\\\CLSID\\\\{0000-1}]', reg)
        self.assertIn('[Software\\\\Wow6432Node\\\\Vendor\\\\Empty]', reg)
        self.assertNotIn('Never', reg)
        # a package with a 64-bit component is a 64-bit package: its Uninstall key is in the native view
        self.assertIn(f'[Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\{CODE}]', reg)
        self.assertIn('"DisplayName"="Demo Runtime"', reg)
        self.assertIn('"PATH"=str(2):"C:\\\\windows\\\\system32;C:\\\\windows;C:\\\\Program Files (x86)\\\\Vendor Inc\\\\Runtime\\\\"', reg)
        self.assertIn('"TEMP"=str(2):"C:\\\\temp"', reg)                       # other values of the key stay
        self.assertEqual(out['path_entries'], 1)
        self.assertGreaterEqual(out['skipped_registry'], 4)                   # multi, HKU, "=-PATH" (not machine), OTHER
        if out['default_values']:
            self.assertIn('@="default"', reg)
        user = (pfx / 'user.reg').read_text()
        self.assertIn('[Software\\\\Vendor\\\\User]', user)
        self.assertIn('"Seen"=dword:00000001', user)
        # again: every file is kept, nothing duplicated
        again = self.install(f, pfx, b32=b32, b64=b64)
        self.assertEqual((again['rc'], again['files'], again['kept']), (0, 0, 6), again)
        reg2 = (pfx / 'system.reg').read_text()
        self.assertEqual(reg2.count('[Software\\\\Wow6432Node\\\\Vendor\\\\Runtime]'), 1)
        self.assertEqual(reg2.count('Vendor Inc\\\\Runtime\\\\"'), 2)        # InstallDir + PATH, PATH entry not added twice

    def test_mszip_fragmented_v4_external_and_uncompressed(self):
        pfx = self.prefix()
        msi, _, targets = package(compress=1, fragment=True, ss=4096)
        f = self.work / 'z.msi'; f.write_bytes(msi)
        out = self.install(f, pfx)
        self.assertEqual((out['rc'], out['files']), (0, 6), out)                # no builtin dir given: kernel32 is a file too
        for rel, body in targets.items():
            self.assertEqual((pfx / 'drive_c' / rel.replace('Program Files (x86)', 'program files (x86)')).read_bytes(), body)
        self.assertEqual(list((self.work / 'w').iterdir()), [])                  # the stream copy is removed
        # an external cabinet beside the package (any case)
        pfx2 = self.prefix('pfx2')
        msi, cab, targets = package(cab_name='Data1.cab')
        side = self.work / 'side'; side.mkdir()
        (side / 'p.msi').write_bytes(msi)
        out = self.install(side / 'p.msi', pfx2, beside=side)
        self.assertEqual((out['rc'], out['error']), (-1, 2), out)               # ENOENT: no cabinet
        (side / 'DATA1.CAB').write_bytes(cab)
        out = self.install(side / 'p.msi', pfx2, beside=side)
        self.assertEqual((out['rc'], out['files']), (0, 6), out)
        # uncompressed files: no cabinet, the source tree of the Directory table beside the package
        m = fx.Msi()
        m.table('Property', [('ProductCode', CODE)])
        m.table('Directory', [('TARGETDIR', None, 'SourceDir'), ('ProgramFilesFolder', 'TARGETDIR', '.:PFiles'), ('D', 'ProgramFilesFolder', 'Tool:Src|Source Tool')])
        m.table('Feature', [('F', None, 'F', None, 1, 1, None, 0)])
        m.table('FeatureComponents', [('F', 'C')])
        m.table('Component', [('C', '{X}', 'D', 0, None, 'a')])
        m.table('File', [('a', 'C', 'A.TXT|readme.txt', 6, None, None, 0x2000, 1)])
        m.table('Media', [(1, 1, None, None, None, None)])
        img = self.work / 'image'; (img / 'pfiles/source tool').mkdir(parents=True)
        (img / 'plain.msi').write_bytes(m.build()); (img / 'pfiles/source tool/README.TXT').write_bytes(b'hello!')
        pfx3 = self.prefix('pfx3')
        out = self.install(img / 'plain.msi', pfx3, beside=img)
        self.assertEqual((out['rc'], out['files']), (0, 1), out)
        self.assertEqual((pfx3 / 'drive_c/program files (x86)/Tool/readme.txt').read_bytes(), b'hello!')

    def test_size_mismatch_and_missing_member_install_no_registry(self):
        pfx = self.prefix()
        msi, _, _ = package(sizes={'f_core': 4999})
        f = self.work / 'bad.msi'; f.write_bytes(msi)
        out = self.install(f, pfx)
        self.assertEqual((out['rc'], out['error'], out['size_mismatch']), (-1, 5, 1), out)   # EIO
        self.assertFalse((pfx / 'drive_c/program files (x86)/Vendor Inc/Runtime/core.dll').exists())
        self.assertNotIn('Vendor', (pfx / 'system.reg').read_text())          # a half-installed package gets no registry
        # an embedded cabinet stream that is missing
        m = fx.Msi()
        m.table('Directory', [('TARGETDIR', None, 'SourceDir')]); m.table('Feature', [('F', None, 'F', None, 1, 1, None, 0)])
        m.table('FeatureComponents', [('F', 'C')]); m.table('Component', [('C', '{X}', 'TARGETDIR', 0, None, 'a')])
        m.table('File', [('a', 'C', 'a.txt', 6, None, None, None, 1)]); m.table('Media', [(1, 1, None, '#gone.cab', None, None)])
        f = self.work / 'gone.msi'; f.write_bytes(m.build())
        self.assertEqual(self.install(f, pfx)['error'], 2)

    def test_not_packages_and_damaged_inputs(self):
        pfx = self.prefix()
        for body in (b'', b'MZ' * 100, b'\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1' + b'\0' * 600, fx.cfb([('x', b'1' * 5000)])):
            f = self.work / 'n.msi'; f.write_bytes(body)
            out = self.install(f, pfx)
            self.assertEqual(out['rc'], -1, out)
            self.assertIn(out['error'], (22, 2), out)
        # a FAT whose chains loop / point past the end; a directory chain into itself
        msi, _, _ = package()
        bad = bytearray(msi)
        for k in range(512, 1024, 4):
            struct.pack_into('<I', bad, k, (k * 7) % 0xFFFF)
        f = self.work / 'loop.msi'; f.write_bytes(bad)
        self.assertEqual(self.install(f, pfx)['rc'], -1)
        # fuzz-ish: truncations, byte flips and rewritten words; never a crash, never a managed byte left
        rnd = random.Random(38)
        for i in range(160):
            m = bytearray(msi)
            kind = i % 4
            if kind == 0:
                m = m[:rnd.randrange(16, len(m))]
            elif kind == 1:
                for _ in range(rnd.randrange(1, 12)):
                    m[rnd.randrange(len(m))] = rnd.randrange(256)
            elif kind == 2:
                for _ in range(rnd.randrange(1, 6)):
                    at = rnd.randrange(0, len(m) - 4) & ~3
                    struct.pack_into('<I', m, at, rnd.choice([0, 1, 0xFFFFFFFE, 0xFFFFFFFF, 0x7FFFFFFF, rnd.randrange(1 << 32)]))
            else:
                at = rnd.randrange(0, 512 - 4) & ~3
                struct.pack_into('<I', m, at, rnd.randrange(1 << 32))
            f = self.work / f'fz{i}.msi'; f.write_bytes(m)
            p = self.work / f'fz{i}'; shutil.copytree(pfx, p)
            out = self.install(f, p)
            self.assertIn(out['rc'], (0, -1), out)
            self.run_tool('cfb', f, 0)
            self.run_tool('table', f, 'File')
            f.unlink(); shutil.rmtree(p)

    # ---- Burn bundles ----
    def bundle(self, signed=False, section=True, wrong_size=False):
        pa, ca, _ = package(cab_name='cab1.cab')
        pb, _, _ = package(cab_name='#media1.cab')
        man = fx.manifest(
            [('MsiPackage', 'PkgA', None, ['pa_msi', 'pa_cab']), ('MsiPackage', 'PkgB', 'VersionNT64 AND NOT Installed', ['pb_msi']),
             ('MsiPackage', 'PkgX86', 'NOT VersionNT64', ['pb_msi']), ('ExePackage', 'Exe1', None, ['exe1'])],
            [('pa_msi', 'packages\\a\\RuntimeA.msi', len(pa), 'embedded', 'a0', 'WixAttachedContainer'),
             ('pa_cab', 'packages\\a\\cab1.cab', len(ca) + (1 if wrong_size else 0), 'embedded', 'a1', 'WixAttachedContainer'),
             ('pb_msi', 'RuntimeB.msi', len(pb), 'embedded', 'a2', 'WixAttachedContainer'),
             ('exe1', 'helper.exe', 10, 'embedded', 'a3', 'WixAttachedContainer')])
        return fx.burn_bundle(man, [{'a0': pa, 'a1': ca, 'a2': pb, 'a3': b'MZhelper!!'}], signed=signed, section=section), pa, ca, pb

    def test_burn_packages(self):
        for signed, section in ((False, True), (True, True), (False, False)):
            data, pa, ca, pb = self.bundle(signed=signed, section=section)
            f = self.work / f'setup{signed}{section}.exe'; f.write_bytes(data)
            out = self.run_tool('burn', f, self.work / f'bw{signed}{section}')
            self.assertEqual(out['rc'], 2, out)
            self.assertEqual(out['detect'], int(section))
            self.assertEqual((out['all'], out['msi'], out['other'], out['skipped']), (4, 3, 1, 1), out)
            self.assertEqual(out['packages'][0], {'id': 'PkgA', 'msi': 'RuntimeA.msi', 'files': {'RuntimeA.msi': len(pa), 'cab1.cab': len(ca)}})
            self.assertEqual(out['packages'][1], {'id': 'PkgB', 'msi': 'RuntimeB.msi', 'files': {'RuntimeB.msi': len(pb)}})
            self.assertEqual(list((self.work / f'bw{signed}{section}').iterdir()), [])   # unpacked folders removed
        data, *_ = self.bundle(wrong_size=True)
        f = self.work / 'wrong.exe'; f.write_bytes(data)
        out = self.run_tool('burn', f, self.work / 'bw')
        self.assertEqual([p['id'] for p in out['packages']], ['PkgB'], out)     # PkgA's cabinet is not the size listed
        self.assertEqual(out['error'], 22)
        # an external payload beside the bundle
        pa, ca, _ = package(cab_name='cab1.cab')
        man = fx.manifest([('MsiPackage', 'Ext', None, ['m', 'c'])],
                          [('m', 'ext\\Ext.msi', len(pa), 'external', 'Ext.msi', None), ('c', 'ext\\cab1.cab', len(ca), 'embedded', 'a0', 'WixAttachedContainer')])
        d = self.work / 'extb'; (d / 'ext').mkdir(parents=True)
        (d / 'setup.exe').write_bytes(fx.burn_bundle(man, [{'a0': ca}])); (d / 'ext/Ext.msi').write_bytes(pa)
        out = self.run_tool('burn', d / 'setup.exe', self.work / 'bw2')
        self.assertEqual(out['packages'], [{'id': 'Ext', 'msi': 'Ext.msi', 'files': {'Ext.msi': len(pa), 'cab1.cab': len(ca)}}], out)
        # not a bundle / damaged bundles
        for i, body in enumerate((mk.make_game(arch=32).build(), data[:len(data) // 2], data[:3000] + b'\0' * 100 + data[3100:])):
            f = self.work / f'nb{i}.exe'; f.write_bytes(body)
            out = self.run_tool('burn', f, self.work / f'nbw{i}')
            self.assertIn(out['rc'], (-1, 0, 1, 2), out)
        rnd = random.Random(381)
        for i in range(60):
            m = bytearray(data)
            for _ in range(rnd.randrange(1, 8)):
                m[rnd.randrange(len(m))] = rnd.randrange(256)
            f = self.work / f'bz{i}.exe'; f.write_bytes(m)
            self.run_tool('burn', f, self.work / f'bzw{i}')
            f.unlink()

    # ---- Run Process entries and the redistributables of a game ----
    SCRIPT = r'''"InstallScript"
{
	"Registry" { "HKEY_LOCAL_MACHINE\\Software\\Game" { "string" { "a" "b" } } }
	"Run Process"
	{
		"XNA"
		{
			"HasRunKey"		"HKEY_LOCAL_MACHINE\\Software\\Valve\\Steam\\Apps\\CommonRedist\\XNA\\4.0"
			"process 1"		"%windir%\\System32\\msiexec.exe"
			"command 1"		"/qn /i \"%INSTALLDIR%\\_CommonRedist\\XNA\\4.0\\xnafx40_redist.msi\""
		}
		"Vendor"		{ "process 1" "%INSTALLDIR%\\_CommonRedist\\Vendor\\Vendor Runtime.msi" "HasRunKey" "HKEY_LOCAL_MACHINE\\Software\\Valve\\Steam\\Apps\\1\\Vendor" }
		"msiexec"		{ "process 1" "msiexec" "command 1" "/i \"%INSTALLDIR%\\redist\\pkg.msi\" /quiet" }
		"VC2010"		{ "process 1" "%INSTALLDIR%\\_CommonRedist\\vcredist\\2010\\vcredist_x86.exe" "command 1" "/q" }
		"DirectX"		{ "process 1" "%INSTALLDIR%\\_CommonRedist\\DirectX\\Jun2010\\DXSETUP.exe" }
		"Bundle"		{ "process 1" "%INSTALLDIR%\\Redist\\Setup.exe" }
		"PhysX"		{ "process 1" "%INSTALLDIR%\\_CommonRedist\\PhysX\\PhysX_9.exe" }
		"Outside"		{ "process 1" "C:\\Windows\\other.exe" }
		"Climb"		{ "process 1" "%INSTALLDIR%\\..\\other.msi" }
		"Token"		{ "process 1" "%USERPROFILE%\\x.msi" }
		"Nothing"		{ "command 1" "/x" }
	}
}
"kvsignatures"
{
	"InstallScript"		"0000"
}
'''

    def test_entries_and_classification(self):
        f = self.work / 'installscript.vdf'; f.write_text(self.SCRIPT)
        out = self.run_tool('entries', f, GAME_WIN)
        got = {e['name']: (e['action'], e['relative']) for e in out['entries']}
        self.assertEqual(got, {'XNA': (COVERED, '_CommonRedist/XNA/4.0/xnafx40_redist.msi'), 'Vendor': (MSI, '_CommonRedist/Vendor/Vendor Runtime.msi'),
                               'msiexec': (MSI, 'redist/pkg.msi'), 'VC2010': (COVERED, '_CommonRedist/vcredist/2010/vcredist_x86.exe'),
                               'DirectX': (COVERED, '_CommonRedist/DirectX/Jun2010/DXSETUP.exe'), 'Bundle': (EXE, 'Redist/Setup.exe'),
                               'PhysX': (EXE, '_CommonRedist/PhysX/PhysX_9.exe'), 'Outside': (NOT_RUN, ''), 'Climb': (NOT_RUN, '')})
        xna = next(e for e in out['entries'] if e['name'] == 'XNA')
        self.assertEqual(xna['has_run_key'], 'HKEY_LOCAL_MACHINE\\Software\\Valve\\Steam\\Apps\\CommonRedist\\XNA\\4.0')
        bad = self.work / 'bad.vdf'; bad.write_text('"InstallScript" { "Run Process" { "x" { "process 1" ')
        self.assertEqual(self.run_tool('entries', bad, GAME_WIN)['rc'], -1)

    def game(self):
        g = self.work / 'game'
        pa, _, _ = package()
        pv, _, _ = package()
        (g / '_CommonRedist/XNA/4.0').mkdir(parents=True)
        (g / '_CommonRedist/XNA/4.0/xnafx40_redist.msi').write_bytes(pa)
        (g / '_CommonRedist/Vendor').mkdir(parents=True)
        (g / '_CommonRedist/Vendor/Vendor Runtime.msi').write_bytes(pv)        # the same package again: installed once
        (g / '_CommonRedist/PhysX').mkdir(parents=True)
        wise = mk.make_game(arch=32).build() + os.urandom(3000) + b'\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1junk' + os.urandom(100)
        m = fx.Msi()
        m.table('Property', [('ProductCode', '{99999999-2222-3333-4444-555555555555}')])
        m.table('Directory', [('TARGETDIR', None, 'SourceDir'), ('ProgramFilesFolder', 'TARGETDIR', '.'), ('P', 'ProgramFilesFolder', 'NVIDIA Corporation')])
        m.table('Feature', [('F', None, 'F', None, 1, 1, None, 0)]); m.table('FeatureComponents', [('F', 'C')])
        m.table('Component', [('C', '{X}', 'P', 0, None, 'a')])
        m.table('File', [('a', 'C', 'PhysXLoader.dll', 5000, None, None, None, 1)]); m.table('Media', [(1, 1, None, '#p.cab', None, None)])
        wise += m.build(extra=[('p.cab', fx.stored_cab({'a': b'P' * 5000}))])
        (g / '_CommonRedist/PhysX/PhysX_9.exe').write_bytes(wise)
        (g / 'Redist').mkdir()
        data, *_ = self.bundle()
        (g / 'Redist/Setup.exe').write_bytes(data)
        (g / 'Redist/unrelated.exe').write_bytes(mk.make_game(arch=32).build())
        m2 = fx.Msi()
        m2.table('Property', [('ProductCode', '{77777777-2222-3333-4444-555555555555}')])
        m2.table('Directory', [('TARGETDIR', None, 'SourceDir'), ('CommonFilesFolder', 'TARGETDIR', '.'), ('Q', 'CommonFilesFolder', 'Scriptless')])
        m2.table('Feature', [('F', None, 'F', None, 1, 1, None, 0)]); m2.table('FeatureComponents', [('F', 'C')])
        m2.table('Component', [('C', '{X}', 'Q', 0, None, 'a')])
        m2.table('File', [('a', 'C', 'only.dat', 10, None, None, None, 1)]); m2.table('Media', [(1, 1, None, '#q.cab', None, None)])
        (g / 'Redist/extra.msi').write_bytes(m2.build(extra=[('q.cab', fx.stored_cab({'a': b'q' * 10}))]))
        (g / 'Redist/vc_red.msi').write_bytes(b'not looked at')
        (g / 'installscript.vdf').write_text(self.SCRIPT)
        (g / 'Binaries').mkdir()
        (g / 'Binaries/Game.exe').write_bytes(mk.make_game(arch=32, imports=('kernel32.dll', 'PhysXLoader.dll')).build())
        return g

    def test_game_redistributables_stamps_and_way_back(self):
        g = self.game(); pfx = self.prefix(); b32, b64 = self.builtins(); prog = g / 'Binaries/Game.exe'
        out = self.run_tool('redist', g, GAME_WIN, pfx, b32, b64, 1, prog)
        self.assertEqual(out['scripts'], 1)
        self.assertEqual(out['entries'], 9, out)
        # Vendor, PhysX (carried package), the bundle's PkgA + PkgB; redist/pkg.msi is missing; Redist/extra.msi is named by no
        # script: a game with scripts gets only what they run (review); covered 3 (VC, DirectX, XNA: Wine Mono's); not run:
        # Outside, Climb
        self.assertEqual((out['covered'], out['not_run']), (3, 2), out)
        self.assertEqual(out['installed'], 4, out)
        self.assertEqual((out['failed'], out['error']), (1, 2), out)             # redist/pkg.msi: ENOENT
        drive = pfx / 'drive_c'
        self.assertEqual((drive / 'program files (x86)/NVIDIA Corporation/PhysXLoader.dll').read_bytes(), b'P' * 5000)
        self.assertFalse((drive / 'program files (x86)/Common Files/Scriptless').exists())
        self.assertTrue((drive / 'program files (x86)/Vendor Inc/Runtime/core.dll').exists())
        reg = (pfx / 'system.reg').read_text()
        self.assertIn('[Software\\\\Wow6432Node\\\\Valve\\\\Steam\\\\Apps\\\\1\\\\Vendor]', reg)
        self.assertIn('"Vendor"=dword:00000001', reg)
        self.assertNotIn('"XNA"=dword', reg)                                  # covered: Steam's marker is not faked
        stamps = sorted(p.suffix for p in (pfx / '.ps5pcgl-msi').iterdir())
        self.assertIn('.done', stamps)
        self.assertNotIn('work', [p.name for p in (pfx / '.ps5pcgl-msi').iterdir()])
        # again: everything already there, nothing unpacked (the bundle's own stamp)
        again = self.run_tool('redist', g, GAME_WIN, pfx, b32, b64, 1, prog)
        self.assertEqual((again['installed'], again['files']), (0, 0), again)
        self.assertEqual(again['already'], 3, again)                         # Vendor, PhysX, the bundle (one stamp)
        # a prefix that lost a file installs that package again
        (drive / 'program files (x86)/NVIDIA Corporation/PhysXLoader.dll').unlink()
        third = self.run_tool('redist', g, GAME_WIN, pfx, b32, b64, 1, prog)
        self.assertEqual((third['installed'], third['files']), (1, 1), third)
        # a setup program without a package is looked into once (".none")
        self.assertFalse(any(p.suffix == '.none' for p in (pfx / '.ps5pcgl-msi').iterdir()))   # every setup program had a package
        # the way back: <game>/.ps5steam/msi-off
        pfx2 = self.prefix('pfx2')
        (g / '.ps5steam').mkdir(); (g / '.ps5steam/msi-off').write_text('')
        off = self.run_tool('redist', g, GAME_WIN, pfx2, b32, b64, 1, prog)
        self.assertEqual((off['rc'], off['packages'], off['scripts']), (0, 0, 0), off)
        self.assertFalse((pfx2 / '.ps5pcgl-msi').exists())

    def test_physx_only_for_a_program_that_needs_the_system_loader(self):
        for case in ('none', 'no_import', 'beside'):
            g = self.game(); pfx = self.prefix(case)
            prog = g / 'Binaries/Game.exe'
            if case == 'no_import':
                prog.write_bytes(mk.make_game(arch=32, imports=('kernel32.dll', 'PhysX3_x86.dll')).build())
            if case == 'beside':
                (g / 'Binaries/physxloader.dll').write_bytes(b'MZ' + b'\0' * 100)
            out = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1, '-' if case == 'none' else prog)
            self.assertEqual((out['covered'], out['installed']), (4, 3), (case, out))       # PhysX joins VC, DirectX, XNA
            self.assertFalse((pfx / 'drive_c/program files (x86)/NVIDIA Corporation').exists(), case)
            shutil.rmtree(g)

    def test_folder_packages_without_scripts_only_with_the_flag(self):
        g = self.game(); (g / 'installscript.vdf').unlink(); pfx = self.prefix()
        out = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 0)
        self.assertEqual((out['scripts'], out['packages'], out['installed']), (0, 0, 0), out)
        out = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)
        # Vendor Runtime.msi and Redist/extra.msi (xnafx40_redist.msi is Wine Mono's, vc_red.msi vc_redist.c's)
        self.assertEqual((out['packages'], out['installed']), (2, 2), out)

    def test_covered_and_absent_leave_the_prefix_alone(self):
        g = self.work / 'g3'; (g / '_CommonRedist/DirectX').mkdir(parents=True)
        (g / 'installscript.vdf').write_text(r'"InstallScript" { "Run Process" { "DirectX" { "process 1" "%INSTALLDIR%\\_CommonRedist\\DirectX\\DXSETUP.exe" } '
                                             r'"VC" { "process 1" "%INSTALLDIR%\\vcredist_x64.exe" } } }')
        pfx = self.prefix(); before = sorted(str(p.relative_to(pfx)) for p in pfx.rglob('*'))
        out = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)
        self.assertEqual((out['rc'], out['covered'], out['packages'], out['failed']), (0, 2, 0, 0), out)
        self.assertEqual(sorted(str(p.relative_to(pfx)) for p in pfx.rglob('*')), before)
        empty = self.work / 'g4'; empty.mkdir()
        self.assertEqual(self.run_tool('redist', empty, GAME_WIN, pfx, '-', '-', 1)['scripts'], 0)
        self.assertEqual(self.run_tool('redist', self.work / 'missing', GAME_WIN, pfx, '-', '-', 1)['rc'], 0)

    def test_setup_program_without_a_package_is_looked_into_once(self):
        g = self.work / 'g5'; (g / 'Redist').mkdir(parents=True)
        (g / 'Redist/tool.exe').write_bytes(mk.make_game(arch=32).build() + b'\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1' + b'\0' * 900)
        (g / 'installscript.vdf').write_text(r'"InstallScript" { "Run Process" { "Tool" { "process 1" "%INSTALLDIR%\\Redist\\tool.exe" } } }')
        pfx = self.prefix()
        out = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)
        self.assertEqual((out['not_run'], out['packages'], out['failed']), (1, 0, 0), out)
        self.assertEqual([p.suffix for p in (pfx / '.ps5pcgl-msi').iterdir()], ['.none'])
        self.assertEqual(self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)['not_run'], 1)

    def test_bundle_with_a_broken_package_is_not_unpacked_again(self):
        g = self.work / 'g6'; (g / 'Redist').mkdir(parents=True)
        data, *_ = self.bundle(wrong_size=True)
        (g / 'Redist/Setup.exe').write_bytes(data)
        (g / 'installscript.vdf').write_text(r'"InstallScript" { "Run Process" { "B" { "process 1" "%INSTALLDIR%\\Redist\\Setup.exe" } } }')
        pfx = self.prefix()
        out = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)
        self.assertEqual((out['installed'], out['failed'], out['error']), (1, 1, 22), out)   # PkgB; PkgA's cabinet has another size
        again = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)
        self.assertEqual((again['installed'], again['already'], again['failed'], again['packages']), (0, 1, 0, 0), again)

    def test_bundle_without_a_section_is_found_by_its_cabinets(self):
        g = self.work / 'g7'; (g / 'Redist').mkdir(parents=True)
        data, *_ = self.bundle(section=False)
        (g / 'Redist/Setup.exe').write_bytes(data)
        (g / 'installscript.vdf').write_text(r'"InstallScript" { "Run Process" { "B" { "process 1" "%INSTALLDIR%\\Redist\\Setup.exe" } } }')
        pfx = self.prefix()
        out = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)
        self.assertEqual((out['installed'], out['failed'], out['not_run']), (2, 0, 0), out)
        self.assertEqual(self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)['already'], 1)

    def test_has_run_key_keeps_a_value_the_package_wrote(self):
        # review: Steam's marker (a DWORD named after the entry) must not replace a value of that name the package itself wrote
        # (PhysX's "PhysX Version" under AGEIA Technologies, read by the PhysX loader); a marker key with ']' is refused
        g = self.work / 'g8'; (g / '_CommonRedist/Vendor').mkdir(parents=True)
        pv, _, _ = package()
        (g / '_CommonRedist/Vendor/rt.msi').write_bytes(pv); (g / '_CommonRedist/Vendor/rt2.msi').write_bytes(pv)
        (g / 'installscript.vdf').write_text(r'"InstallScript" { "Run Process" { "Version" { "process 1" "%INSTALLDIR%\\_CommonRedist\\Vendor\\rt.msi" '
                                             r'"HasRunKey" "HKEY_LOCAL_MACHINE\\Software\\Vendor\\Runtime" } '
                                             r'"Odd" { "process 1" "%INSTALLDIR%\\_CommonRedist\\Vendor\\rt2.msi" "HasRunKey" "HKEY_LOCAL_MACHINE\\Software\\X]" } } }')
        pfx = self.prefix()
        out = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)
        self.assertEqual((out['installed'], out['failed']), (2, 0), out)
        reg = (pfx / 'system.reg').read_text()
        self.assertIn('"Version"=dword:000000fc', reg)                       # the package's value
        self.assertNotIn('"Version"=dword:00000001', reg)
        self.assertNotIn('X]', reg)
        again = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)
        self.assertEqual(again['already'], 2, again)
        self.assertNotIn('"Version"=dword:00000001', (pfx / 'system.reg').read_text())

    def test_unreadable_package_gets_a_fail_stamp(self):
        g = self.work / 'g2'; (g / '_CommonRedist/X').mkdir(parents=True)
        (g / '_CommonRedist/X/broken.msi').write_bytes(b'\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1' + b'\0' * 2000)
        pfx = self.prefix()
        out = self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)
        self.assertEqual((out['failed'], out['error']), (1, 22), out)
        self.assertTrue(any(p.suffix == '.fail' for p in (pfx / '.ps5pcgl-msi').iterdir()))
        self.assertEqual(self.run_tool('redist', g, GAME_WIN, pfx, '-', '-', 1)['failed'], 1)   # not read again


if __name__ == '__main__':
    unittest.main()
