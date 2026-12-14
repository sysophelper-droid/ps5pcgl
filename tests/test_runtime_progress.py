"""1.4.3 review (docs/RUNTIME_FETCH.md "Postęp na każdym ekranie"): the runtime job's progress through the console's own path - the
real UiBridge with the real system_update.c service behind ops.system_* (as video_ps5.c wires it), app_shell and the UI 2.0
screens drawn from ui_bridge_model() like the frame loop: the top-bar line on Start, Biblioteka, Ustawienia and the game details
(pixels of the header) and the Play row while the job runs. runtime_fetch_* / app_update_* are fakes; ASan + UBSan."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ["tests/runtime_progress_harness.c", "src/ui_bridge.c", "src/storage_targets.c", "src/install_store.c", "src/library_search.c",
           "src/library_sort.c", "src/memory_budget.c", "src/steamworks_layer.c", "src/game_profile.c", "src/pe_image.c",
           "src/private_store.c", "src/settings_platform.c", "src/i18n.c", "src/i18n_plural.c", "src/system_update.c",
           "src/ui_screens.c", "src/ui_screens_system.c", "src/ui_widgets.c", "src/ui_render.c", "src/app_shell.c", "src/navigation.c",
           "src/draw_list.c", "src/draw_cpu.c", "src/draw_vk.c", "src/font_atlas.c", "src/ui_icons.c", "src/game_details.c",
           "src/playtime_display.c"]
SOURCES += ["src/steam_input.c", "src/steam_vdf.c", "src/steam_wire.c"] if (ROOT / "src/steam_input.c").exists() else []


class RuntimeProgressTests(unittest.TestCase):
    def test_top_bar_and_play_row_follow_the_real_job(self):
        with tempfile.TemporaryDirectory() as tmp:
            program = Path(tmp) / "runtime-progress"
            subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined",
                            "-Wall", "-Wextra", "-Werror", "-pthread", "-DSYSTEM_UPDATE_TEST", "-I", str(ROOT / "src"),
                            *[str(ROOT / s) for s in SOURCES], "-o", str(program)], check=True)
            r = subprocess.run([str(program)], capture_output=True, text=True, timeout=300,
                               env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
            self.assertEqual(r.returncode, 0, r.stderr[-3000:])
            result = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertEqual(result["line"], "Pobieranie runtime'u 40% · 195 MB / 487 MB")
            self.assertEqual(result["play"], "Runtime 40% · 195 MB / 487 MB")


if __name__ == "__main__":
    unittest.main()
