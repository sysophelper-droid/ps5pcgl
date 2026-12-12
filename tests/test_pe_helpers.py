"""Our own Windows PE helpers (pe_helpers/, docs/STEAM2.md): the checked-in src/steam2_stub_data.h belongs to the checked-in
source (its SHA-256), is a no-import x86 DLL with the Steam2 exports and our marker, and - when the pinned LLVM is present -
scripts/pe_helpers_build.py --check rebuilds exactly the same bytes (skipped otherwise)."""
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / 'src/steam2_stub_data.h'
EXPORTS = {'SteamStartup', 'SteamCleanup', 'SteamIsAppSubscribed', 'SteamIsSubscribed', 'SteamIsLoggedIn',
           'SteamGetCurrentEmailAddress', 'SteamClearError', 'PS5PCGL_STEAM2_STANDIN'}


def header_bytes(text):
    return bytes(int(v) for v in re.findall(r'\d+', text.split('={', 1)[1].split('};', 1)[0]))


def define(text, name):
    return re.search(rf'#define {name} "?([0-9a-fu]+)"?', text).group(1)


class PeHelpersTests(unittest.TestCase):
    def test_header_matches_source_and_is_the_steam2_dll(self):
        text = HEADER.read_text()
        self.assertTrue(text.startswith('/* SPDX-License-Identifier: GPL-3.0-or-later'))
        dll = header_bytes(text)
        self.assertEqual(define(text, 'STEAM2_STUB_SIZE'), f'{len(dll)}u')
        self.assertEqual(define(text, 'STEAM2_STUB_SHA256'), hashlib.sha256(dll).hexdigest())
        self.assertEqual(define(text, 'STEAM2_STUB_SOURCE_SHA256'),
                         hashlib.sha256((ROOT / 'pe_helpers/steam2/steam2.c').read_bytes()).hexdigest(),
                         'pe_helpers/steam2/steam2.c changed: run scripts/pe_helpers_build.py')
        self.assertIn(b'ps5pcgl-steam2/', dll)
        self.assertLess(len(dll), 256 * 1024)   # STEAM2_LIMIT of src/game_launch.c
        pe = struct.unpack_from('<I', dll, 0x3c)[0]
        self.assertEqual(dll[pe:pe + 4], b'PE\0\0')
        machine, sections, _, _, _, opt_size, characteristics = struct.unpack_from('<HHIIIHH', dll, pe + 4)
        self.assertEqual((machine, characteristics & 0x2000), (0x14c, 0x2000))   # i386 DLL
        opt = pe + 24
        self.assertEqual(struct.unpack_from('<H', dll, opt)[0], 0x10b)
        dirs = [struct.unpack_from('<II', dll, opt + 96 + 8 * i) for i in range(16)]
        self.assertEqual(dirs[1], (0, 0))                                          # no imports at all
        self.assertEqual(dirs[13], (0, 0))
        secs = [struct.unpack_from('<8sIIII', dll, opt + opt_size + 40 * i) for i in range(sections)]

        def off(rva):
            for _, vsize, va, rsize, raw in secs:
                if va <= rva < va + max(vsize, rsize):
                    return raw + rva - va
            raise AssertionError(rva)
        rva, _ = dirs[0]
        e = off(rva)
        count, names = struct.unpack_from('<I', dll, e + 24)[0], struct.unpack_from('<I', dll, e + 32)[0]
        found = set()
        for i in range(count):
            n = off(struct.unpack_from('<I', dll, off(names) + 4 * i)[0])
            found.add(dll[n:dll.index(b'\0', n)].decode())
        self.assertEqual(found, EXPORTS)

    def test_rebuild_gives_identical_bytes_when_the_toolchain_is_present(self):
        out = subprocess.run([sys.executable, str(ROOT / 'scripts/pe_helpers_build.py'), '--check'], capture_output=True, text=True, timeout=300)
        if out.returncode == 77:
            self.skipTest('pinned LLVM clang/lld-link not present')
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)


if __name__ == '__main__':
    unittest.main()
