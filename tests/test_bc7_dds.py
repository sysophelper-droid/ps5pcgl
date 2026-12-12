"""Home screen backgrounds (packaging/bc7_dds.c, docs/PACKAGING.md "Tło na ekranie głównym"): raw RGBA -> BC7 DDS with the
header of the PS5 pic0.dds/pic1.dds files. An independent BC7 mode 6 decoder here reads the blocks back; the image must
match the input closely (PSNR) and stay opaque. ASan/UBSan build of the tool; bad sizes and inputs are refused."""
import math
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
WEIGHTS = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64]
# Header of a real PS5 pic0.dds (3840x2160): flags, depth, mips, DX10 fourcc, caps, DXGI 98, TEXTURE2D, array 1, alpha mode 1.
REFERENCE = {'size': 124, 'flags': 0xA1007, 'depth': 1, 'mips': 1, 'pf': (32, 4, b'DX10'), 'caps': 0x1000,
             'dx10': (98, 3, 0, 1, 1)}


def decode_mode6(block):
    """16 RGBA pixels of a BC7 mode 6 block (LSB-first bit stream)."""
    v = int.from_bytes(block, 'little'); at = 0
    def take(n):
        nonlocal at
        r = (v >> at) & ((1 << n) - 1); at += n; return r
    assert take(7) == 1 << 6, 'not mode 6'
    q = [[0, 0] for _ in range(4)]
    for c in range(4):
        q[c][0] = take(7); q[c][1] = take(7)
    p = [take(1), take(1)]
    idx = [take(3)] + [take(4) for _ in range(15)]
    e = [[(q[c][j] << 1) | p[j] for c in range(4)] for j in range(2)]
    return [tuple(((64 - WEIGHTS[k]) * e[0][c] + WEIGHTS[k] * e[1][c] + 32) >> 6 for c in range(4)) for k in idx]


class Bc7DdsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.work = Path(cls.tmp.name); cls.exe = cls.work / 'bc7_dds'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', str(ROOT / 'packaging/bc7_dds.c'), '-lm', '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def encode(self, w, h, rgba):
        src, dst = self.work / 'in.rgba', self.work / 'out.dds'
        src.write_bytes(rgba)
        r = subprocess.run([str(self.exe), str(w), str(h), str(src), str(dst)], capture_output=True, text=True, env=ENV, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])
        return dst.read_bytes()

    def image(self, w, h, seed):
        rnd = random.Random(seed); out = bytearray()
        for y in range(h):
            for x in range(w):   # smooth gradients (like the background) plus a little noise
                out += bytes([min(255, max(0, int(20 + 180 * x / w + rnd.randint(-3, 3)))),
                              min(255, max(0, int(40 + 120 * y / h + rnd.randint(-3, 3)))),
                              min(255, max(0, int(90 + 60 * math.sin(x / 9.0) + rnd.randint(-3, 3)))), 255])
        return bytes(out)

    def test_header_matches_the_ps5_background_files(self):
        w, h = 64, 32
        data = self.encode(w, h, self.image(w, h, 1))
        self.assertEqual(data[:4], b'DDS ')
        size, flags, height, width, linear, depth, mips = struct.unpack_from('<7I', data, 4)
        self.assertEqual((size, flags, height, width, linear, depth, mips),
                         (REFERENCE['size'], REFERENCE['flags'], h, w, (w // 4) * (h // 4) * 16, REFERENCE['depth'], REFERENCE['mips']))
        self.assertEqual(struct.unpack_from('<2I4s', data, 76), REFERENCE['pf'])
        self.assertEqual(struct.unpack_from('<I', data, 108)[0], REFERENCE['caps'])
        self.assertEqual(struct.unpack_from('<5I', data, 128), REFERENCE['dx10'])
        self.assertEqual(len(data), 148 + (w // 4) * (h // 4) * 16)

    def test_blocks_decode_close_to_the_input_and_opaque(self):
        w, h = 64, 32
        rgba = self.image(w, h, 2); data = self.encode(w, h, rgba)
        err = 0
        for by in range(h // 4):
            for bx in range(w // 4):
                off = 148 + (by * (w // 4) + bx) * 16
                for i, px in enumerate(decode_mode6(data[off:off + 16])):
                    x, y = bx * 4 + i % 4, by * 4 + i // 4
                    src = rgba[(y * w + x) * 4:(y * w + x) * 4 + 4]
                    self.assertEqual(px[3], 255)
                    err += sum((px[c] - src[c]) ** 2 for c in range(3))
        psnr = 10 * math.log10(255 ** 2 / (err / (w * h * 3)))
        self.assertGreater(psnr, 36.0)

    def test_flat_and_two_color_blocks(self):
        for pixel in (bytes([0, 0, 0, 255]), bytes([255, 255, 255, 255]), bytes([23, 129, 200, 255])):
            data = self.encode(4, 4, pixel * 16)
            for px in decode_mode6(data[148:164]):
                for c in range(3):
                    self.assertLessEqual(abs(px[c] - pixel[c]), 1)
        half = bytes([10, 20, 30, 255]) * 8 + bytes([240, 230, 220, 255]) * 8
        out = decode_mode6(self.encode(4, 4, half)[148:164])
        for i, px in enumerate(out):
            ref = half[i * 4:i * 4 + 4]
            self.assertLessEqual(max(abs(px[c] - ref[c]) for c in range(3)), 2)

    def test_refuses_bad_sizes_and_inputs(self):
        src = self.work / 'bad.rgba'; src.write_bytes(b'\0' * 64)
        for args in (['6', '4'], ['4', '0'], ['8196', '4'], ['4', '4']):
            data = b'\0' * 63 if args == ['4', '4'] else b'\0' * 64
            src.write_bytes(data)
            r = subprocess.run([str(self.exe), *args, str(src), str(self.work / 'x.dds')], capture_output=True, env=ENV, timeout=30)
            self.assertNotEqual(r.returncode, 0, args)


if __name__ == '__main__':
    unittest.main()
