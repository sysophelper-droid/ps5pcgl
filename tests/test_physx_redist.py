"""Legacy PhysX System Software DLLs from the game's own installer (src/physx_redist.c, docs/PHYSX.md): MS Cabinets found
inside a larger file (a WISE .exe), decoded by the vendored libmspack (MSZIP, LZX, Quantum — checked against 7-Zip's output),
MSI file-key names ("physxcudart_20.dll.<GUID>"), the full preparation on a game tree, and every case that writes nothing.
ASan/UBSan build with the libmspack translation units."""
import hashlib
import json
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
FIXTURES = ROOT / 'tests/fixtures/libmspack'
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
# 7-Zip's output for tests/fixtures/libmspack/mszip_lzx_qtm.cab (independent decoders).
REFERENCE = {'mszip.txt': '6a2d9536b995c42a9b9daa2c2eaabf9a1e13e594669a420f8d3e66150af33cff',
             'lzx.txt': 'e978598104671296857e0543f4280f4d4e0506dd3cad5162e9f2a4f604fafc78',
             'qtm.txt': 'bdcfdaf09e54d61f950b165b201d4ad5f5acfdecff1fc5641e382aa382c74b45'}
SOURCES = ['tests/physx_redist_harness.c', 'src/physx_redist.c', 'src/cab_view.c', 'src/memory_budget.c', 'src/mspack_cabd.c', 'src/mspack_lzxd.c',
           'src/mspack_mszipd.c', 'src/mspack_qtmd.c', 'src/mspack_system.c']


def stored_cab(files):
    """A minimal MS Cabinet with one uncompressed folder (typeCompress 0) holding `files` {name: bytes}."""
    data = b''.join(files.values())
    blocks = [data[i:i + 32768] for i in range(0, len(data), 32768)] or [b'']
    files_at = 36 + 8
    cffiles = b''; offset = 0
    for name, body in files.items():
        cffiles += struct.pack('<IIHHHH', len(body), offset, 0, 0x5a21, 0, 0x20) + name.encode() + b'\0'; offset += len(body)
    data_at = files_at + len(cffiles)
    cfdata = b''.join(struct.pack('<IHH', 0, len(b), len(b)) + b for b in blocks)
    total = data_at + len(cfdata)
    head = struct.pack('<4sIIIIIBBHHHHH', b'MSCF', 0, total, 0, files_at, 0, 3, 1, 1, len(files), 0, 0x1234, 0)
    return head + struct.pack('<IHH', data_at, len(blocks), 0) + cffiles + cfdata


class PhysxRedistTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.exe = Path(cls.tmp.name) / 'physx'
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
        return json.loads(r.stdout)

    def installer(self, *cabs, junk=200000):
        rnd = random.Random(7); body = bytes(rnd.getrandbits(8) for _ in range(junk))
        fake = b'MSCF\0\0\0\0' + struct.pack('<I', 64) + b'\0' * 52        # a lookalike: version 0.0, refused
        path = self.work / 'PhysX_8.10.29_SystemSoftware.exe'
        path.write_bytes(b'MZ' + body + fake + b''.join(c + body[:999] for c in cabs) + body[:12345])
        return path

    def test_mszip_lzx_and_quantum_match_7zip(self):
        inst = self.installer((FIXTURES / 'mszip_lzx_qtm.cab').read_bytes())
        out = self.work / 'out'; out.mkdir()
        r = self.run_tool('extract', inst, out, 'lzx.txt', 'MSZIP.TXT', 'qtm.txt')
        self.assertEqual((r['written'], r['found'], r['cabinets']), (3, 7, 1))
        for name, digest in REFERENCE.items():
            self.assertEqual(hashlib.sha256((out / ('MSZIP.TXT' if name == 'mszip.txt' else name)).read_bytes()).hexdigest(), digest)
        self.assertFalse(list(out.glob('.*')))   # no temporary files left

    def test_system_software_engines_by_version_and_the_loader(self):
        """Shadowgrounds: Survivor imports PhysXLoader.dll: the loader of the game's installer goes beside the program, every
        32-bit engine into engines/v<a.b.c>/ by its own version resource (more than 16 cabinets; a 64-bit one is skipped);
        a second run finds them there."""
        def dll(major, minor, bug, build, machine=0x14c, tag=b''):
            b = bytearray(0x400)
            b[0:2] = b'MZ'; struct.pack_into('<I', b, 0x3c, 0x80); b[0x80:0x84] = b'PE\0\0'; struct.pack_into('<H', b, 0x84, machine)
            struct.pack_into('<IIII', b, 0x200, 0xFEEF04BD, 0x10000, major << 16 | minor, bug << 16 | build)
            return bytes(b) + tag
        cabs = [stored_cab({'readme.txt.X': b'x' * 50}) for _ in range(18)]
        cabs.append(stored_cab({'PhysXCore.dll.A1': dll(2, 7, 3, 7, tag=b'core273'), 'NxCooking.dll.A1': dll(2, 7, 3, 7, tag=b'cook273')}))
        cabs.append(stored_cab({'PhysXCore.dll.B2': dll(2, 5, 2, 0, tag=b'core252'), 'NxCooking.dll.B2': dll(2, 5, 2, 0)}))
        cabs.append(stored_cab({'PhysXCore.dll.C3': dll(2, 7, 3, 7, machine=0x8664, tag=b'x64')}))
        cabs.append(stored_cab({'PhysXLoader.dll.D4': b'LOADER' * 100}))
        inst = self.installer(*cabs)
        game = self.work / 'game'; (game / 'PhysX').mkdir(parents=True); inst.rename(game / 'PhysX' / inst.name)
        program = game / 'survivor.exe'; program.write_bytes(b'MZ' + b'\0' * 500 + b'PhysXLoader.dll\0' + b'\0' * 100)
        engines = game / '.ps5steam' / 'physx'; (game / '.ps5steam').mkdir()
        r = self.run_tool('system', game, game, program, engines)
        self.assertEqual((r['result'], r['files'], r['installers']), (2, 5, 1), r)     # PHYSX_EXTRACTED
        self.assertGreater(r['cabinets'], 16)
        self.assertTrue((engines / 'v2.7.3/PhysXCore.dll').read_bytes().endswith(b'core273'))
        self.assertTrue((engines / 'v2.7.3/NxCooking.dll').read_bytes().endswith(b'cook273'))
        self.assertTrue((engines / 'v2.5.2/PhysXCore.dll').read_bytes().endswith(b'core252'))
        self.assertEqual((game / 'PhysXLoader.dll').read_bytes(), b'LOADER' * 100)
        self.assertFalse(list(engines.glob('.*')) + list(game.glob('.*.ps5pcgl-tmp')))
        self.assertEqual(self.run_tool('system', game, game, program, engines)['result'], 1)   # PHYSX_PRESENT
        # A program that does not load PhysXLoader.dll is left alone.
        other = self.work / 'other'; other.mkdir(); (other / 'game.exe').write_bytes(b'MZ' + b'\0' * 600)
        self.assertEqual(self.run_tool('system', other, other, other / 'game.exe', other / 'physx')['result'], 0)
        self.assertFalse((other / 'physx').exists())

    def test_system_software_registry_fragment(self):
        r = subprocess.run([str(self.exe), 'fragment', 'Z:\\data\\games\\steam-11200\\.ps5steam\\physx'], capture_output=True, text=True, env=ENV)
        self.assertEqual(r.stdout, '\n[Software\\\\Ageia Technologies] 1700000000\n"PhysXCore Path"="Z:\\\\data\\\\games\\\\steam-11200\\\\.ps5steam\\\\physx"\n'
                                   '\n[Software\\\\Wow6432Node\\\\Ageia Technologies] 1700000000\n"PhysXCore Path"="Z:\\\\data\\\\games\\\\steam-11200\\\\.ps5steam\\\\physx"\n')
        bad = subprocess.run([str(self.exe), 'fragment', 'Z:\\a"b'], capture_output=True, text=True, env=ENV)
        self.assertEqual(bad.stdout.strip(), '{"rc":-1}')

    def test_msi_key_names_and_existing_files(self):
        inst = self.installer(stored_cab({'physxcudart_20.dll.8411CAB1_77D8': b'CUDART' * 9000, 'PhysXDevice.dll.EFBABE66': b'DEV' * 10,
                                          'physxcudart_20.dllx': b'not this one'}))
        out = self.work / 'out'; out.mkdir()
        r = self.run_tool('extract', inst, out, 'physxcudart_20.dll', 'PhysXDevice.dll')
        self.assertEqual((r['written'], r['found']), (2, 3))
        self.assertEqual((out / 'physxcudart_20.dll').read_bytes(), b'CUDART' * 9000)
        self.assertEqual((out / 'PhysXDevice.dll').read_bytes(), b'DEV' * 10)
        (out / 'PhysXDevice.dll').write_bytes(b'mine')
        r = self.run_tool('extract', inst, out, 'PhysXDevice.dll')
        self.assertEqual((r['written'], r['found']), (0, 1)); self.assertEqual((out / 'PhysXDevice.dll').read_bytes(), b'mine')
        r = self.run_tool('extract', inst, out, 'nvcuda.dll')
        self.assertEqual((r['written'], r['found']), (0, 0))

    def test_hostile_cabinets_are_refused_without_crashes(self):
        for name in ('cve-2015-4471-lzx-under-read.cab', 'lzx-premature-matches.cab'):
            out = self.work / name; out.mkdir()
            r = self.run_tool('extract', self.installer((FIXTURES / name).read_bytes(), junk=1000), out, 'file.txt', 'test.txt')
            self.assertLessEqual(r['written'], 2)   # decoded or refused, never a crash (ASan/UBSan)

    def game(self, core_mentions=True, cudart=False, installer=True):
        root = self.work / 'steam-8980'; binaries = root / 'Binaries'; binaries.mkdir(parents=True)
        (binaries / 'PhysXCore.dll').write_bytes(b'MZ' + b'\0' * 70000 + (b'PHYSXCUDART_20.DLL\0' if core_mentions else b'cudart.dll\0') + b'\0' * 999)
        if cudart: (binaries / 'physxcudart_20.dll').write_bytes(b'already')
        if installer:
            pre = root / 'Prerequisites'; pre.mkdir()
            cab = stored_cab({'physxcudart_20.dll.8411CAB1': b'C' * 70000, 'PhysXDevice.dll.EFBABE66': b'D' * 500})
            (pre / 'PhysX_8.10.29_SystemSoftware.exe').write_bytes(b'MZ' + b'\x90' * 100000 + cab + b'\0' * 100)
            (pre / 'vcredist_x86.exe').write_bytes(b'MZ' + b'\0' * 100000)
        return root, binaries

    def test_prepare_extracts_next_to_the_program(self):
        root, binaries = self.game()
        r = self.run_tool('prepare', root, binaries)
        self.assertEqual((r['result'], r['files'], r['installers'], r['cabinets']), (2, 2, 1, 1))   # PHYSX_EXTRACTED
        self.assertEqual((binaries / 'physxcudart_20.dll').read_bytes(), b'C' * 70000)
        self.assertEqual((binaries / 'PhysXDevice.dll').read_bytes(), b'D' * 500)
        self.assertEqual(self.run_tool('prepare', root, binaries)['result'], 1)                       # PHYSX_PRESENT next time

    def test_prepare_writes_nothing_when_not_needed_or_impossible(self):
        for kwargs, expected in (({'core_mentions': False}, 0), ({'cudart': True}, 1), ({'installer': False}, 3)):
            self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))
            root, binaries = self.game(**kwargs)
            before = sorted(p.name for p in binaries.iterdir())
            self.assertEqual(self.run_tool('prepare', root, binaries)['result'], expected, kwargs)
            self.assertEqual(sorted(p.name for p in binaries.iterdir()), before)
        empty = self.work / 'no-physx'; empty.mkdir()
        self.assertEqual(self.run_tool('prepare', empty, empty)['result'], 0)

    def test_mentions_is_case_insensitive_and_bounded(self):
        f = self.work / 'core.dll'; f.write_bytes(b'x' * (3 << 20) + b'PhysXCudaRT_20.dll')
        self.assertEqual(self.run_tool('mentions', f, 'physxcudart_20.dll', 64 << 20)['mentions'], 1)
        self.assertEqual(self.run_tool('mentions', f, 'physxcudart_20.dll', 1 << 20)['mentions'], 0)


if __name__ == '__main__':
    unittest.main()
