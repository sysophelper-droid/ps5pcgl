# SPDX-License-Identifier: GPL-3.0-or-later
"""ds5probe.exe (scripts/ds5probe, docs/research/DS5PROBE.md): the DualSense test program for the PS5.

Host only. ds5_report.c (the reports the program reads and writes) is compiled with clang, ASan and UBSan
together with the runtime's own DualSense header (wine/ps5/input/pw_dualsense.h, cut from the fork patches in
third_party/prospero-win/patches), so the program and the emulated device are checked against each other:
report 1 the runtime builds parses back to the state it was built from, report 2 the program builds is read
by the runtime as meant, and each effect of the probe's cycle reaches libScePad as a real effect.

Trigger effects are checked against an independent model of the format in Nielk1's TriggerEffectGenerator
Rev 6 (https://gist.github.com/Nielk1/6d54cc2c00d2201ccb8c2720ad7538db, MIT; formulas only, written again here)
and the byte vectors SDL's test/testgamecontroller.c sends (zlib; used as data). The Windows build itself
(docker/ds5probe, MinGW) runs when its image exists; the run under the template's host Wine only with
DS5PROBE_WINE=1 (scripts/ds5probe/build.py wine-check does the same)."""
import hashlib
import math
import os
from pathlib import Path
import random
import re
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / 'scripts/ds5probe'
PATCHES = ROOT / 'third_party/prospero-win/patches'
HEADER = 'wine/ps5/input/pw_dualsense.h'
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined']
IMAGE = 'ps5steam-ds5probe:1'
ARTIFACT = ROOT / '.toolchain/runtime/ds5probe'

# ds5_report.h
SQUARE, CROSS, CIRCLE, TRIANGLE, L1, R1, L2, R2 = (1 << i for i in range(8))
CREATE, OPTIONS, L3, R3, PS, TOUCHPAD, MUTE = (1 << i for i in range(8, 15))
UP, RIGHT, DOWN, LEFT = (1 << i for i in range(16, 20))
OUT_MOTORS, OUT_RIGHT, OUT_LEFT, OUT_LIGHT, OUT_LEDS = 1, 2, 4, 8, 16
# pw_dualsense.h: scePadRead's buttons and the runtime's PW_DUALSENSE_* output bits
PAD = {'create': 0x1, 'l3': 0x2, 'r3': 0x4, 'options': 0x8, 'up': 0x10, 'right': 0x20, 'down': 0x40, 'left': 0x80,
       'l2': 0x100, 'r2': 0x200, 'l1': 0x400, 'r1': 0x800, 'triangle': 0x1000, 'circle': 0x2000, 'cross': 0x4000,
       'square': 0x8000, 'touchpad': 0x100000}
PAD_TO_DS5 = {'create': CREATE, 'l3': L3, 'r3': R3, 'options': OPTIONS, 'l2': L2, 'r2': R2, 'l1': L1, 'r1': R1,
              'triangle': TRIANGLE, 'circle': CIRCLE, 'cross': CROSS, 'square': SQUARE, 'touchpad': TOUCHPAD}
PW_MOTORS, PW_LIGHT, PW_LEFT, PW_RIGHT, PW_LEDS = 1, 2, 4, 8, 16
PW_OFF = 0

# SDL test/testgamecontroller.c (CyclePS5TriggerEffect): the effects SDL's own test sends, as data.
SDL_EFFECTS = [bytes([0x05] + [0] * 10), bytes([0x01, 0, 110] + [0] * 8), bytes([0x06, 15, 63, 128] + [0] * 7)]


def off():
    return bytes([0x05] + [0] * 10)


# ---- Nielk1 TriggerEffectGenerator Rev 6, written again from the format ----
def zones(mode, position, value):
    active = packed = 0
    for i in range(position, 10):
        packed |= (value & 7) << (3 * i)
        active |= 1 << i
    return bytes([mode, active & 0xff, active >> 8, *packed.to_bytes(4, 'little')]) + bytes(4)


def feedback(position, strength):
    if position > 9 or strength > 8:
        return -1, off()
    return (0, zones(0x21, position, strength - 1)) if strength else (0, off())


def weapon(start, end, strength):
    if start > 7 or start < 2 or end > 8 or end <= start or strength > 8:
        return -1, off()
    if not strength:
        return 0, off()
    z = (1 << start) | (1 << end)
    return 0, bytes([0x25, z & 0xff, z >> 8, strength - 1]) + bytes(7)


def vibration(position, amplitude, frequency):
    if position > 9 or amplitude > 8:
        return -1, off()
    if not amplitude or not frequency:
        return 0, off()
    e = bytearray(zones(0x26, position, amplitude - 1))
    e[9] = frequency
    return 0, bytes(e)


def limited_feedback(position, strength):
    if strength > 10:
        return -1, off()
    return (0, bytes([0x11, position, strength]) + bytes(8)) if strength else (0, off())


def limited_weapon(start, end, strength):
    if start < 0x10 or end < start or start + 100 < end or strength > 10:
        return -1, off()
    return (0, bytes([0x12, start, end, strength]) + bytes(7)) if strength else (0, off())


MODELS = {'feedback': lambda a, b, c: feedback(a, b), 'weapon': weapon, 'vibration': vibration,
          'limited_feedback': lambda a, b, c: limited_feedback(a, b), 'limited_weapon': limited_weapon}


def runtime_header(directory):
    """pw_dualsense.h as the runtime builds it: 0004 creates it, any later patch of the series changes it."""
    target = Path(directory) / HEADER
    for patch in sorted(PATCHES.glob('*.patch')):
        parts = re.split(r'(?m)^(?=diff --git )', patch.read_text(errors='replace'))
        for part in parts:
            if not part.startswith(f'diff --git a/{HEADER} '):
                continue
            if 'new file mode' in part.split('@@', 1)[0]:
                body = part.split('\n@@', 1)[1].split('\n', 1)[1]
                lines = [l[1:] for l in body.splitlines() if l.startswith('+')]
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text('\n'.join(lines) + '\n')
            else:
                subprocess.run(['/usr/bin/patch', '-p1', '-s', '--no-backup-if-mismatch', '-d', str(directory)],
                               input=part.encode(), check=True)
    if not target.is_file():
        raise AssertionError('pw_dualsense.h not found in the fork patches')
    return target


def hexbytes(text):
    return bytes(int(v, 16) for v in text.split())


class Ds5ReportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        t = Path(cls.tmp.name)
        cls.header = runtime_header(t / 'fork')
        cls.bin = t / 'harness'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', *SAN,
                        '-I', str(SRC), '-I', str(cls.header.parent), str(SRC / 'ds5_report_harness.c'), str(SRC / 'ds5_report.c'),
                        '-o', str(cls.bin)], check=True)
        # The program itself must compile cleanly with the host compiler's warnings too (no Windows headers here:
        # ds5_report.c alone, pedantic).
        subprocess.run(['/usr/bin/clang', '-std=c99', '-pedantic', '-Wall', '-Wextra', '-Werror', '-fsyntax-only', str(SRC / 'ds5_report.c')], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def ask(self, *commands):
        out = subprocess.run([str(self.bin)], input='\n'.join(commands) + '\n', capture_output=True, text=True, env=ENV, check=True)
        self.assertEqual(out.stderr, '')
        return out.stdout.splitlines()

    # ---- trigger effects ----
    def test_effect_builders_match_nielk1_rev6(self):
        lines = self.ask('effects')
        self.assertEqual(lines[-1], 'end')
        checked = {k: 0 for k in MODELS}
        for line in lines[:-1]:
            name, a, b, c, _, rc, *data = line.split()
            if name in MODELS:
                want_rc, want = MODELS[name](int(a), int(b), int(c))
                self.assertEqual((int(rc), bytes(int(v, 16) for v in data)), (want_rc, want), line)
                checked[name] += 1
        self.assertTrue(all(checked.values()), checked)
        self.assertGreater(sum(checked.values()), 2000)

    def test_effect_vectors(self):
        """Hand-worked vectors of the format (each zone 3 bits, -1; the active-zone mask; the frequency at +9)."""
        self.assertEqual(feedback(0, 8)[1].hex(' '), '21 ff 03 ff ff ff 3f 00 00 00 00')
        self.assertEqual(feedback(3, 8)[1].hex(' '), '21 f8 03 00 fe ff 3f 00 00 00 00')
        self.assertEqual(weapon(2, 6, 8)[1].hex(' '), '25 44 00 07 00 00 00 00 00 00 00')
        self.assertEqual(vibration(0, 8, 30)[1].hex(' '), '26 ff 03 ff ff ff 3f 00 00 1e 00')
        self.assertEqual(limited_weapon(0x30, 0x80, 10)[1].hex(' '), '12 30 80 0a 00 00 00 00 00 00 00')
        lines = {l.split()[0]: l for l in self.ask('effects')[:-1] if l.startswith('simple')}
        self.assertTrue(lines['simple_feedback'].endswith(SDL_EFFECTS[1].hex(' ')))
        self.assertTrue(lines['simple_vibration'].endswith(SDL_EFFECTS[2].hex(' ')))

    def test_cycle_reaches_libscepad(self):
        """△ cycles through Off, SDL's two effects, Feedback, Weapon, Vibration, Limited_Feedback, Limited_Weapon. The
        runtime's translation (pw_dualsense_trigger) must turn each one but Off into a libScePad effect; 0x11/0x12
        only from the patch that adds them (0015, runtime .5) - before it they are off, as the research found."""
        lines = self.ask('cycle')
        self.assertEqual(lines[-1], 'end')
        rows = [l.split() for l in lines[:-1]]
        self.assertEqual(len(rows), 8)
        effects = [bytes(int(v, 16) for v in r[1:12]) for r in rows]
        self.assertEqual(effects[:3], SDL_EFFECTS)
        self.assertEqual(effects[3], feedback(3, 8)[1])
        self.assertEqual(effects[4], weapon(2, 6, 8)[1])
        self.assertEqual(effects[5], vibration(0, 8, 30)[1])
        self.assertEqual(effects[6], limited_feedback(0x40, 10)[1])
        self.assertEqual(effects[7], limited_weapon(0x30, 0x80, 10)[1])
        modes = [int(r[12]) for r in rows]
        self.assertEqual(modes[0], PW_OFF)
        limited = 'case 0x11' in self.header.read_text()
        for i in range(1, 8):
            if effects[i][0] in (0x11, 0x12) and not limited:
                self.assertEqual(modes[i], PW_OFF, rows[i])
            else:
                self.assertNotEqual(modes[i], PW_OFF, rows[i])
        self.assertEqual(modes[3], 4)   # MULTIPLE_FEEDBACK
        self.assertEqual(modes[4], 2)   # WEAPON
        self.assertEqual(modes[5], 6)   # MULTIPLE_VIBRATION

    # ---- input report 1 ----
    def state(self, connected=1, buttons=0, sticks=(128, 128, 128, 128), l2=0, r2=0, touches=0, t0=(0, 0, 0), t1=(0, 0, 0),
              gyro=(0.0, 0.0, 0.0), accel=(0.0, 1.0, 0.0), us=0, counter=0):
        return 'input ' + ' '.join(str(v) for v in (connected, buttons, *sticks, l2, r2, touches, *t0, *t1)) + ' ' + \
            ' '.join(f'{v:.6f}' for v in (*gyro, *accel)) + f' {us} {counter}'

    def parse_row(self, line):
        report, fields = line.split(' | ')
        f = fields.split()
        self.assertEqual(f[:2], ['rc', '0'], line)
        v = list(map(int, f[2:]))
        names = 'lx ly rx ry l2 r2 counter hat buttons g0 g1 g2 a0 a1 a2 time d0 id0 x0 y0 d1 id1 x1 y1 battery bt'.split()
        return hexbytes(report), dict(zip(names, v))

    def test_runtime_report_parses_back(self):
        rng = random.Random(54)
        lines, states = [], []
        for _ in range(400):
            pressed = [k for k in PAD if rng.random() < 0.3]
            st = dict(connected=1 if rng.random() < 0.9 else 0, buttons=sum(PAD[k] for k in pressed),
                      sticks=tuple(rng.randrange(256) for _ in range(4)), l2=rng.randrange(256), r2=rng.randrange(256),
                      touches=rng.randrange(3), t0=(rng.randrange(2100), rng.randrange(1200), rng.randrange(256)),
                      t1=(rng.randrange(2100), rng.randrange(1200), rng.randrange(256)),
                      gyro=tuple(rng.uniform(-40, 40) for _ in range(3)), accel=tuple(rng.uniform(-4.5, 4.5) for _ in range(3)),
                      us=rng.randrange(1 << 40), counter=rng.randrange(256))
            states.append((st, pressed))
            lines.append(self.state(**st))
        for (st, pressed), row in zip(states, self.ask(*lines)):
            report, f = self.parse_row(row)
            c = st['connected']
            self.assertEqual(len(report), 64)
            self.assertEqual((f['lx'], f['ly'], f['rx'], f['ry']), st['sticks'] if c else (128,) * 4)
            self.assertEqual((f['l2'], f['r2']), (st['l2'], st['r2']) if c else (0, 0))
            self.assertEqual(f['counter'], st['counter'])
            want = 0
            if c:
                want = sum(PAD_TO_DS5[k] for k in pressed if k in PAD_TO_DS5)
                up, down, left, right = ('up' in pressed, 'down' in pressed, 'left' in pressed, 'right' in pressed)
                if up and down: up = down = False
                if left and right: left = right = False
                want |= (UP if up else 0) | (DOWN if down else 0) | (LEFT if left else 0) | (RIGHT if right else 0)
            self.assertEqual(f['buttons'], want, (st, pressed))
            self.assertEqual(f['hat'] == 8, not (want & (UP | DOWN | LEFT | RIGHT)))
            # Raw motion as the report carries it, and close to the runtime's documented units.
            for i in range(3):
                self.assertEqual(f[f'g{i}'], struct.unpack_from('<h', report, 16 + 2 * i)[0])
                self.assertEqual(f[f'a{i}'], struct.unpack_from('<h', report, 22 + 2 * i)[0])
                if c:
                    g = max(-32768, min(32767, st['gyro'][i] * 57.29577951 * 16))
                    a = max(-32768, min(32767, st['accel'][i] * 8192))
                    self.assertLessEqual(abs(f[f'g{i}'] - g), 1.01)
                    self.assertLessEqual(abs(f[f'a{i}'] - a), 1.01)
            if not c:
                self.assertEqual((f['g0'], f['g1'], f['g2'], f['a0'], f['a1'], f['a2']), (0, 0, 0, 0, 8192, 0))
            self.assertEqual(f['time'], (st['us'] * 3) & 0xffffffff)
            for i, t in enumerate((st['t0'], st['t1'])):
                down = bool(c) and i < st['touches']
                self.assertEqual(f[f'd{i}'], int(down))
                self.assertEqual((f[f'x{i}'], f[f'y{i}'], f[f'id{i}']), (min(t[0], 1919), min(t[1], 1079), t[2] & 0x7f))
            self.assertEqual(f['battery'], 0x0a)
            self.assertEqual(f['bt'], 0)

    def test_parse_layout_and_refusals(self):
        """A report built by hand at the hid-playstation offsets (USB 1 and Bluetooth 0x31), and what is refused."""
        r = bytearray(64)
        r[0] = 1
        r[1:7] = bytes([1, 2, 3, 4, 5, 6]); r[7] = 9
        r[8] = 0x80 | 0x10 | 3            # triangle, square, hat down-right
        r[9] = 0x01 | 0x20 | 0x80         # L1, Options, R3
        r[10] = 0x01 | 0x04               # PS, Mute
        struct.pack_into('<hhhhhhI', r, 16, -1, 2, -3, 4, -5, 6, 0xdeadbeef)
        r[33:37] = bytes([0x05, 0x34, 0x12 | 0x50, 0x43])        # finger 1 down: x 0x234, y 0x435
        r[37:41] = bytes([0x86, 0xff, 0xff, 0xff])               # finger 2 up
        r[53] = 0x2a
        bt = bytearray(78); bt[0] = 0x31; bt[1] = 0x10; bt[2:65] = r[1:]
        want = '1 2 3 4 5 6 9 3 %d -1 2 -3 4 -5 6 %d 1 5 564 1077 0 6 4095 4095 42' % (
            TRIANGLE | SQUARE | L1 | OPTIONS | R3 | PS | MUTE | DOWN | RIGHT, 0xdeadbeef)
        lines = self.ask('parse ' + r.hex(' '), 'parse ' + bt.hex(' '), 'parse ' + r[:63].hex(' '), 'parse ' + bt[:77].hex(' '),
                         'parse 02 ' + r[1:].hex(' '), 'parse ' + bytes([0x01, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00, 0x00, 0x08]).hex(' '))
        self.assertEqual(lines[0], f'rc 0 | {want} 0')
        self.assertEqual(lines[1], f'rc 0 | {want} 1')
        for line in lines[2:]:
            self.assertTrue(line.startswith('rc -1 | '), line)

    # ---- output report 2 ----
    def test_output_report_as_the_runtime_reads_it(self):
        cases = [(OUT_MOTORS, 200, 100, (0, 0, 0), 0, 0, 0), (OUT_LIGHT, 0, 0, (255, 64, 1), 0, 0, 0),
                 (OUT_RIGHT | OUT_LEFT, 0, 0, (0, 0, 0), 0, 3, 5), (OUT_LEDS, 0, 0, (0, 0, 0), 0x15, 0, 0),
                 (OUT_MOTORS | OUT_RIGHT | OUT_LEFT | OUT_LIGHT | OUT_LEDS, 1, 2, (3, 4, 5), 4, 7, 6),
                 (OUT_MOTORS | OUT_RIGHT | OUT_LEFT, 0, 0, (0, 0, 0), 0, 0, 0)]
        lines = self.ask(*('output %d %d %d %d,%d,%d %d %d %d' % (s, mr, ml, *rgb, leds, ri, li) for s, mr, ml, rgb, leds, ri, li in cases))
        cycle = [bytes(int(v, 16) for v in l.split()[1:12]) for l in self.ask('cycle')[:-1]]
        for (s, mr, ml, rgb, leds, ri, li), line in zip(cases, lines):
            report, rest = line.split(' | ')
            r = hexbytes(report)
            self.assertEqual((len(r), r[0]), (48, 2))
            # hid-playstation's flags: valid_flag0 0x01|0x02 rumble, 0x04 right trigger, 0x08 left; valid_flag1 0x04 light, 0x10 LEDs
            self.assertEqual(r[1], (0x03 if s & OUT_MOTORS else 0) | (0x04 if s & OUT_RIGHT else 0) | (0x08 if s & OUT_LEFT else 0))
            self.assertEqual(r[2], (0x04 if s & OUT_LIGHT else 0) | (0x10 if s & OUT_LEDS else 0))
            f = rest.split()
            self.assertEqual(f[0:2], ['asked', '1'])
            pw_set = int(f[3])
            self.assertEqual(pw_set, (PW_MOTORS if s & OUT_MOTORS else 0) | (PW_LIGHT if s & OUT_LIGHT else 0) | (PW_RIGHT if s & OUT_RIGHT else 0)
                             | (PW_LEFT if s & OUT_LEFT else 0) | (PW_LEDS if s & OUT_LEDS else 0))
            if s & OUT_MOTORS:
                self.assertEqual((int(f[5]), int(f[7])), (mr, ml))     # small = right (r[3]), large = left (r[4])
            if s & OUT_LIGHT:
                self.assertEqual(f[9], '%02x%02x%02x' % rgb)
            if s & OUT_LEDS:
                self.assertEqual(int(f[11]), leds)
            r2, l2 = hexbytes(' '.join(f[13:24])), hexbytes(' '.join(f[25:36]))
            if s & OUT_RIGHT:
                self.assertEqual(r2, cycle[ri])
            if s & OUT_LEFT:
                self.assertEqual(l2, cycle[li])
            # Nothing but the flagged fields: the rest of the report is zero.
            used = {0, 1, 2} | ({3, 4} if s & OUT_MOTORS else set()) | (set(range(11, 22)) if s & OUT_RIGHT else set()) | \
                (set(range(22, 33)) if s & OUT_LEFT else set()) | ({45, 46, 47} if s & OUT_LIGHT else set()) | ({44} if s & OUT_LEDS else set())
            self.assertFalse(any(r[i] for i in range(48) if i not in used), line)

    # ---- calibration (feature 5) ----
    def test_calibration(self):
        rows = [l.split() for l in self.ask(
            'calibration',                                      # the runtime's own feature 5
            'calibration ' + self.feature(bias=(10, -20, 5), plus=(8000, 8100, 7900), minus=(-8000, -7900, -8100), speed=(540, 540),
                                          acc_plus=(8200, 8150, 8250), acc_minus=(-8100, -8250, -8150)),
            'calibration ' + self.feature(plus=(0, 0, 0), minus=(0, 0, 0)),     # degenerate: nominal units
            'calibration 05 00 00')]                             # short
        def nums(r):
            return [float(v) for v in r[5:8]], [int(v) for v in r[9:12]], [float(v) for v in r[13:16]], [int(v) for v in r[17:20]]
        self.assertEqual(rows[0][:4], ['rc', '0', 'valid', '1'])
        g, gb, a, ab = nums(rows[0])
        for v in g: self.assertAlmostEqual(v, 1 / 16, places=9)
        for v in a: self.assertAlmostEqual(v, 1 / 8192, places=12)
        self.assertEqual(gb + ab, [0] * 6)
        # hid-playstation: deg/s per unit = (speed+ + speed-) / (|plus-bias| + |minus-bias|); g per unit = 2 / (acc+ - acc-), bias = acc+ - range/2
        g, gb, a, ab = nums(rows[1])
        self.assertEqual(rows[1][:4], ['rc', '0', 'valid', '1'])
        for i, (b, p, m) in enumerate(zip((10, -20, 5), (8000, 8100, 7900), (-8000, -7900, -8100))):
            self.assertAlmostEqual(g[i], 1080 / (abs(p - b) + abs(m - b)), places=9)
            self.assertEqual(gb[i], b)
        for i, (p, m) in enumerate(zip((8200, 8150, 8250), (-8100, -8250, -8150))):
            self.assertAlmostEqual(a[i], 2 / (p - m), places=12)
            self.assertEqual(ab[i], p - (p - m) // 2)
        for r in rows[2:]:
            self.assertEqual(r[:4], ['rc', '-1', 'valid', '0'])
            g, gb, a, ab = nums(r)
            for v in g: self.assertAlmostEqual(v, 1 / 16, places=9)
            for v in a: self.assertAlmostEqual(v, 1 / 8192, places=12)

    @staticmethod
    def feature(bias=(0, 0, 0), plus=(32000,) * 3, minus=(-32000,) * 3, speed=(2000, 2000), acc_plus=(8192,) * 3, acc_minus=(-8192,) * 3):
        f = bytearray(41); f[0] = 5
        struct.pack_into('<3h', f, 1, *bias)
        for i in range(3):
            struct.pack_into('<hh', f, 7 + 4 * i, plus[i], minus[i])
            struct.pack_into('<hh', f, 23 + 4 * i, acc_plus[i], acc_minus[i])
        struct.pack_into('<hh', f, 19, *speed)
        return f.hex(' ')


def docker_ok():
    if not shutil.which('docker'):
        return False
    try:
        # `docker image ls -q`, not `inspect`: Docker Desktop's containerd store can list and run a tag `inspect` misses.
        run = subprocess.run(['docker', 'image', 'ls', '-q', IMAGE], capture_output=True, text=True, timeout=60)
        return run.returncode == 0 and bool(run.stdout.strip())
    except (OSError, subprocess.SubprocessError):
        return False


class Ds5ProbeSourceTests(unittest.TestCase):
    def test_sources(self):
        """Licence lines, the author, and a log of codes and numbers only: no device path (an instance id), no
        feature 9 (the controller's address), no file names."""
        for name in ('ds5probe.c', 'ds5_report.c', 'ds5_report.h', 'ds5_report_harness.c', 'make_font.py', 'build.sh', 'wine-check.sh', 'build.py'):
            head = '\n'.join((SRC / name).read_text().splitlines()[:2])
            self.assertIn('SPDX-License-Identifier: GPL-3.0-or-later', head, name)
        self.assertIn('SPDX-License-Identifier: GPL-3.0-or-later', (ROOT / 'docker/ds5probe/Dockerfile').read_text())
        src = (SRC / 'ds5probe.c').read_text()
        self.assertIn('sysophelper <sysophelper@gmail.com>', src)
        self.assertNotRegex(src, r'buf\[0\]\s*=\s*0x09')
        calls = re.findall(r'logline\((.*?)\);', src, re.S)
        self.assertGreater(len(calls), 15)
        for call in calls:
            for word in ('DevicePath', 'detail', 'path', 'GetModuleFileName', 'serial'):
                self.assertNotIn(word, call)

    def test_overlapped_io(self):
        """Every overlapped request lives on the stack: a CancelIo is always followed by a blocking
        GetOverlappedResult before the buffer and the OVERLAPPED go out of scope (or the handle is closed), and a
        request that completed at once (TRUE from ReadFile/WriteFile) still reads its size."""
        src = (SRC / 'ds5probe.c').read_text()
        cancels = [m.start() for m in re.finditer(r'CancelIo\(dev\);', src)]
        self.assertEqual(len(cancels), 3)                                       # send_output, device_thread, check
        for at in cancels:
            self.assertRegex(src[at:at + 80], r'^CancelIo\(dev\); GetOverlappedResult\(dev, &ov, &\w+, TRUE\);')
        for fn in ('static int check(void)', 'static DWORD WINAPI device_thread'):
            body = src[src.index(fn):]; body = body[:body.index('\n}\n')]
            self.assertRegex(body, r'else if \(ok\) GetOverlappedResult\(dev, &ov, &got, FALSE\);', fn)


@unittest.skipUnless(docker_ok(), f'no Docker image {IMAGE} (scripts/ds5probe/build.py image)')
class Ds5ProbeBuildTests(unittest.TestCase):
    """The Windows build in docker/ds5probe: a 64-bit GUI PE importing what games use for HID, reproducible, and the
    same file as the artefact in .toolchain/runtime/ds5probe."""

    def test_build(self):
        with tempfile.TemporaryDirectory() as t:
            run = subprocess.run(['docker', 'run', '--rm', '-v', f'{SRC}:/src:ro', '-v', f'{ROOT / "assets/fonts"}:/fonts:ro',
                                  '-v', f'{t}:/out', IMAGE, 'sh', '/src/build.sh'], capture_output=True, text=True, timeout=900)
            self.assertEqual(run.returncode, 0, run.stdout[-2000:] + run.stderr[-2000:])
            exe = (Path(t) / 'ds5probe.exe').read_bytes()
            self.assertEqual(exe[:2], b'MZ')
            pe = struct.unpack_from('<I', exe, 0x3c)[0]
            self.assertEqual(exe[pe:pe + 4], b'PE\0\0')
            machine = struct.unpack_from('<H', exe, pe + 4)[0]
            stamp = struct.unpack_from('<I', exe, pe + 8)[0]
            magic, subsystem = struct.unpack_from('<H', exe, pe + 24)[0], struct.unpack_from('<H', exe, pe + 24 + 68)[0]
            self.assertEqual((machine, magic, subsystem), (0x8664, 0x20b, 2))   # x86-64, PE32+, Windows GUI
            self.assertEqual(stamp, 0)                                          # --no-insert-timestamp
            toolchain = (Path(t) / 'toolchain.txt').read_text()
            for dll in ('HID.DLL', 'SETUPAPI.dll', 'GDI32.dll', 'USER32.dll', 'KERNEL32.dll'):
                self.assertIn(dll, toolchain)
            self.assertLess(len(exe), 512 * 1024)
            digest = hashlib.sha256(exe).hexdigest()
            self.assertEqual((Path(t) / 'SHA256SUMS').read_text().split()[0], digest)
            sums = ARTIFACT / 'SHA256SUMS'
            if sums.is_file():
                self.assertEqual(sums.read_text().split()[0], digest, 'the artefact is stale: scripts/ds5probe/build.py build')
                self.assertEqual(hashlib.sha256((ARTIFACT / 'ds5probe.exe').read_bytes()).hexdigest(), digest)


@unittest.skipUnless(os.environ.get('DS5PROBE_WINE') == '1' and docker_ok(), 'DS5PROBE_WINE=1 runs ds5probe.exe under the host Wine')
class Ds5ProbeWineTests(unittest.TestCase):
    def test_wine_check(self):
        with tempfile.TemporaryDirectory() as t:
            run = subprocess.run(['/usr/bin/python3', str(SRC / 'build.py'), 'wine-check', '--out', t], capture_output=True, text=True, timeout=1200)
            self.assertEqual(run.returncode, 0, run.stdout[-2000:] + run.stderr[-2000:])
            check = (Path(t) / 'ds5probe-check.log').read_text()
            effects = re.findall(r'check effect=(\d+) [^\n]*? report=02 0c ', check)
            self.assertEqual(effects, [str(i) for i in range(8)])                # 8 output reports, in order
            self.assertEqual(len(re.findall(r'check effect=', check)), 8)
            self.assertIn('check effect=7 Limited_Weapon 0x12 report=02 0c', check)
            self.assertRegex(check, r'hid devices=\d+ gamepads=0 dualsense=0')
            exits = {p.stem: p.read_text().strip() for p in Path(t).glob('exit-*.txt')}
            self.assertEqual(exits.get('exit-window'), 'exit 0')                  # --window --seconds 3
            self.assertTrue(all(v == 'exit 0' for v in exits.values()), exits)
            self.assertIn('check done device=0', check)
            self.assertIn('render ok=1', (Path(t) / 'ds5probe-render.log').read_text())


if __name__ == '__main__':
    unittest.main()
