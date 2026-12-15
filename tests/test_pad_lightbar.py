"""DualSense light bar in the colour of the focused cover (src/pad_lightbar.c, docs/LIGHT_BAR.md): the colour of synthetic
images (dominant hue, near-black/white and grey left out, saturation boost), invalid images, the per-cover cache and the frame
decisions - active only in the menu, at most one write per 100 ms, the system colour back at once (a game starts, the background,
exit), failures retried. ASan + UBSan."""
import colorsys
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent


def hue(rgb):
    r, g, b = (rgb >> 16 & 255) / 255, (rgb >> 8 & 255) / 255, (rgb & 255) / 255
    h, s, v = colorsys.rgb_to_hsv(r, g, b)
    return h * 360, s, v


class PadLightBarTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / "pad_lightbar"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=undefined", "-I", str(ROOT / "src"), str(ROOT / "tests/fixtures/pad_lightbar/pad_lightbar_harness.c"),
                        str(ROOT / "src/pad_lightbar.c"), "-o", str(cls.bin)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_cmd(self, *args):
        out = subprocess.run([str(self.bin), *map(str, args)], capture_output=True, text=True, timeout=60,
                             env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertNotIn("runtime error", out.stderr)
        return json.loads(out.stdout)

    def color(self, w, h, fill, *rects):
        args = ["color", w, h, hex(fill)]
        for r in rects: args += [*r[:4], hex(r[4])]
        return self.run_cmd(*args)

    def assertHue(self, rgb, want, tol=12):
        h, s, v = hue(rgb)
        d = min(abs(h - want), 360 - abs(h - want))
        self.assertLessEqual(d, tol, (hex(rgb), h))
        self.assertGreaterEqual(s, 0.6, hex(rgb)); self.assertEqual(v, 1.0, hex(rgb))   # boosted, full brightness

    def test_dominant_colour_of_synthetic_covers(self):
        for fill, want in ((0xc01010, 0), (0x10a020, 128), (0x2040c0, 225), (0xd0a000, 46)):
            with self.subTest(fill=hex(fill)):
                r = self.color(180, 270, fill)
                self.assertEqual(r["rc"], 0); self.assertHue(r["rgb"], want)
        # a dark cover with a blue logo (30%): blue, the black left out
        r = self.color(180, 270, 0x050505, (0, 0, 180, 81, 0x1040e0))
        self.assertEqual(r["rc"], 0); self.assertHue(r["rgb"], 225)
        # a white cover with a small red title (5%): red, the white left out
        r = self.color(180, 270, 0xf8f8f8, (0, 0, 180, 14, 0xe02020))
        self.assertEqual(r["rc"], 0); self.assertHue(r["rgb"], 0)
        # mostly red with some blue: red wins (area x saturation x value)
        r = self.color(180, 270, 0xb01818, (0, 0, 180, 60, 0x2020b0))
        self.assertHue(r["rgb"], 0)
        # a pale (low-saturation but colourful) cover is boosted
        r = self.color(180, 270, 0x9aa8c8)
        self.assertEqual(r["rc"], 0); self.assertHue(r["rgb"], 222, tol=15)
        # tiny and huge images, single pixel
        self.assertHue(self.color(1, 1, 0x00c000)["rgb"], 120)
        self.assertHue(self.color(4096, 2, 0x00c0c0)["rgb"], 180)

    def test_no_colour_for_black_white_and_grey_covers(self):
        for fill in (0x000000, 0xffffff, 0x808080, 0x202020, 0xe8e8e8):
            with self.subTest(fill=hex(fill)):
                self.assertEqual(self.color(180, 270, fill), {"rc": -1, "rgb": 0xffffffff})
        # a grey cover with a 1% colour speck: below the 2% threshold - the system colour
        self.assertEqual(self.color(180, 270, 0x808080, (0, 0, 18, 27, 0xff0000))["rc"], -1)

    def test_invalid_images_are_refused_without_reading_past_them(self):
        self.assertEqual(self.run_cmd("invalid")["bad"], 0)

    def test_cache_computes_each_cover_once(self):
        r = self.run_cmd("cache")
        self.assertEqual(r["bad"], 0, r)

    def test_frame_decisions_rate_limit_and_restore(self):
        r = self.run_cmd("steps")
        self.assertEqual(r["bad"], 0, r)
        self.assertLessEqual(r["burst"], 11)
        self.assertEqual(r["failures"], 2)

    def test_restore_before_a_game_does_not_wait_for_the_retry_delay(self):
        """Review 1: a failed colour write or a failed restore sets a 1 s retry delay; while a game is starting the restore is
        tried at once and then every frame until it succeeds (a quick start must not get our colour)."""
        self.assertEqual(self.run_cmd("urgent")["bad"], 0)

    def test_state_from_the_model_marks_every_start_state_launching(self):
        """Review 2: the frame state video_ps5.c uses (lightbar_state) - PREFLIGHT..WAITING launching (a _Static_assert pins the
        order), FAILED/RESULT the menu again, ext_flags bit 0 off (other bits ignored), prefs loading = unknown, background, no
        menu, no model."""
        self.assertEqual(self.run_cmd("state")["bad"], 0)


if __name__ == "__main__":
    unittest.main()
