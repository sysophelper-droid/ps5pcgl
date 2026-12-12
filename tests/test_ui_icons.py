"""PS5 button icons and hint bar (docs/UI_RENDERER.md, task 61)."""
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_draw_list as common  # noqa: E402  (shared harness build and golden helpers)

ROOT = common.ROOT


class UiIconTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="ps5steam-icons-")
        cls.program = common.build_harness(cls.tmp.name, "icons-harness")
        cls.scenes = common.render_scenes(cls.program, Path(cls.tmp.name) / "scenes")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_every_icon_style_size_and_invalid_argument(self):
        result = subprocess.run([str(self.program), "icons"], capture_output=True, text=True, env=common.ENV)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        report = json.loads(result.stdout)
        self.assertEqual(report["failures"], 0)
        self.assertEqual(report["managed_end"], 0)
        self.assertEqual(report["icons"]["outside"], 0)  # nothing drawn outside the icon box
        self.assertEqual(report["icons"]["empty"], 0)
        self.assertEqual(report["icons"]["count"], 23)

    def test_icon_and_hint_goldens(self):
        common.compare_golden(self, self.scenes, common.ICON_SCENES)

    def test_colour_style_uses_playstation_symbol_colours(self):
        theme = (ROOT / "src/ui_theme.h").read_text()
        icons = self.scenes["icons"]
        width, rgba = icons["width"], icons["rgba"]
        colours = {}
        for name in ("CROSS", "CIRCLE", "TRIANGLE", "SQUARE"):
            value = int(re.search(rf"#define UI_PAD_{name} 0x([0-9a-f]{{6}})u", theme).group(1), 16)
            colours[name] = bytes([(value >> 16) & 255, (value >> 8) & 255, value & 255, 255])
        # Second row (y 76..124) is the colour style; the face buttons are the first four boxes.
        row = [rgba[(y * width + x) * 4:(y * width + x) * 4 + 4] for y in range(76, 124) for x in range(0, 220)]
        for name, pixel in colours.items():
            with self.subTest(button=name):
                self.assertIn(pixel, row)

    def test_icons_never_use_text_labels_for_face_buttons(self):
        source = (ROOT / "src/ui_icons.c").read_text()
        for word in ("(kółko)", "(krzyżyk)", "Kółko)", "\"X\""):
            self.assertNotIn(word, source)


if __name__ == "__main__":
    unittest.main()
