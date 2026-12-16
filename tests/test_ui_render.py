"""UI 2.0 frame backend (WP-J1, docs/UI_2.md section 6): CPU raster with
damage tracking, Vulkan selection against the fake driver (tests/draw_vk_fake.c):
init failure keeps the CPU path without touching VideoOut, display attach,
GPU frame failure after the point of no return -> CPU raster + Vulkan present,
lost display, ui.renderer codes, out-of-memory sweep, frame pacing (GPU_RENDERER_60_PLAN
step 2 / item 60: the decisions video_ps5.c calls - ui_render_frame_due/_wait_us/_done - on a
virtual microsecond clock with a FIFO swapchain model of 3 or 5 images: VULKAN motion on the
schedule of the display mode (59.94 Hz, a 60.000 Hz mode), one new frame per vblank with at most
one queued, a slower display drained by the queue-wait rule (latency bound images - 1 vblanks,
drain skips not counted late in code 24), a faster one and recording jitter; ambient animation and
CPU / VULKAN_CPU the 32 ms gap, none when idle, gap 0 as a negative control that fills the queue),
a swapchain out of date for good (retry back-off, VULKAN_CPU, display lost), ui.renderer 18/19/24,
the display report 26 and the GPU memory report 25 with a driver running out of memory. ASan + UBSan."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import radv_build  # noqa: E402

SOURCES = ["tests/ui_render_harness.c", "tests/draw_vk_fake.c", "src/ui_render.c", "src/draw_vk.c", "src/draw_list.c",
           "src/draw_cpu.c", "src/font_atlas.c", "src/memory_budget.c"]
SCENARIOS = ["cpu", "gpu_unavailable", "gpu_display", "attach_refused", "display_lost", "claim_lost", "oom", "pacing", "out_of_date",
             "gpu_memory"]


class UiRenderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        include = radv_build.headers_dir()
        if include is None:
            raise unittest.SkipTest("Brak naglowkow Vulkan: scripts/radv_build.py headers")
        cls.tmp = tempfile.TemporaryDirectory()
        cls.program = Path(cls.tmp.name) / "ui-render"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-DPS5PCGL_GPU=1",
                        "-DDRAW_VK_TEST=1", "-isystem", str(include), "-I", str(ROOT / "src"), "-I", str(ROOT / "tests"),
                        *[str(ROOT / s) for s in SOURCES], "-o", str(cls.program)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_scenarios(self):
        for name in SCENARIOS:
            with self.subTest(name=name):
                result = subprocess.run([str(self.program), name], capture_output=True, text=True, timeout=300,
                                        env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(json.loads(result.stdout)["managed_end"], 0)

    def test_default_build_has_no_vulkan(self):
        """Without PS5PCGL_GPU the backend is always the CPU (ui.renderer 3, error 0)."""
        program = Path(self.tmp.name) / "ui-render-cpu"
        harness = Path(self.tmp.name) / "cpu_only.c"
        harness.write_text('''
#include "ui_render.h"
#include <stdio.h>
int seen=-1,error=-1;
void diag_emit(int e,int r,int x){(void)e;seen=r;error=x;}
int main(void){UiRenderConfig c={.gpu=1};UiRender *r=ui_render_create(&c);
 int ok=r&&ui_render_backend(r)==UI_BACKEND_CPU&&ui_render_attach(r)==-1&&seen==UI_RENDER_CPU&&error==1&&!draw_vk_available();
 ui_render_destroy(r);printf("%d\\n",ok);return !ok;}
''')
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "src"),
                        str(harness), *[str(ROOT / s) for s in SOURCES[2:]], "-o", str(program)], check=True)
        self.assertEqual(subprocess.run([str(program)], capture_output=True, text=True).stdout.strip(), "1")

    def test_raster_buffer_is_lazy_and_deferred_uploads_redraw(self):
        run = subprocess.run([str(self.program), "raster_buffer"], capture_output=True, text=True, timeout=60,
                             env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
        self.assertEqual(run.returncode, 0, run.stderr)
        stats, end = map(json.loads, run.stdout.splitlines())
        self.assertEqual(stats["gpu_raster_bytes"], 0)
        self.assertGreaterEqual(stats["fallback_raster_bytes"], 1920 * 1080 * 4)
        self.assertEqual(end["managed_end"], 0)


if __name__ == "__main__":
    unittest.main()
