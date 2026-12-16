"""Vulkan draw backend (draw_vk), GPU probe and the --gpu link flavour (WP-I).

Host checks without a GPU: draw_vk/gpu_probe against a fake Vulkan driver
(tests/draw_vk_fake.c) with ASan/UBSan, compile checks of every flavour, the
SPIR-V arrays against their GLSL, the --gpu link recipe on the Mac (when the
RADV artifacts were built by scripts/radv_build.py build) and the radv_build
lock checks. The lavapipe comparison of the probe scene runs separately in Docker
(scripts/radv_build.py lavapipe), see docs/GPU_RENDERER_VERIFICATION.md; the
comparison of every UI 2.0 view (item 60 step 3, scripts/radv_build.py
lavapipe-views) runs here when the docker/radv image is present."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import radv_build  # noqa: E402

SDK = ROOT / ".toolchain/v0.44/ps5-payload-sdk"
LLVM = Path("/opt/homebrew/opt/llvm@18/bin")
HARNESS_SOURCES = ["tests/draw_vk_harness.c", "tests/draw_vk_fake.c", "src/draw_vk.c", "src/gpu_probe.c", "src/i18n.c", "src/i18n_plural.c",
                   "src/draw_list.c", "src/draw_cpu.c", "src/font_atlas.c", "src/memory_budget.c"]
SCENARIOS = ["pure", "offscreen", "selftest", "display", "claim_failure", "cpu_frame", "lru", "invalid",
             "probe", "probe_device", "probe_ok", "probe_claimed", "scene", "sweep", "attach_retry", "recover",
             "shutdown_pending", "big_texture", "upload_retry", "probe_sweep", "budget", "oom"]


def native_flags(gpu, include):
    flags = ["-target", "x86_64-sie-ps5", "-fvisibility-nodllstorageclass=default", "-isysroot", str(SDK),
             "-isystem", str(SDK / "target/include/c++/v1"), "-isystem", str(SDK / "target/include"),
             "-fno-stack-protector", "-fno-plt", "-femulated-tls", "-O2", "-Wall", "-Wextra", "-Werror",
             "-ffunction-sections", "-fdata-sections", "-DPS5PCGL_NATIVE_APP=1", "-I", str(ROOT / "src"),
             "-I", str(ROOT / "build")]
    if gpu:
        flags += ["-fdenormal-fp-math=ieee", "-DPS5PCGL_GPU=1", "-DVK_NO_PROTOTYPES", "-isystem", str(include)]
    return flags


class FakeDriverTests(unittest.TestCase):
    """draw_vk.c and gpu_probe.c against the fake driver, ASan + UBSan."""

    @classmethod
    def setUpClass(cls):
        cls.include = radv_build.headers_dir()
        if cls.include is None:
            raise unittest.SkipTest("Brak naglowkow Vulkan: scripts/radv_build.py headers")
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / "draw_vk_harness"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-DPS5PCGL_GPU=1",
                        "-DDRAW_VK_TEST=1", "-isystem", str(cls.include), "-I", str(ROOT / "src"),
                        "-I", str(ROOT / "tests"), *[str(ROOT / s) for s in HARNESS_SOURCES], "-o", str(cls.exe)],
                       check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_scenario(self, name):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0:abort_on_error=0", UBSAN_OPTIONS="print_stacktrace=1")
        done = subprocess.run([str(self.exe), name], capture_output=True, text=True, timeout=600, env=env)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        result = json.loads(done.stdout.strip().splitlines()[-1])
        self.assertTrue(result["ok"], result)
        return result

    def test_pure_helpers_scissor_rule_and_compare(self):
        self.run_scenario("pure")

    def test_offscreen_frame_runs_scissors_uploads_readback(self):
        result = self.run_scenario("offscreen")
        self.assertEqual(result["runs"], 3)
        self.assertEqual((result["cold_images"], result["created_during_recording"]), (1, 0))
        self.assertEqual((result["cold_fence_waits"], result["cold_submits"], result["cold_idle_waits"]), (0, 1, 0))

    def test_texture_staging_cap_and_retry_after_failed_submit(self):
        self.run_scenario("upload_retry")

    def test_selftest_mismatch_rejects_device_before_display(self):
        self.run_scenario("selftest")

    def test_display_point_of_no_return_and_fifo_frames(self):
        self.run_scenario("display")

    def test_failure_after_claim_keeps_videoout_claimed(self):
        self.run_scenario("claim_failure")

    def test_cpu_raster_vulkan_present(self):
        self.run_scenario("cpu_frame")

    def test_texture_lru_budget_and_frames_in_flight(self):
        self.assertGreaterEqual(self.run_scenario("lru")["evictions"], 36)

    def test_texture_budget_follows_free_direct_memory(self):
        self.assertEqual(self.run_scenario("budget")["evictions"], 600 - 512)

    def test_driver_out_of_memory_frees_lru_and_reports(self):
        result = self.run_scenario("oom")
        self.assertEqual((result["oom"], result["budget_mib"]), (5, 10))  # 5 reactions in 3 + 60 + 2 frames, 1 event

    def test_invalid_arguments_and_missing_driver_features(self):
        self.run_scenario("invalid")

    def test_every_vulkan_failure_is_clean(self):
        result = self.run_scenario("sweep")
        self.assertGreater(result["failed_runs"], 80)
        self.assertGreater(result["claimed_failures"], 10)

    def test_probe_falls_back_before_point_of_no_return(self):
        self.run_scenario("probe")
        self.run_scenario("probe_device")

    def test_probe_success_and_claimed_failure(self):
        self.run_scenario("probe_ok")
        self.run_scenario("probe_claimed")

    def test_probe_scene_renders_on_cpu_for_every_frame(self):
        result = self.run_scenario("scene")
        self.assertGreater(result["instances"], 50)

    # Verifier additions (each failed on the implementer's version).
    def test_failed_attach_releases_partial_display_and_retry_works(self):
        result = self.run_scenario("attach_retry")
        self.assertGreaterEqual(result["retried"], 5)

    def test_frames_recover_after_any_single_frame_failure(self):
        self.assertGreater(self.run_scenario("recover")["failed_runs"], 20)

    def test_shutdown_presents_a_drawn_but_unpresented_frame(self):
        self.run_scenario("shutdown_pending")

    def test_full_hd_texture_fits_staging_larger_is_skipped(self):
        self.run_scenario("big_texture")

    def test_probe_every_failure_and_cpu_fallback_after_gpu_frame_failure(self):
        result = self.run_scenario("probe_sweep")
        self.assertGreater(result["cpu_after_gpu_failure"], 5)


def docker_image_present():
    if shutil.which("docker") is None:
        return False
    try:
        # `image ls -q`, not `inspect`: Docker Desktop's containerd store can list and run a tag `inspect` misses.
        run = subprocess.run(["docker", "image", "ls", "-q", radv_build.IMAGE], capture_output=True, text=True, timeout=30)
        return run.returncode == 0 and bool(run.stdout.strip())
    except (OSError, subprocess.TimeoutExpired):
        return False


class LavapipeViewsTests(unittest.TestCase):
    """Item 60 step 3: every view of tests/ui_screens_harness.c drawn by draw_vk on Mesa lavapipe (Docker)
    against the CPU raster of the same list: max <= 16, mean <= 1 level per channel (the probe scene
    tolerance). A control run without image sources must be caught."""

    @classmethod
    def setUpClass(cls):
        if os.environ.get("PS5PCGL_SKIP_LAVAPIPE") == "1" or not docker_image_present():
            raise unittest.SkipTest(f"Brak obrazu {radv_build.IMAGE} (scripts/radv_build.py build) lub Dockera")

    def test_every_view_matches_the_cpu_raster(self):
        harness, result = radv_build.lavapipe_views()
        names = [view["name"] for view in harness["views"]]
        self.assertEqual(harness["failed"], 0)
        try: from tests.test_ui_screens import VIEWS  # every view of the screens harness, in its order
        except ImportError: from test_ui_screens import VIEWS  # `unittest discover -s tests` (make test)
        self.assertEqual(names, VIEWS)
        self.assertEqual(len(result["views"]), len(names))
        report = radv_build.views_report(harness, result)
        for name, view in zip(names, result["views"]):
            self.assertLessEqual(view["max"], 16, f"{name}\n{report}")
            self.assertLessEqual(view["mean_x1000"], 1000, f"{name}\n{report}")
            self.assertLessEqual(view["anim_max"], 16, f"{name} (animating frame)\n{report}")
            self.assertLessEqual(view["anim_mean_x1000"], 1000, f"{name} (animating frame)\n{report}")
            self.assertEqual(view["partial_vs_full"], 0, f"{name}: CPU partial redraw differs from a full raster")
        self.assertTrue(result["ok"], report)
        self.assertEqual((result["vk_failed"], result["misses"], result["managed_end"]), (0, 0, 0))
        self.assertGreater(result["textures"], 4)    # covers really went through the GPU texture cache

    def test_small_texture_budget_evicts_and_uploads_again(self):
        # 3 MiB: more than one view needs (details-hd: hero + detail cover ~2.3 MiB), less than all covers
        harness, result = radv_build.lavapipe_views(budget_mib=3)
        self.assertTrue(result["ok"], radv_build.views_report(harness, result))
        self.assertEqual((result["budget_mib"], result["misses"]), (3, 0))
        self.assertGreaterEqual(result["evictions"], 3)
        self.assertGreater(result["textures"], 8)   # evicted covers came back as new uploads

    def test_control_run_without_images_is_caught(self):
        harness, result = radv_build.lavapipe_views(negative=True)
        self.assertFalse(result["ok"])
        self.assertGreater(result["outside"], 20)
        names = [view["name"] for view in harness["views"]]
        outside = {name for name, view in zip(names, result["views"]) if view["max"] > 16}
        self.assertIn("library", outside)
        self.assertNotIn("settings", outside)       # no images there: still identical


class CompileTests(unittest.TestCase):
    """Every flavour compiles; the default build carries no Vulkan code."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.out = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def compile(self, compiler, flags, source, env=None):
        obj = self.out / (Path(source).stem + f".{len(list(self.out.iterdir()))}.o")
        subprocess.run([str(compiler), "-std=c11", *flags, "-c", str(ROOT / source), "-o", str(obj)], check=True,
                       env=env)
        return obj

    def test_host_flavours(self):
        include = radv_build.headers_dir()
        for source in ["src/draw_vk.c", "src/gpu_probe.c"]:
            self.compile("/usr/bin/clang", ["-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "src")], source)
            if include:
                self.compile("/usr/bin/clang", ["-Wall", "-Wextra", "-Werror", "-DPS5PCGL_GPU=1", "-isystem",
                                                str(include), "-I", str(ROOT / "src")], source)

    def test_ps5_flavours_and_default_has_no_vulkan(self):
        if not (LLVM / "clang").is_file() or not (SDK / "bin/prospero-clang").is_file():
            self.skipTest("Brak LLVM 18 lub SDK v0.44")
        include = radv_build.headers_dir()
        if not (ROOT / "build/build_info.h").is_file():
            self.skipTest("Brak build/build_info.h (make native tworzy go)")
        env = dict(os.environ, PS5_PAYLOAD_SDK=str(SDK), LLVM_CONFIG=str(LLVM / "llvm-config"))
        for source in ["src/draw_vk.c", "src/gpu_probe.c"]:
            default = self.compile(LLVM / "clang", native_flags(False, None), source)
            undefined = subprocess.run([str(LLVM / "llvm-nm"), "-u", str(default)], capture_output=True, text=True,
                                       check=True).stdout
            self.assertNotIn("vk_icdGetInstanceProcAddr", undefined)
            self.assertNotIn("sceKernelAvailableDirectMemorySize", undefined)
            payload = self.out / (Path(source).stem + ".payload.o")
            subprocess.run([str(SDK / "bin/prospero-clang"), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I",
                            str(ROOT / "build"), "-I", str(ROOT / "src"), "-c", str(ROOT / source), "-o",
                            str(payload)], check=True, env=env)
            if include:
                gpu = self.compile(LLVM / "clang", native_flags(True, include), source)
                probe = self.compile(LLVM / "clang", [*native_flags(True, include), "-DPS5PCGL_GPU_PROBE=1"],
                                     source)
                symbols = subprocess.run([str(LLVM / "llvm-nm"), str(gpu), str(probe)], capture_output=True,
                                         text=True, check=True).stdout
                if source.endswith("draw_vk.c"):
                    self.assertIn("U vk_icdGetInstanceProcAddr", symbols)
                    self.assertIn("U setenv", symbols)
                    self.assertIn("U sceKernelAvailableDirectMemorySize", symbols)
                    self.assertIn("U diag_emit", symbols)
                else:
                    self.assertIn("T video_show_screen", symbols)
                    self.assertIn("U video_show_screen_cpu", symbols)
                    self.assertIn("w radv_ps5_winsys_heap_usage", symbols)


class ShaderTests(unittest.TestCase):
    def test_spirv_arrays_match_glsl(self):
        if radv_build.glslang_binary() is None:
            self.skipTest("Brak glslangValidator: scripts/radv_build.py glslang")
        radv_build.shaders(check=True)

    def test_arrays_are_valid_spirv_and_name_their_source(self):
        for glsl in sorted((ROOT / "src/shaders").glob("*.glsl")):
            inc = glsl.with_name(glsl.name.replace(".glsl", ".spv.inc")).read_text()
            self.assertIn("0x07230203u", inc.split("{", 1)[1][:40])
            self.assertIn(hashlib.sha256(glsl.read_bytes()).hexdigest(), inc)


class RadvLockTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name) / "radv"
        for name in radv_build.REQUIRED:
            if name == "SHA256SUMS":
                continue
            path = self.dir / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"x" + name.encode())
        data = radv_build.lock()
        self.data = json.loads(json.dumps(data))
        self.data["artifacts_dir"] = str(self.dir)
        self.data["artifacts_sha256"] = {}
        provenance = (f"x\nrevision: {data['sources']['mesa']['revision']}\nsdk: {data['sources']['sdk_fork']['revision']}"
                      f"\nps5_vulkan: {data['sources']['ps5_vulkan']['revision']}\n")
        (self.dir / "PROVENANCE.txt").write_text(provenance)
        builtins = self.dir / "lib/libclang_rt.builtins-x86_64.a"
        self.data["sources"]["clang_rt_builtins"]["member_sha256"] = hashlib.sha256(builtins.read_bytes()).hexdigest()
        self.write_sums()
        self.saved = radv_build.lock
        radv_build.lock = lambda: self.data

    def tearDown(self):
        radv_build.lock = self.saved
        self.tmp.cleanup()

    def write_sums(self):
        lines = [f"{hashlib.sha256(p.read_bytes()).hexdigest()}  ./{p.relative_to(self.dir)}"
                 for p in sorted(self.dir.rglob("*")) if p.is_file() and p.name != "SHA256SUMS"]
        (self.dir / "SHA256SUMS").write_text("\n".join(lines) + "\n")

    def test_verify_accepts_consistent_artifacts(self):
        self.assertEqual(radv_build.verify(quiet=True), self.dir)

    def test_verify_rejects_tampered_file(self):
        (self.dir / "lib/libvulkan_radeon.ps5.a").write_bytes(b"tampered")
        with self.assertRaisesRegex(RuntimeError, "Zmieniony artefakt"):
            radv_build.verify(quiet=True)

    def test_verify_rejects_wrong_revision_and_missing_files(self):
        (self.dir / "PROVENANCE.txt").write_text("revision: 0000\n")
        self.write_sums()
        with self.assertRaisesRegex(RuntimeError, "PROVENANCE"):
            radv_build.verify(quiet=True)
        (self.dir / "lib/libps5platform.a").unlink()
        with self.assertRaisesRegex(RuntimeError, "Brak artefaktow"):
            radv_build.verify(quiet=True)

    def test_verify_rejects_lock_mismatch(self):
        self.data["artifacts_sha256"] = {"lib/libvulkan_radeon.ps5.a": "0" * 64}
        with self.assertRaisesRegex(RuntimeError, "lockowi"):
            radv_build.verify(quiet=True)

    def test_verify_rejects_required_file_missing_from_sums(self):
        lines = [line for line in (self.dir / "SHA256SUMS").read_text().splitlines()
                 if "libvulkan_radeon" not in line]
        (self.dir / "SHA256SUMS").write_text("\n".join(lines) + "\n")
        (self.dir / "lib/libvulkan_radeon.ps5.a").write_bytes(b"swapped")
        with self.assertRaisesRegex(RuntimeError, "nie obejmuje"):
            radv_build.verify(quiet=True)

    def test_sums_reject_traversal(self):
        (self.dir / "SHA256SUMS").write_text("0" * 64 + "  ../../etc/passwd\n")
        with self.assertRaisesRegex(RuntimeError, "SHA256SUMS"):
            radv_build.verify(quiet=True)


class GpuLinkTests(unittest.TestCase):
    """The --gpu recipe of scripts/native_app.py on the Mac (needs the RADV
    artifacts from scripts/radv_build.py build)."""

    @classmethod
    def setUpClass(cls):
        try:
            cls.radv = radv_build.verify(quiet=True)
        except (RuntimeError, OSError) as error:
            raise unittest.SkipTest(f"Brak artefaktow RADV: {error}")
        if not (LLVM / "clang").is_file() or not (SDK / "bin/prospero-lld").is_file():
            raise unittest.SkipTest("Brak LLVM 18 lub SDK v0.44")
        import native_app
        cls.native_app = native_app

    def test_crt_patch_calls_ps5_fp_ieee_first(self):
        text = (self.native_app.VENDOR / "app_crt.cpp").read_text()
        patched = self.native_app.gpu_crt(text)
        self.assertEqual(patched.count("ps5_fp_ieee();"), 1)
        self.assertLess(patched.index("ps5_fp_ieee();"), patched.index("_init_env(process_parameters);"))
        with self.assertRaises(RuntimeError):
            self.native_app.gpu_crt(patched.replace("    _init_env(process_parameters);\n", ""))

    def test_minimal_gpu_title_links_and_converts(self):
        na = self.native_app
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            stubs = work / "stubs"
            stubs.mkdir()
            for so in sorted((SDK / "target/lib").glob("*.so")):
                (stubs / so.name).symlink_to(so)
            flags = native_flags(True, self.radv / "include")
            main = work / "main.c"
            main.write_text('#include "gpu_probe.h"\n#include "diagnostics.h"\n'
                            'void diag_emit(diag_event e,int r,int x){(void)e;(void)r;(void)x;}\n'
                            'int main(void){GpuProbeConfig c={.seconds=5,.cpu_frames=30};GpuProbeReport r;'
                            'return gpu_probe_run(&c,&r)?1:0;}\n')
            objects = []
            for source in [main, *[ROOT / "src" / n for n in ["draw_vk.c", "gpu_probe.c", "draw_list.c",
                                                               "draw_cpu.c", "font_atlas.c", "memory_budget.c", "i18n.c", "i18n_plural.c",
                                                               "native_lifecycle.c"]]]:
                obj = work / (source.stem + ".o")
                subprocess.run([str(LLVM / "clang"), "-std=c11", *flags, "-c", str(source), "-o", str(obj)],
                               check=True)
                objects.append(obj)
            crt_source = work / "app_crt_gpu.cpp"
            crt_source.write_text(na.gpu_crt((na.VENDOR / "app_crt.cpp").read_text()))
            crt = work / "app_crt.o"
            subprocess.run([str(LLVM / "clang++"), "-std=c++20", *flags, "-fno-exceptions", "-fno-rtti", "-c",
                            str(crt_source), "-o", str(crt)], check=True)
            env = dict(os.environ, PS5_PAYLOAD_SDK=str(SDK), LLVM_CONFIG=str(LLVM / "llvm-config"))
            pie = work / "llvm-pie.elf"
            imports = na.gpu_link(LLVM, env, self.radv, work, crt, objects, [], stubs, pie)
            self.assertIn("sceAgcDriverSubmitDcb", imports)
            self.assertIn("sceVideoOutSubmitFlip", imports)
            local = (work / "radv-platform-local.map").read_text()
            self.assertIn("        opendir;", local)
            self.assertNotIn("malloc;", local)
            symbols = subprocess.run([str(LLVM / "llvm-nm"), str(pie)], capture_output=True, text=True,
                                     check=True).stdout
            self.assertIn("vk_icdGetInstanceProcAddr", symbols)
            self.assertIn("ps5_fp_ieee", symbols)
            tool = ROOT / "build/native-host/ps5-native-tool"
            if tool.is_file():
                subprocess.run([str(tool), "link", "--in", str(pie), "--out", str(work / "eboot.elf"),
                                "--stub-dir", str(stubs), "--module-sdk", "0x02000009", "--companion-sdk",
                                "0x08050001", "--file-name", "eboot.elf"], check=True, capture_output=True)
                data = (work / "eboot.elf").read_bytes()
                self.assertEqual(data[:4], b"\x7fELF")


if __name__ == "__main__":
    unittest.main()
