"""PEERS O7 review fix: the order of one UI 2.0 poll (src/ui_poll.c) that video_ps5.c runs - pad, sync gate, keyboard,
navigation, the draw-time resync and the presented-frame release of the Cloud notice gate. ASan + UBSan."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ["tests/ui_poll_harness.c", "src/ui_poll.c", "src/navigation.c", "src/i18n.c", "src/i18n_plural.c", "src/memory_budget.c"]


class UiPollTests(unittest.TestCase):
    def test_poll_order_draw_resync_and_presented_frame(self):
        with tempfile.TemporaryDirectory() as tmp:
            program = Path(tmp) / "ui-poll"
            subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-pthread",
                            "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-I", str(ROOT / "src"),
                            *[str(ROOT / s) for s in SOURCES], "-o", str(program)], check=True)
            result = subprocess.run([str(program)], capture_output=True, text=True, timeout=60,
                                    env={"ASAN_OPTIONS": "detect_leaks=0"})
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(json.loads(result.stdout.strip().splitlines()[-1])["ui_poll"])


if __name__ == "__main__":
    unittest.main()
