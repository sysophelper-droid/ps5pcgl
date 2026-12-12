"""Draw list, CPU SDF backend and font atlas (docs/UI_RENDERER.md).

Golden images live in tests/fixtures/draw_golden/<scene>.png and are compared
byte for byte (RGBA). Regenerate after an intended visual change with
PS5PCGL_UPDATE_GOLDEN=1 and review the PNGs before committing them.
"""
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parent.parent
GOLDEN = ROOT / "tests/fixtures/draw_golden"
SOURCES = ["draw_list.c", "draw_cpu.c", "font_atlas.c", "ui_icons.c", "memory_budget.c", "i18n.c", "i18n_plural.c"]
MODULES = ["draw_list", "draw_cpu", "font_atlas", "ui_icons"]
ICON_SCENES = {"icons", "icon-sizes", "hints", "provider-logos"}
ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")


def png_encode(width, height, rgba):
    raw = b"".join(b"\0" + rgba[y * width * 4:(y + 1) * width * 4] for y in range(height))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)

    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def png_decode(data):
    """Decoder for the 8-bit RGBA, non-interlaced PNGs written by png_encode (any filter)."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos, idat, width = 8, b"", None
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if (depth, color, interlace) != (8, 6, 0):
                raise ValueError("unsupported PNG layout")
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    raw, stride, out, prev = zlib.decompress(idat), width * 4, bytearray(), bytearray(width * 4)
    for y in range(height):
        kind, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - 4] if i >= 4 else 0
            b, c = prev[i], prev[i - 4] if i >= 4 else 0
            if kind == 1:
                line[i] = (line[i] + a) & 255
            elif kind == 2:
                line[i] = (line[i] + b) & 255
            elif kind == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        out += line
        prev = line
    return width, height, bytes(out)


def build_harness(directory, name, sanitize=True):
    program = Path(directory) / name
    flags = ["-O1", "-g", "-fsanitize=address,undefined"] if sanitize else ["-O2"]
    subprocess.run(["/usr/bin/clang", "-std=c11", *flags, "-Wall", "-Wextra", "-Werror", "-DDRAW_LIST_TEST",
                    "-I", str(ROOT / "src"), *[str(ROOT / "src" / s) for s in SOURCES],
                    str(ROOT / "tests/draw_list_harness.c"), "-o", str(program)], check=True)
    return program


def render_scenes(program, directory):
    out = Path(directory)
    out.mkdir(parents=True, exist_ok=True)
    result = subprocess.run([str(program), "scenes", str(out)], check=True, capture_output=True, text=True, env=ENV)
    scenes = {}
    for line in result.stdout.splitlines():
        meta = json.loads(line)
        meta["rgba"] = (out / f"{meta['scene']}.rgba").read_bytes()
        scenes[meta["scene"]] = meta
    return scenes


def compare_golden(test, scenes, names):
    update = os.environ.get("PS5PCGL_UPDATE_GOLDEN") == "1"
    for name in sorted(names):
        meta = scenes[name]
        path = GOLDEN / f"{name}.png"
        if update:
            GOLDEN.mkdir(parents=True, exist_ok=True)
            path.write_bytes(png_encode(meta["width"], meta["height"], meta["rgba"]))
            continue
        with test.subTest(scene=name):
            test.assertTrue(path.is_file(), f"missing golden {path}")
            width, height, pixels = png_decode(path.read_bytes())
            test.assertEqual((width, height), (meta["width"], meta["height"]))
            if pixels != meta["rgba"]:
                diff = sum(1 for i in range(0, len(pixels), 4) if pixels[i:i + 4] != meta["rgba"][i:i + 4])
                test.fail(f"{name}: {diff} pixels differ from {path}")


class DrawListTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="ps5steam-draw-")
        cls.program = build_harness(cls.tmp.name, "draw-harness")
        cls.scenes = render_scenes(cls.program, Path(cls.tmp.name) / "scenes")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_json(self, *args, program=None):
        result = subprocess.run([str(program or self.program), *args], capture_output=True, text=True, env=ENV)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return json.loads(result.stdout)

    def test_api_limits_malformed_input_and_memory(self):
        report = self.run_json("checks")
        self.assertEqual(report["failures"], 0)
        self.assertEqual(report["managed_end"], 0)
        self.assertLess(report["sincos_error"], 1e-5)
        self.assertGreater(report["fuzz"]["invalid"], 0)

    def test_font_atlas_holds_every_glyph_once(self):
        atlas = self.run_json("checks")["atlas"]
        self.assertEqual(atlas["width"], 2048)
        self.assertEqual(atlas["glyphs"], 4 * 331)
        self.assertLessEqual(atlas["bytes"], 4 * 1024 * 1024)

    def test_damage_rectangle_update_equals_full_redraw(self):
        damage = self.run_json("checks")["damage"]
        self.assertEqual(damage["kind"], 1)
        self.assertEqual(damage["differences"], 0)
        self.assertLess(damage["w"] * damage["h"], 1920 * 1080 / 4)

    def test_scenes_record_cleanly(self):
        for name, meta in self.scenes.items():
            with self.subTest(scene=name):
                for key in ("dropped", "invalid", "stack_errors", "depth", "cpu_invalid"):
                    self.assertEqual(meta[key], 0, key)
                self.assertGreater(meta["drawn"], 0)
        self.assertEqual(self.scenes["images"]["missing_textures"], 1)  # the deliberately unknown texture id

    def test_primitive_and_scene_goldens(self):
        compare_golden(self, self.scenes, set(self.scenes) - ICON_SCENES)

    def test_output_is_independent_of_optimisation_and_sanitizers(self):
        program = build_harness(self.tmp.name, "draw-harness-o2", sanitize=False)
        optimised = render_scenes(program, Path(self.tmp.name) / "scenes-o2")
        for name, meta in self.scenes.items():
            with self.subTest(scene=name):
                self.assertEqual(optimised[name]["rgba"], meta["rgba"])

    def test_half_resolution_viewport_letterboxes_same_scene(self):
        half = self.scenes["library-half"]
        self.assertEqual((half["width"], half["height"]), (960, 540))
        self.assertEqual(half["instances"], self.scenes["library"]["instances"])

    def test_cpu_frame_time_1080p_library(self):
        program = build_harness(self.tmp.name, "draw-perf", sanitize=False)
        result = subprocess.run([str(program), "perf", "30"], check=True, capture_output=True, text=True)
        perf = json.loads(result.stdout)
        print(f"\n1080p library frame: render {perf['render_ms']:.2f} ms (best {perf['best_render_ms']:.2f} ms), "
              f"record {perf['record_ms']:.3f} ms, {perf['instances']} instances")
        # Target is < 12 ms on Apple M-series (docs/UI_RENDERER_VERIFICATION.md); the bound here
        # only catches regressions by an order of magnitude on a loaded machine.
        self.assertLess(perf["best_render_ms"], 60.0)


class Ps5FlavourTests(unittest.TestCase):
    """Each module compiles for the native app and the payload, with no libm imports."""

    @classmethod
    def setUpClass(cls):
        lock = json.loads((ROOT / "toolchain.lock.json").read_text())
        cls.sdk = ROOT / ".toolchain" / lock["sdk_version"] / "ps5-payload-sdk"
        cls.llvm = None
        brew = shutil.which("brew")
        if brew:
            prefix = subprocess.run([brew, "--prefix", lock["llvm_formula"]], capture_output=True, text=True)
            candidate = Path(prefix.stdout.strip()) / "bin"
            if (candidate / "clang").is_file():
                cls.llvm = candidate
        if not cls.llvm or not (cls.sdk / "bin/prospero-clang").is_file():
            raise unittest.SkipTest("PS5 toolchain not installed (make setup)")
        cls.tmp = tempfile.TemporaryDirectory(prefix="ps5steam-draw-ps5-")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def undefined(self, obj):
        out = subprocess.run([str(self.llvm / "llvm-nm"), "-u", str(obj)], check=True, capture_output=True, text=True)
        return {line.split()[-1] for line in out.stdout.splitlines() if line.strip()}

    def test_native_and_payload_objects(self):
        sdk = self.sdk
        native = ["-target", "x86_64-sie-ps5", "-fvisibility-nodllstorageclass=default", "-isysroot", str(sdk),
                  "-isystem", str(sdk / "target/include/c++/v1"), "-isystem", str(sdk / "target/include"),
                  "-fno-stack-protector", "-fno-plt", "-femulated-tls", "-O2", "-Wall", "-Wextra", "-Werror",
                  "-ffunction-sections", "-fdata-sections", "-DPS5PCGL_NATIVE_APP=1", "-I", str(ROOT / "src")]
        env = dict(os.environ, PS5_PAYLOAD_SDK=str(sdk), LLVM_CONFIG=str(self.llvm / "llvm-config"))
        allowed = {"__error", "memcpy", "memset", "memcmp", "strnlen", "memory_alloc", "memory_calloc", "i18n_text",
                   "memory_free"}
        for module in MODULES:
            with self.subTest(module=module):
                obj = Path(self.tmp.name) / f"{module}.native.o"
                subprocess.run([str(self.llvm / "clang"), "-std=c11", *native, "-c", str(ROOT / "src" / f"{module}.c"),
                                "-o", str(obj)], check=True)
                payload = Path(self.tmp.name) / f"{module}.payload.o"
                subprocess.run([str(sdk / "bin/prospero-clang"), "-std=c11", "-O2", "-g", "-Wall", "-Wextra",
                                "-Werror", "-I", str(ROOT / "src"), "-c", str(ROOT / "src" / f"{module}.c"),
                                "-o", str(payload)], check=True, env=env)
                for item in (obj, payload):
                    external = {s for s in self.undefined(item)
                                if not s.startswith(("dl_", "font_", "ui_"))}
                    self.assertLessEqual(external, allowed, item.name)


if __name__ == "__main__":
    unittest.main()
