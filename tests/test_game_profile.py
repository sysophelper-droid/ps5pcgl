"""Per-game profile: defaults, presets, bindings, detection vs overrides, binary record and store (src/game_profile.c)."""
import errno
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parent.parent
S_LOADED, S_ABSENT, S_CORRUPT, S_NEWER, S_SAVED, S_SAVE_FAILED, S_DETECTED, S_REMOVED = range(1, 9)
NONE_BUTTONS = {b: "none" for b in ["cross", "circle", "square", "triangle", "l1", "r1", "l2", "r2", "l3", "r3", "up", "down",
                                    "left", "right", "options", "create", "touchpad"]}


class GameProfileTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        work = Path(cls.tmp.name)
        common = ["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                  "-fno-sanitize-recover=undefined", "-I", str(ROOT / "src")]
        store = work / "private_store.o"
        subprocess.run(common + ["-Drename=gp_test_rename", "-Dunlink=gp_test_unlink", "-c", str(ROOT / "src/private_store.c"), "-o", str(store)], check=True)
        cls.harness = work / "game_profile_harness"
        subprocess.run(common + [str(ROOT / "tests/fixtures/game_profile/game_profile_harness.c"), str(ROOT / "src/game_profile.c"), str(ROOT / "src/i18n.c"), str(ROOT / "src/i18n_plural.c"),
                                 str(ROOT / "src/pe_image.c"), str(ROOT / "src/settings_platform.c"), str(store),
                                 "-o", str(cls.harness)], check=True)
        cls.work = work

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(dir=self.work))
        self.store = self.dir / "profiles"

    def run_harness(self, *args, env=None):
        result = subprocess.run([str(self.harness), *map(str, args)], capture_output=True, text=True, timeout=60,
                                env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0", **(env or {})})
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def record(self, appid=42, variant=1):
        path = self.dir / f"rec-{appid}-{variant}.bin"
        result = self.run_harness("encode", appid, variant, path)
        self.assertEqual((result["rc"], result["decoded"], result["identical"]), (0, 0, 1))
        return path.read_bytes()

    def decode(self, data):
        path = self.dir / "decode.bin"
        path.write_bytes(data)
        return self.run_harness("decode", path)

    @staticmethod
    def reseal(data):
        data = bytearray(data)
        struct.pack_into("<I", data, 12, len(data))
        struct.pack_into("<I", data, 20, zlib.crc32(bytes(data[24:]), zlib.crc32(bytes(data[:20]))) & 0xFFFFFFFF)
        return bytes(data)

    # Defaults, presets and bindings ------------------------------------------------------------------------------
    def test_defaults_are_xinput_auto_and_unknown(self):
        r = self.run_harness("defaults", 220)
        p = r["profile"]
        self.assertEqual(r["valid"], 0)
        self.assertEqual((p["appid"], p["input_mode"], p["preset"], p["graphics"], p["deadzone"], p["mouse_speed"]), (220, 0, 1, 0, 0, 1200))
        self.assertEqual((p["trigger_deadzone"], p["rumble"]), (0, 100))   # the runtime's own dead zones, full rumble
        self.assertEqual((p["compat"], p["drm"], p["last_played"], p["favorite"], p["overrides"], p["detected_valid"]), (0, 0, 0, 0, 0, 0))
        self.assertEqual(p["buttons"], NONE_BUTTONS)
        self.assertEqual(p["labels"], ["Pad Xbox", "Nieznany", "Nieznany", "auto", "xinput"])

    def test_presets(self):
        wasd = self.run_harness("preset", 2)
        p = wasd["profile"]
        self.assertEqual((wasd["rc"], wasd["valid"], p["input_mode"], p["preset"], p["mouse_stick"]), (0, 0, 2, 2, 2))
        self.assertEqual(p["sticks"], {"left_stick_up": "w", "left_stick_down": "s", "left_stick_left": "a", "left_stick_right": "d",
                                       "right_stick_up": "none", "right_stick_down": "none", "right_stick_left": "none",
                                       "right_stick_right": "none"})
        self.assertEqual((p["buttons"]["r2"], p["buttons"]["l2"], p["buttons"]["cross"], p["buttons"]["options"], p["buttons"]["l3"]),
                         ("mouse_left", "mouse_right", "space", "escape", "shift"))
        self.assertEqual(p["labels"][0], "Klawiatura i mysz")
        arrows = self.run_harness("preset", 3)["profile"]
        self.assertEqual([arrows["buttons"][k] for k in ("up", "down", "left", "right")], ["up", "down", "left", "right"])
        self.assertEqual(arrows["sticks"]["left_stick_up"], "up")
        self.assertEqual((arrows["buttons"]["cross"], arrows["labels"][4]), ("enter", "arrows"))
        x = self.run_harness("preset", 1)["profile"]
        self.assertEqual((x["input_mode"], x["mouse_stick"], x["buttons"]), (0, 0, NONE_BUTTONS))
        for bad in (0, 4, -1):
            self.assertEqual(self.run_harness("preset", bad)["rc"], -1)

    def test_binding_tokens_round_trip_and_parse_rules(self):
        # 255 keys + none + 3 mouse buttons + the 6 runtime .6 values (side buttons, wheel notches, 0x103..0x108)
        self.assertEqual(self.run_harness("tokens"), {"valid": 264, "roundtrip": 264, "small": -1})
        cases = {"A": 0x41, "z": 0x5A, "9": 0x39, "F12": 0x7B, "f24": 0x87, "Space": 0x20, "vk:0x5B": 0x5B, "VK:0x7": 0x7,
                 "mouse_left": 0x100, "mouse_middle": 0x102, "none": 0, "backquote": 0xC0, "quote": 0xDE,
                 "mouse_x1": 0x103, "mouse_x2": 0x104, "mouse_wheel_up": 0x105, "mouse_wheel_down": 0x106,
                 "mouse_wheel_left": 0x107, "Mouse_Wheel_Right": 0x108}
        bad = ["f0", "f25", "f01", "f-1", "vk:0xff", "vk:0x0", "vk:0x", "vk:0x123", "vk:5b", "", "unknown", "mouse", "aa", "ł",
               "mouse_wheel", "mouse_x3", "mouse_wheel_rightt", "mouse_wheel_right_and_more"]
        out = self.run_harness("parse", *cases, *bad)
        self.assertEqual(out[:len(cases)], [[0, v] for v in cases.values()])
        self.assertEqual(out[len(cases):], [[-1, 0]] * len(bad))

    # Detection and overrides -------------------------------------------------------------------------------------
    def detect(self, scenario):
        r = self.run_harness("detect", scenario)
        self.assertEqual((r["rc"], r["valid"]), (0, 0), r)
        self.assertEqual(r["events"][-1][0], S_DETECTED)
        return r["profile"]

    def test_detection_of_a_plain_steamworks_game(self):
        p = self.detect("game")
        self.assertEqual((p["executable"], p["arguments"], p["working_dir"], p["arch"], p["graphics"]), ("bin/Game.exe", "-windowed", "bin", 64, 1))
        self.assertEqual((p["compat"], p["reason"], p["drm"], p["compat_note"]), (0, 0, 2, ""))
        self.assertEqual(p["detected"]["imports"], 8 | 32 | 1024)
        p = self.detect("opengl_nodrm")
        self.assertEqual((p["graphics"], p["drm"], p["arch"]), (2, 1, 32))
        p = self.detect("steam_api_file")
        self.assertEqual((p["graphics"], p["drm"]), (4, 2))
        p = self.detect("dotnet")
        self.assertEqual((p["compat"], p["compat_note"]), (0, "aplikacja .NET: Wine Mono jest w runtime z .NET (0.2.0-ps5steam.4), starszy go nie ma"))

    def test_detection_reports_unsupported_with_polish_reason(self):
        cases = {
            "none": (1, "niewspierane: brak pliku wykonywalnego Windows", 0),
            "dll": (1, "niewspierane: wybrany plik jest biblioteką DLL", 2),
            "arm": (2, "niewspierane: nieobsługiwana architektura procesora", 2),
            "anticheat": (4, "niewspierane: anti-cheat", 5),
            "anticheat_import": (4, "niewspierane: anti-cheat", 5),
            "ubisoft": (3, "niewspierane: wymaga zewnętrznego launchera", 5),
            "stub21": (5, "niewspierane: SteamStub 2.1 (x86)", 3),
            "stub_tls": (5, "niewspierane: SteamStub 3.1 (x64), start z TLS", 3),
            "stub_unknown": (5, "niewspierane: SteamStub (nieznany wariant)", 3),
        }
        for scenario, (reason, note, drm) in cases.items():
            with self.subTest(scenario=scenario):
                p = self.detect(scenario)
                self.assertEqual((p["compat"], p["reason"], p["compat_note"], p["drm"]), (3, reason, note, drm))
                self.assertEqual(p["labels"][1], "Niewspierane")

    def test_steamstub_states(self):
        p = self.detect("stub31")
        self.assertEqual((p["compat"], p["drm"], p["unwrapped"], p["detected"]["variant"], p["detected"]["stub_app"]), (0, 3, "", 5, 480))
        p = self.detect("stub31_unwrapped")
        self.assertEqual((p["compat"], p["drm"], p["unwrapped"], p["labels"][2]), (0, 4, "bin/Game.ps5steam.exe", "SteamStub (zdjęty na kopii)"))
        p = self.detect("stub21_unwrapped_bad")
        self.assertEqual((p["compat"], p["drm"], p["unwrapped"]), (3, 3, ""))

    def test_user_overrides_survive_detection_and_reset_restores_detected_values(self):
        r = self.run_harness("overrides")
        a = r["after_redetect"]
        self.assertEqual((a["executable"], a["arguments"], a["working_dir"], a["graphics"]), ("bin/Other.exe", "-user", "", 2))
        self.assertEqual((a["input_mode"], a["preset"], a["deadzone"], a["compat"], a["compat_note"]), (2, 2, 40, 1, "działa"))
        self.assertEqual((a["detected"]["compat"], a["detected"]["reason"], a["drm"]), (3, 5, 3))
        b = r["after_reset"]
        self.assertEqual((b["executable"], b["arch"], b["arguments"], b["graphics"]), ("bin/Game.exe", 64, "-user", 2))
        self.assertEqual((b["input_mode"], b["preset"], b["deadzone"], b["compat"], b["compat_note"]),
                         (0, 1, 0, 3, "niewspierane: SteamStub 2.1 (x86)"))
        self.assertEqual(b["overrides"], 2 | 4 | 8)
        c = r["after_reset_all"]
        self.assertEqual((c["overrides"], c["arguments"], c["working_dir"], c["graphics"]), (0, "-windowed", "bin", 1))
        self.assertEqual((r["played"], r["valid"]), (1761300123, 0))

    def test_default_controls_follow_old_game_imports(self):
        D3D8, D3D9, D3D11, D3D12, DXGI, OPENGL, VULKAN, DDRAW, MSCOREE, XINPUT, DINPUT = (1, 2, 8, 16, 32, 64, 128, 256, 2048, 4096, 8192)
        XI, ARROWS = 1, 3
        cases = [(DDRAW | DINPUT, ARROWS), (DDRAW, ARROWS), (D3D8, ARROWS), (D3D8 | DINPUT, ARROWS), (DINPUT, ARROWS),
                 (DDRAW | OPENGL, ARROWS), (0, XI), (OPENGL, XI), (OPENGL | DINPUT, XI), (D3D9 | DINPUT, XI), (D3D9, XI),
                 (D3D11 | DXGI | DINPUT, XI), (D3D12, XI), (VULKAN | DINPUT, XI), (DDRAW | XINPUT, XI), (DINPUT | XINPUT, XI),
                 (D3D8 | D3D9, XI), (DDRAW | MSCOREE, XI)]
        out = self.run_harness("preset_for", *[c[0] for c in cases])
        self.assertEqual(out, [[c[1] for c in cases], XI])   # no detection: XInput
        for scenario, (mode, preset) in {"old_ddraw": (2, 3), "old_d3d8": (2, 3), "old_dinput": (2, 3), "dinput_d3d9": (0, 1),
                                         "ddraw_xinput": (0, 1), "no_imports": (0, 1), "game": (0, 1), "none": (0, 1),
                                         "dotnet": (0, 1)}.items():
            with self.subTest(scenario=scenario):
                p = self.detect(scenario)
                self.assertEqual((p["input_mode"], p["preset"], p["overrides"] & 16), (mode, preset, 0))
                if preset == 3:
                    self.assertEqual((p["buttons"]["cross"], p["sticks"]["left_stick_up"], p["mouse_stick"]), ("enter", "up", 2))

    def test_default_pad_is_chosen_per_game(self):
        """Default pad (no player choice, Xbox preset): the native DualSense only with the runtime capability AND a
        detected native DualSense signal (SDL2/SDL3, libScePad, Unity Input System, Rewired) - in mode = dualsense XInput
        sees no controller, so every other game keeps the Xbox pad. The keyboard default of old games and every player
        choice stay as stored."""
        XI, DS, KB = 0, 1, 2
        self.assertEqual(self.run_harness("input_effective"),
                         [[1, XI, XI], [1, XI, XI], [0, KB, KB], [0, XI, XI], [0, DS, DS], [0, XI, XI],
                          [1, XI, DS], [1, XI, DS], [1, XI, DS], [1, XI, DS], [0, XI, XI], [0, KB, KB], [0, XI, XI]])

    def test_dualsense_default_needs_real_support_and_trine_2_keeps_the_xbox_pad(self):
        """Console 2026-10-27: Trine 2 got "DualSense (automatycznie)" and its right stick read the L2 axis. Only a build
        that really reads the DualSense counts (content markers: SDL with HIDAPI PS5, Unity Input System / Rewired with
        their DualSense layout, Sony's libScePad, a known list); the library alone keeps the Xbox pad. Trine 2 (35720) is
        on the Xbox list whatever its files say; Sony's PC ports are DualSense without any detection."""
        XI, DS = 0, 1
        cases = [(220, "sdl", 1), (220, "sdl_old", 0), (220, "unity_input", 1), (220, "unity_plain", 0), (220, "rewired", 1),
                 (220, "rewired_plain", 0), (220, "scepad", 1), (220, "game", 0), (35720, "sdl_old", 0), (35720, "sdl", 0),
                 (35720, "scepad", 0), (2215430, "-", 1), (1888930, "game", 1), (220, "-", 0),
                 ((1 << 28) | 35720, "sdl", 1)]   # an Epic game with the same local number is not Trine 2
        out = self.run_harness("pad_default", *[x for c in cases for x in c[:2]])
        for (appid, scenario, native), got in zip(cases, out):
            with self.subTest(appid=appid, scenario=scenario):
                self.assertEqual(got, [0, native, XI, DS if native else XI])

    def test_player_controls_are_never_replaced_by_the_default(self):
        r = self.run_harness("input_choice")
        k = r["kept"]
        self.assertEqual((k["input_mode"], k["preset"], k["deadzone"], k["overrides"]), (2, 2, 40, 16))
        self.assertEqual(k["detected"]["imports"], 256 | 8192)
        s = r["reset"]
        self.assertEqual((s["input_mode"], s["preset"], s["deadzone"], s["overrides"]), (2, 3, 0, 0))   # back to the detected default
        m = r["modern"]
        self.assertEqual((m["input_mode"], m["preset"], m["buttons"]["cross"]), (0, 1, "none"))          # a new detection, no choice

    # Binary record -------------------------------------------------------------------------------------------------
    def test_record_round_trip_and_capacity(self):
        result = self.run_harness("encode", 7, 1, self.dir / "r.bin")
        self.assertEqual((result["rc"], result["identical"], result["small"], result["small_errno"]), (0, 1, -1, errno.ENOSPC))
        data = (self.dir / "r.bin").read_bytes()
        self.assertEqual(data[:8], b"PS5GPRF\0")
        self.assertEqual(struct.unpack_from("<III", data, 8), (1, len(data), 7))
        self.assertEqual(struct.unpack_from("<I", data, 20)[0], zlib.crc32(data[24:], zlib.crc32(data[:20])) & 0xFFFFFFFF)
        p = self.decode(data)["profile"]
        self.assertEqual((p["executable"], p["arguments"], p["compat_note"], p["mouse_speed"]),
                         ("Bin/Win64/Gra Zażółć.exe", '-novid -lang=pl "-x y"', "dźwięk trzeszczy", 1501))
        self.assertEqual((p["buttons"]["touchpad"], p["last_played"], p["unwrapped"]), ("vk:0x5b", 1761300001, "Bin/Win64/Gra.ps5steam.exe"))

    def test_notes_are_stored_as_codes_and_old_polish_notes_become_codes(self):
        """docs/I18N.md (E3): a compatibility note is a GAME_NOTE_* code - the record's note string holds the token
        "#n<code>.<variant>.<arch>" (same layout and version, so older builds keep reading it); a Polish sentence written
        by an older build is recognised on read; other text stays text without a code."""
        data = self.record()
        old = "dźwięk trzeszczy".encode()
        at = data.index(struct.pack("<H", len(old)) + old)

        def with_note(text):
            raw = text.encode()
            return self.reseal(data[:at] + struct.pack("<H", len(raw)) + raw + data[at + 2 + len(old):])

        cases = [("#n7.3.32", 0, "niewspierane: SteamStub 2.1 (x86)", [7, 3, 32], "unsupported: SteamStub 2.1 (x86)"),
                 ("#n9.0.0", 0, "aplikacja .NET: Wine Mono jest w runtime z .NET (0.2.0-ps5steam.4), starszy go nie ma", [9, 0, 0],
                  ".NET app: Wine Mono ships with runtime 0.2.0-ps5steam.4; older runtimes lack it"),
                 ("ostatnia sesja: brak obrazu", 0, "ostatnia sesja: brak obrazu", [11, 0, 0], "last session: no picture"),
                 ("niewspierane: SteamStub 3.1 (x64), start z TLS", 0, "niewspierane: SteamStub 3.1 (x64), start z TLS", [8, 5, 64],
                  "unsupported: SteamStub 3.1 (x64), TLS start"),
                 ("#n99.0.0", 0, "", [0, 0, 0], ""),            # a code of a newer build: no text
                 ("#n7.9.32", 0, "", [0, 0, 0], ""),            # a token this build cannot use: no text
                 ("dźwięk trzeszczy", 0, "dźwięk trzeszczy", [0, 0, 0], "")]
        for text, rc, note, code, english in cases:
            with self.subTest(note=text):
                r = self.decode(with_note(text))
                self.assertEqual(r["rc"], rc, r)
                if rc == 0:
                    p = r["profile"]
                    self.assertEqual((p["compat_note"], p["compat_code"], p["compat_note_en"]), (note, code, english))
        # Detection writes the token; the record still has the lowest version (1) and decodes to the same profile.
        r = self.decode(with_note("#n1.0.0"))
        self.assertEqual(r["profile"]["compat_code"], [1, 0, 0])
        self.assertEqual(struct.unpack_from("<I", with_note("#n1.0.0"), 8)[0], 1)
        p = self.detect("stub_tls")
        self.assertEqual((p["compat_code"], p["detected"]["note_code"], p["compat_note_en"]),
                         ([8, 5, 64], [8, 5, 64], "unsupported: SteamStub 3.1 (x64), TLS start"))

    def test_every_single_byte_corruption_and_truncation_is_rejected(self):
        data = self.record()
        for i in range(len(data)):
            with self.subTest(byte=i):
                corrupt = bytearray(data)
                corrupt[i] ^= 0x41
                self.assertEqual(self.decode(bytes(corrupt))["rc"], -1)
        for n in (0, 8, 23, 24, 25, len(data) // 2, len(data) - 1):
            self.assertEqual(self.decode(data[:n]), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.decode(data + b"\0")["rc"], -1)
        self.assertEqual(self.decode(self.reseal(data + b"\0"))["errno"], errno.EINVAL)

    def test_resealed_semantic_corruption_is_rejected(self):
        data = self.record()

        def patched(offset, fmt, value):
            d = bytearray(data)
            struct.pack_into(fmt, d, offset, value)
            return self.reseal(bytes(d))
        cases = {"deadzone": patched(33, "<B", 200), "input_mode": patched(30, "<B", 9), "pad": patched(39, "<B", 1),
                 "mouse_speed": patched(40, "<H", 0), "binding": patched(42, "<H", 0x1FF), "appid_zero": patched(16, "<I", 0),
                 "string_too_long": patched(100, "<H", 400), "string_nul": patched(102, "<B", 0)}
        for name, d in cases.items():
            with self.subTest(case=name):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        newer = bytearray(data)
        struct.pack_into("<I", newer, 8, 16)
        self.assertEqual(self.decode(bytes(newer)), {"rc": -1, "errno": errno.ENOTSUP})
        self.assertEqual(self.run_harness("invalid"), [-1] * 79 + [0, 0])

    def test_version_2_record_carries_the_directdraw_choice_and_version_1_still_loads(self):
        # Default DirectDraw: still written as version 1 (older builds keep reading and saving it).
        v1 = self.record(variant=1)
        self.assertEqual((struct.unpack_from("<I", v1, 8)[0], v1[39]), (1, 0))
        self.assertEqual(self.decode(v1)["profile"]["ddraw"], 0)
        # Wine's builtin ddraw: version 2, the former padding byte @39 holds the choice, same size.
        v2 = self.record(variant=3)
        self.assertEqual((struct.unpack_from("<I", v2, 8)[0], v2[39], len(v2)), (2, 1, len(v1)))
        p = self.decode(v2)["profile"]
        self.assertEqual((p["ddraw"], p["executable"], p["mouse_speed"]), (1, "Bin/Win64/Gra Zażółć.exe", 1503))
        # A version 1 record upgraded in place (old file + the new byte) decodes; values above 1 do not.
        upgraded = bytearray(v1)
        struct.pack_into("<I", upgraded, 8, 2)
        upgraded[39] = 1
        self.assertEqual(self.decode(self.reseal(bytes(upgraded)))["profile"]["ddraw"], 1)
        upgraded[39] = 0
        self.assertEqual(self.decode(self.reseal(bytes(upgraded)))["profile"]["ddraw"], 0)
        upgraded[39] = 2
        self.assertEqual(self.decode(self.reseal(bytes(upgraded))), {"rc": -1, "errno": errno.EINVAL})
        # Store: version 2 written, loaded and replaced by a version 1 record when the choice goes back to default.
        self.assertEqual(self.run_harness("save", self.store, 12, 3)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-12.bin").read_bytes(), 8)[0], 2)
        loaded = self.run_harness("load", self.store, 12)
        self.assertEqual((loaded["rc"], loaded["profile"]["ddraw"]), (0, 1))
        self.assertEqual(self.run_harness("save", self.store, 12, 1)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-12.bin").read_bytes(), 8)[0], 1)

    def test_version_3_record_carries_the_runtime_options_and_older_versions_still_load(self):
        v1, v2 = self.record(variant=1), self.record(variant=3)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, v2)], [1, 2])
        for r in (v1, v2):   # older records: default runtime options
            self.assertEqual(self.decode(r)["profile"]["runtime"], {"desktop": [0, 0], "scaling": 0, "view": 0, "show_fps": 0, "cpu": 0,
                                                                  "threads": 0, "shared_input": 0, "fast_clock": 0, "env": []})
        v3 = self.record(variant=4)
        self.assertEqual(struct.unpack_from("<I", v3, 8)[0], 3)
        rt = self.decode(v3)["profile"]["runtime"]
        self.assertEqual(rt, {"desktop": [1280, 720], "scaling": 1, "view": 1, "show_fps": 1, "cpu": 2, "threads": 1, "shared_input": 1,
                              "fast_clock": 1, "env": ["DXVK_LOG_LEVEL=none", "PW_NATIVE_PROFILE=1"]})
        # The block follows the version 2 layout (same sample sizes): 12 fixed bytes, then the env strings.
        self.assertEqual(len(v3), len(v1) + 12 + 2 * (2 + 19))
        self.assertEqual(v3[len(v1):len(v1) + 12], struct.pack("<HH8B", 1280, 720, 1, 1, 1, 2, 1, 1, 1, 2))
        # The largest profile still fits the record limit.
        big = self.run_harness("encode", 9, 5, self.dir / "big.bin")
        self.assertEqual((big["rc"], big["identical"]), (0, 1))
        self.assertLessEqual(big["size"], 4096)
        self.assertGreater(big["size"], 3300)
        # Resealed corruption of the block: env count above 5, an env entry the runtime refuses, a truncated block.
        def patched(offset, value):
            d = bytearray(v3)
            d[offset] = value
            return self.reseal(bytes(d))
        base = len(v1)
        for name, d in {"scaling": patched(base + 4, 3), "env_count": patched(base + 11, 6), "env_count_short": patched(base + 11, 3),
                        "env_char": patched(base + 14, ord("a")), "truncated": self.reseal(v3[:-3])}.items():
            with self.subTest(case=name):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        # Store: version 3 saved and loaded, then back to version 1 once the options are default again.
        self.assertEqual(self.run_harness("save", self.store, 14, 4)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-14.bin").read_bytes(), 8)[0], 3)
        self.assertEqual(self.run_harness("load", self.store, 14)["profile"]["runtime"]["desktop"], [1280, 720])
        self.assertEqual(self.run_harness("save", self.store, 14, 1)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-14.bin").read_bytes(), 8)[0], 1)

    def test_version_4_record_carries_the_cloud_switch_and_default_on_keeps_the_lower_versions(self):
        """'Synchronizacja Steam Cloud: Wyłączona' (Profil gry): one byte after the runtime block, record version 4 -
        written only when Steam Cloud is off, so the default (on) never raises the version of a record."""
        v1, v3 = self.record(variant=1), self.record(variant=4)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, v3)], [1, 3])
        for r in (v1, v3):
            self.assertEqual(self.decode(r)["profile"]["cloud_off"], 0)
        off, both = self.record(variant=6), self.record(variant=7)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (off, both)], [4, 4])
        # Version 4 = the version 3 layout (a default runtime block of 12 bytes) + the switch byte.
        self.assertEqual(len(off), len(v1) + 12 + 1)
        self.assertEqual((off[len(v1):len(v1) + 12], off[-1]), (bytes(12), 1))
        self.assertEqual((both[-1], len(both)), (1, len(v3) + 1))
        p = self.decode(off)["profile"]
        self.assertEqual((p["cloud_off"], p["runtime"]["desktop"]), (1, [0, 0]))
        self.assertEqual(self.decode(both)["profile"]["runtime"]["desktop"], [1280, 720])
        # Damaged: a value above 1, a missing byte, a version 3 record carrying an extra byte.
        bad = bytearray(off); bad[-1] = 2
        for name, d in {"value": self.reseal(bytes(bad)), "truncated": self.reseal(off[:-1]),
                        "v3_extra": self.reseal(bytes(v3) + b"\x01")}.items():
            with self.subTest(case=name):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        # Store: version 4 saved and loaded; back on -> version 1 again (older builds read and launch it).
        self.assertEqual(self.run_harness("save", self.store, 15, 6)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-15.bin").read_bytes(), 8)[0], 4)
        self.assertEqual(self.run_harness("load", self.store, 15)["profile"]["cloud_off"], 1)
        self.assertEqual(self.run_harness("save", self.store, 15, 1)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-15.bin").read_bytes(), 8)[0], 1)

    def test_version_5_record_carries_the_steam_emulation_choice(self):
        """'Emulacja Steam' (Profil gry): one byte after the Cloud switch, record version 5 - written only when the
        player chose library or steamclient, so the default (automatic) never raises the version of a record."""
        v1, client = self.record(variant=1), self.record(variant=8)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, client)], [1, 5])
        # Version 5 = the version 4 layout (runtime block of 12 bytes + Cloud byte 0) + the mode byte.
        self.assertEqual(len(client), len(v1) + 12 + 2)
        self.assertEqual(client[-2:], bytes([0, 2]))
        p = self.decode(client)["profile"]
        self.assertEqual((p["steam_mode"], p["cloud_off"]), (2, 0))
        self.assertEqual(self.decode(v1)["profile"]["steam_mode"], 0)
        bad = bytearray(client); bad[-1] = 3
        for name, d in {"value": self.reseal(bytes(bad)), "truncated": self.reseal(client[:-1])}.items():
            with self.subTest(case=name):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.run_harness("save", self.store, 16, 8)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-16.bin").read_bytes(), 8)[0], 5)
        self.assertEqual(self.run_harness("load", self.store, 16)["profile"]["steam_mode"], 2)
        self.assertEqual(self.run_harness("save", self.store, 16, 1)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-16.bin").read_bytes(), 8)[0], 1)

    def test_version_6_record_carries_the_wine_diagnostic_log_level(self):
        """'Log diagnostyczny Wine' (Opcje runtime): one byte after the Steam emulation byte, record version 6 - written
        only when the log is on, so the default (off) never raises the version of a record."""
        v1, log = self.record(variant=1), self.record(variant=9)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, log)], [1, 6])
        # Version 6 = the version 5 layout (runtime block of 12 bytes + Cloud byte 0 + emulation byte 0) + the level byte.
        self.assertEqual(len(log), len(v1) + 12 + 3)
        self.assertEqual(log[-3:], bytes([0, 0, 2]))
        p = self.decode(log)["profile"]
        self.assertEqual((p["wine_debug"], p["steam_mode"], p["cloud_off"]), (2, 0, 0))
        self.assertEqual(self.decode(v1)["profile"]["wine_debug"], 0)
        bad = bytearray(log); bad[-1] = 3
        for name, d in {"value": self.reseal(bytes(bad)), "truncated": self.reseal(log[:-1])}.items():
            with self.subTest(case=name):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.run_harness("save", self.store, 17, 9)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-17.bin").read_bytes(), 8)[0], 6)
        self.assertEqual(self.run_harness("load", self.store, 17)["profile"]["wine_debug"], 2)
        self.assertEqual(self.run_harness("save", self.store, 17, 1)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-17.bin").read_bytes(), 8)[0], 1)

    def test_version_7_record_carries_pad_tuning_and_reads_the_old_dead_zone_default_as_none(self):
        """Pad tuning ([input] stick_deadzone / trigger_deadzone / rumble of runtime 0.2.0-ps5steam.4): two bytes after the
        Wine log byte, record version 7, written only off the defaults (0, 0, 100). The dead zone byte of versions 1-6
        held the never-applied default 20: read back as 0 (the runtime's own); a player's 40 stays, 70 becomes 50."""
        v1, tuned, rumble = self.record(variant=1), self.record(variant=10), self.record(variant=11)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, tuned, rumble)], [1, 7, 7])
        self.assertEqual(len(tuned), len(v1) + 12 + 3 + 2)
        self.assertEqual(tuned[-5:], bytes([0, 0, 0, 10, 60]))
        self.assertEqual(tuned[33], 33)
        p = self.decode(tuned)["profile"]
        self.assertEqual((p["deadzone"], p["trigger_deadzone"], p["rumble"]), (33, 10, 60))
        self.assertEqual(self.decode(rumble)["profile"]["rumble"], 0)
        for old, now in ((20, 0), (0, 0), (40, 40), (50, 50), (70, 50), (90, 50)):
            with self.subTest(old=old):
                d = bytearray(v1); d[33] = old
                q = self.decode(self.reseal(bytes(d)))["profile"]
                self.assertEqual((q["deadzone"], q["trigger_deadzone"], q["rumble"]), (now, 0, 100))
        for name, (at, value) in {"stick": (33, 51), "trigger": (-2, 51), "rumble": (-1, 101)}.items():
            with self.subTest(case=name):
                d = bytearray(tuned); d[at] = value
                self.assertEqual(self.decode(self.reseal(bytes(d))), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.decode(self.reseal(tuned[:-1])), {"rc": -1, "errno": errno.EINVAL})
        d = bytearray(v1); d[33] = 91
        self.assertEqual(self.decode(self.reseal(bytes(d))), {"rc": -1, "errno": errno.EINVAL})   # outside the v1-v6 range
        self.assertEqual(self.run_harness("save", self.store, 18, 10)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-18.bin").read_bytes(), 8)[0], 7)
        loaded = self.run_harness("load", self.store, 18)["profile"]
        self.assertEqual((loaded["deadzone"], loaded["trigger_deadzone"], loaded["rumble"]), (33, 10, 60))
        self.assertEqual(self.run_harness("save", self.store, 18, 1)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-18.bin").read_bytes(), 8)[0], 1)

    def test_version_8_record_carries_the_game_language_override(self):
        """'Język gry' (Profil gry): one byte after the pad tuning, record version 8 - written only when the player chose a
        language for the game, so "Domyślny" (0) never raises the version; versions 1-7 read as "Domyślny"."""
        v1, v7, lang = self.record(variant=1), self.record(variant=10), self.record(variant=12)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, v7, lang)], [1, 7, 8])
        self.assertEqual(len(lang), len(v1) + 12 + 3 + 2 + 1)
        self.assertEqual(lang[-3:], bytes([0, 100, 4]))   # default tuning (trigger 0, rumble 100), then francuski
        self.assertEqual(self.decode(lang)["profile"]["language"], 4)
        self.assertEqual(self.decode(v1)["profile"]["language"], 0)
        self.assertEqual(self.decode(v7)["profile"]["language"], 0)
        for case, d in {"index": self.reseal(lang[:-1] + bytes([31])), "missing": self.reseal(lang[:-1]),
                        "v7_extra": self.reseal(v7 + b"\x04")}.items():
            with self.subTest(case=case):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.run_harness("save", self.store, 19, 12)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-19.bin").read_bytes(), 8)[0], 8)
        self.assertEqual(self.run_harness("load", self.store, 19)["profile"]["language"], 4)
        self.assertEqual(self.run_harness("save", self.store, 19, 1)["rc"], 0)   # back to "Domyślny": version 1 again
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-19.bin").read_bytes(), 8)[0], 1)

    def test_version_9_record_carries_the_dualsense_extras_switch_and_extended_overlay(self):
        """Runtime 0.2.0-ps5steam.5 (docs/RUNTIME_05.md section 0): five bytes after the language - trigger_rumble,
        trigger_resistance, light_bar, input_switch, switch_preset - and the show_fps byte may hold 2 (extended overlay,
        DXVK_HUD). Written only off the defaults; versions 1-8 read as 0, and a version 3-8 record with show_fps 2 is damaged."""
        v1, v8, ds, hud = self.record(variant=1), self.record(variant=12), self.record(variant=13), self.record(variant=14)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, v8, ds, hud)], [1, 8, 9, 9])
        self.assertEqual(len(ds), len(v8) + 5)
        self.assertEqual(ds[-6:], bytes([0, 40, 25, 4, 1, 1]))   # language 0, then the five bytes
        p = self.decode(ds)["profile"]
        self.assertEqual((p["trigger_rumble"], p["trigger_resistance"], p["light_bar"], p["input_switch"], p["switch_preset"]),
                         (40, 25, 4, 1, 1))
        self.assertEqual(self.decode(hud)["profile"]["runtime"]["show_fps"], 2)
        self.assertEqual(hud[-5:], bytes(5))
        for r in (v1, v8):
            q = self.decode(r)["profile"]
            self.assertEqual((q["trigger_rumble"], q["trigger_resistance"], q["light_bar"], q["input_switch"], q["switch_preset"]),
                             (0, 0, 0, 0, 0))
        # show_fps = 2 inside a version 8 record (its byte sits in the runtime block): refused, as an older build would.
        fps_at = len(hud) - 5 - 1 - 2 - 1 - 1 - 1 - 8 + 2
        self.assertEqual(hud[fps_at], 2)
        v8_hud = bytearray(hud[:-5])
        struct.pack_into("<I", v8_hud, 8, 8)
        self.assertEqual(self.decode(self.reseal(bytes(v8_hud))), {"rc": -1, "errno": errno.EINVAL})
        v8_fps1 = bytearray(v8_hud)
        v8_fps1[fps_at] = 1
        self.assertEqual(self.decode(self.reseal(bytes(v8_fps1)))["rc"], 0)
        # The keys of the in-game switch alone (the switch is always on since 2026-10-30): version 9, kept.
        keys = self.record(variant=15)
        self.assertEqual(struct.unpack_from("<I", keys, 8)[0], 9)
        q = self.decode(keys)["profile"]
        self.assertEqual((q["input_switch"], q["switch_preset"]), (0, 2))
        for case, d in {"light_bar": self.reseal(ds[:-3] + bytes([8, 1, 1])), "switch": self.reseal(ds[:-2] + bytes([2, 1])),
                        "preset": self.reseal(ds[:-1] + bytes([3])), "rumble": self.reseal(ds[:-5] + bytes([101]) + ds[-4:]),
                        "missing": self.reseal(ds[:-1]), "v8_extra": self.reseal(v8 + b"\x01")}.items():
            with self.subTest(case=case):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.run_harness("save", self.store, 21, 13)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-21.bin").read_bytes(), 8)[0], 9)
        self.assertEqual(self.run_harness("load", self.store, 21)["profile"]["light_bar"], 4)
        self.assertEqual(self.run_harness("save", self.store, 21, 1)["rc"], 0)   # all default again: version 1
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-21.bin").read_bytes(), 8)[0], 1)

    def test_version_10_record_carries_own_wine_channels(self):
        """'Własne kanały Wine' (Opcje runtime, 2026-10-30): one string (u16 length + bytes) after the version 9 bytes, record
        version 10 - written only when set; versions 1-9 read as "". The list is a [debug] winedebug value ([a-z0-9_+-,]{1,95})."""
        v1, own = self.record(variant=1), self.record(variant=16)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, own)], [1, 10])
        self.assertEqual(own[-11:], struct.pack("<H", 9) + b"+reg,+seh")
        self.assertEqual(own[-16:-11], bytes(5))   # version 9 bytes at their defaults
        self.assertEqual(self.decode(own)["profile"]["wine_channels"], "+reg,+seh")
        self.assertEqual(self.decode(v1)["profile"]["wine_channels"], "")
        for case, d in {"chars": self.reseal(own[:-9] + b"+REG,+seh"), "empty": self.reseal(own[:-11] + struct.pack("<H", 0)),
                        "missing": self.reseal(own[:-11]), "truncated": self.reseal(own[:-1])}.items():
            with self.subTest(case=case):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.run_harness("save", self.store, 22, 16)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-22.bin").read_bytes(), 8)[0], 10)
        self.assertEqual(self.run_harness("load", self.store, 22)["profile"]["wine_channels"], "+reg,+seh")
        self.assertEqual(self.run_harness("save", self.store, 22, 1)["rc"], 0)   # removed: version 1 again
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-22.bin").read_bytes(), 8)[0], 1)
        # The own list wins over the level; an invalid one gives the title's default (no [debug] winedebug).
        self.assertEqual(self.run_harness("own_channels"), ["+reg,+seh", None, "warn+all,+seh,+loaddll,+process,+file,+module"])

    def test_version_11_record_carries_the_runtime_06_mouse_bindings(self):
        """Runtime 0.2.0-ps5steam.6 (mouse_wheel): binding words 0x103..0x108 (mouse_x1, mouse_x2, mouse_wheel_*) - record version
        11, written only when a binding uses one; the wine_channels string is then always present (may be ""). Versions 1-10
        with such a word are corrupt, so an older build reads a version 11 record as newer (ENOTSUP) and keeps it."""
        wheel, both, own = self.record(variant=17), self.record(variant=18), self.record(variant=16)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (wheel, both, own)], [11, 11, 10])
        self.assertEqual(wheel[-2:], struct.pack("<H", 0))                       # empty own channels, still written
        self.assertEqual(both[-11:], struct.pack("<H", 9) + b"+reg,+seh")
        self.assertEqual(struct.unpack_from("<HH", wheel, 50), (0x103, 0x106))  # l1, r1
        p = self.decode(wheel)["profile"]
        self.assertEqual((p["buttons"]["l1"], p["buttons"]["r1"], p["sticks"]["right_stick_up"], p["wine_channels"]),
                         ("mouse_x1", "mouse_wheel_down", "mouse_wheel_up", ""))
        self.assertEqual(self.decode(both)["profile"]["wine_channels"], "+reg,+seh")

        def as_version(data, version, offset=None, value=None):
            d = bytearray(data)
            struct.pack_into("<I", d, 8, version)
            if offset is not None:
                struct.pack_into("<H", d, offset, value)
            return self.reseal(bytes(d))
        for case, d in {"v10_with_wheel": as_version(both, 10), "v10_empty_channels": as_version(wheel, 10),
                        "v10_word_0x105": as_version(own, 10, 42, 0x105), "v11_word_0x109": as_version(wheel, 11, 50, 0x109),
                        "v1_word_0x103": as_version(self.record(variant=1), 1, 42, 0x103),
                        "v11_missing_string": self.reseal(wheel[:-2]), "v11_truncated": self.reseal(both[:-1])}.items():
            with self.subTest(case=case):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        # Without a mouse binding the version stays as before (11 only when needed); the store keeps the newer one.
        self.assertEqual(self.decode(as_version(wheel, 11, 50, 0x51))["rc"], 0)   # v11 without one still reads (lenient)
        self.assertEqual(self.run_harness("save", self.store, 23, 17)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-23.bin").read_bytes(), 8)[0], 11)
        self.assertEqual(self.run_harness("load", self.store, 23)["profile"]["buttons"]["r1"], "mouse_wheel_down")
        self.assertEqual(self.run_harness("save", self.store, 23, 16)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-23.bin").read_bytes(), 8)[0], 10)

    def test_version_12_record_carries_the_runtime_19_settings(self):
        """Runtime 0.2.0-ps5steam.19 (docs/RUNTIME_INTEGRATION_19.md): six bytes after the version 10/11 string (players, audio,
        refresh, overlay, guard, no_frame) and the PlayStation controller mode (input_mode 4) - record version 12, written only
        when one differs from its default; versions 1-11 read them as defaults and refuse mode 4."""
        v1, full, ps = self.record(variant=1), self.record(variant=19), self.record(variant=20)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, full, ps)], [1, 12, 12])
        self.assertEqual(full[-6:], bytes([3, 2, 1, 2, 1, 2]))
        self.assertEqual(full[-8:-6], struct.pack("<H", 0))       # the wine_channels string (empty) before them
        p = self.decode(full)["profile"]
        self.assertEqual((p["players"], p["audio"], p["refresh"], p["overlay"], p["guard"], p["no_frame"]), (3, 2, 1, 2, 1, 2))
        self.assertEqual(self.decode(ps)["profile"]["input_mode"], 4)
        q = self.decode(v1)["profile"]
        self.assertEqual((q["players"], q["audio"], q["refresh"], q["overlay"], q["guard"], q["no_frame"]), (0, 0, 0, 0, 0, 0))

        def as_version(data, version):
            d = bytearray(data)
            struct.pack_into("<I", d, 8, version)
            return self.reseal(bytes(d))
        for case, d in {"v11_mode_4": as_version(ps[:-6], 11), "v12_missing": self.reseal(full[:-6]), "v12_truncated": self.reseal(full[:-1]),
                        "v12_players_5": self.reseal(full[:-6] + bytes([5, 0, 0, 0, 0, 0])),
                        "v12_no_frame_4": self.reseal(full[:-6] + bytes([0, 0, 0, 0, 0, 4]))}.items():
            with self.subTest(case=case):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.decode(as_version(full[:-6], 11))["rc"], 0)   # the same record without them is a version 11
        self.assertEqual(self.run_harness("save", self.store, 24, 19)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-24.bin").read_bytes(), 8)[0], 12)
        self.assertEqual(self.run_harness("load", self.store, 24)["profile"]["players"], 3)
        self.assertEqual(self.run_harness("save", self.store, 24, 1)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-24.bin").read_bytes(), 8)[0], 1)

    def test_version_13_record_carries_the_wined3d_modes_and_helper_processes(self):
        """Runtime 0.2.0-ps5steam.23 (night 2026-11-16/17, PEERS B27/C39): graphics 5 "WineD3D na Vulkanie" and 6 "Tylko 2D" (a
        player's choice, never detected) and one byte after the version 12 block, children ("Procesy pomocnicze" 0/1) - record
        version 13, written only when one of them is used; versions 1-12 read children as 0 and refuse graphics 5/6."""
        v1, vk, two_d, kids = self.record(variant=1), self.record(variant=21), self.record(variant=22), self.record(variant=23)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, vk, two_d, kids)], [1, 13, 13, 13])
        self.assertEqual((vk[-1], two_d[-1], kids[-1]), (0, 1, 1))
        self.assertEqual(vk[-7:-1], bytes(6))                       # the version 12 block (defaults) before it
        p = self.decode(vk)["profile"]
        self.assertEqual((p["graphics"], p["children"]), (5, 0))
        q = self.decode(two_d)["profile"]
        self.assertEqual((q["graphics"], q["children"]), (6, 1))
        self.assertEqual(self.decode(v1)["profile"]["children"], 0)

        def as_version(data, version):
            d = bytearray(data)
            struct.pack_into("<I", d, 8, version)
            return self.reseal(bytes(d))
        for case, d in {"v12_graphics_5": as_version(vk[:-1], 12), "v13_missing": self.reseal(vk[:-1]),
                        "v13_children_2": self.reseal(kids[:-1] + bytes([2])), "v13_extra": self.reseal(kids + b"\0"),
                        "v13_graphics_7": self.reseal(vk[:29] + bytes([7]) + vk[30:])}.items():
            with self.subTest(case=case):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.decode(as_version(kids[:-1], 12))["rc"], 0)   # the same record without the byte is a version 12
        self.assertEqual(self.run_harness("save", self.store, 24, 22)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-24.bin").read_bytes(), 8)[0], 13)
        self.assertEqual(self.run_harness("load", self.store, 24)["profile"]["children"], 1)
        self.assertEqual(self.run_harness("save", self.store, 24, 1)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-24.bin").read_bytes(), 8)[0], 1)

    def test_version_14_record_carries_the_dxvk_choice(self):
        """Runtime 0.2.0-ps5steam.23 (C37, capability dxvk3): one byte after the version 13 byte, dxvk ("DXVK": 0 the runtime's
        2.6.2, 3 DXVK 3.1.1) - record version 14, written only when set; versions 1-13 read it as 0; 1, 2 and 4+ are corrupt."""
        v1, kids, dx, both = self.record(variant=1), self.record(variant=23), self.record(variant=24), self.record(variant=25)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (v1, kids, dx, both)], [1, 13, 14, 14])
        self.assertEqual((dx[-2:], both[-2:]), (bytes([0, 3]), bytes([1, 3])))
        self.assertEqual(dx[-8:-2], bytes(6))                        # the version 12 block (defaults) before them
        self.assertEqual((self.decode(dx)["profile"]["dxvk"], self.decode(dx)["profile"]["children"]), (3, 0))
        self.assertEqual((self.decode(both)["profile"]["dxvk"], self.decode(both)["profile"]["children"]), (3, 1))
        self.assertEqual((self.decode(v1)["profile"]["dxvk"], self.decode(kids)["profile"]["dxvk"]), (0, 0))

        def as_version(data, version):
            d = bytearray(data)
            struct.pack_into("<I", d, 8, version)
            return self.reseal(bytes(d))
        for case, d in {"v14_missing": self.reseal(dx[:-1]), "v14_zero": self.reseal(dx[:-1] + b"\0"),
                        "v14_one": self.reseal(dx[:-1] + bytes([1])), "v14_four": self.reseal(dx[:-1] + bytes([4])),
                        "v14_extra": self.reseal(dx + b"\0")}.items():
            with self.subTest(case=case):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.decode(as_version(both[:-1], 13))["profile"]["children"], 1)   # without the byte: a version 13
        self.assertEqual(self.run_harness("save", self.store, 24, 24)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-24.bin").read_bytes(), 8)[0], 14)
        self.assertEqual(self.run_harness("load", self.store, 24)["profile"]["dxvk"], 3)
        self.assertEqual(self.run_harness("save", self.store, 24, 1)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-24.bin").read_bytes(), 8)[0], 1)

    def test_version_15_record_carries_the_d3dx_choice(self):
        """1.2.8 (docs/D3DX_NATIVE.md): one byte after the version 14 byte, d3dx ("Natywny D3DX": 0 automatic, 1 on, 2 off) -
        record version 15, written only when set; versions 1-14 read it as 0; 3+ is corrupt."""
        dx, off, both = self.record(variant=24), self.record(variant=26), self.record(variant=27)
        self.assertEqual([struct.unpack_from("<I", r, 8)[0] for r in (dx, off, both)], [14, 15, 15])
        self.assertEqual((off[-3:], both[-3:]), (bytes([0, 0, 2]), bytes([0, 3, 1])))
        self.assertEqual((self.decode(off)["profile"]["d3dx"], self.decode(off)["profile"]["dxvk"]), (2, 0))
        self.assertEqual((self.decode(both)["profile"]["d3dx"], self.decode(both)["profile"]["dxvk"]), (1, 3))
        self.assertEqual(self.decode(dx)["profile"]["d3dx"], 0)
        for case, d in {"v15_missing": self.reseal(off[:-1]), "v15_zero": self.reseal(off[:-1] + b"\0"),
                        "v15_three": self.reseal(off[:-1] + bytes([3])), "v15_extra": self.reseal(off + b"\0")}.items():
            with self.subTest(case=case):
                self.assertEqual(self.decode(d), {"rc": -1, "errno": errno.EINVAL})
        self.assertEqual(self.run_harness("save", self.store, 26, 26)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-26.bin").read_bytes(), 8)[0], 15)
        self.assertEqual(self.run_harness("load", self.store, 26)["profile"]["d3dx"], 2)

    def test_frame_limit_lives_in_a_sidecar_the_previous_app_never_reads(self):
        """Runtime 0.2.0-ps5pcgl.37 (docs/PERF_OVERLAY.md): fps_limit ("Limit klatek": 0 the default of Ustawienia, 1 off, 2 30, 3 40,
        4 60) is not in the record - 1.4.1 refuses version 16 and any extra byte, and after "Przywróć" every game must stay
        launchable - but in "<stem>.x.bin" beside it, tied to the record's CRC and file identity. The record keeps the lowest version that holds
        the rest (1 alone, 15 with "Natywny D3DX"); 0 writes no sidecar and removes one; a sidecar of another record (an older
        app saved since), a corrupt or foreign one reads as 0, never as an error."""
        self.assertEqual(self.run_harness("save", self.store, 28, 28)["rc"], 0)
        record, side = self.store / "steam-28.bin", self.store / "steam-28.x.bin"
        self.assertEqual(struct.unpack_from("<I", record.read_bytes(), 8)[0], 1)   # what 1.4.1 reads
        data = side.read_bytes()
        self.assertEqual((len(data), data[:8], struct.unpack_from("<III", data, 8)), (56, b"PS5GPRX\0", (4, 56, 28)))   # 1.4.3: version 4, the only one written
        self.assertEqual(struct.unpack_from("<I", data, 24)[0], struct.unpack_from("<I", record.read_bytes(), 20)[0])
        self.assertEqual((data[28], data[29:32]), (2, b"\0\0\0"))
        st = record.stat()
        self.assertEqual(struct.unpack_from("<QqII", data, 32), (st.st_ino, st.st_mtime_ns // 10**9, st.st_mtime_ns % 10**9, st.st_size))
        self.assertEqual(struct.unpack_from("<I", data, 20)[0], zlib.crc32(data[24:], zlib.crc32(data[:20])) & 0xFFFFFFFF)
        self.assertEqual(self.run_harness("load", self.store, 28)["profile"]["fps_limit"], 2)
        # with the version 15 byte: still a version 15 record
        self.assertEqual(self.run_harness("save", self.store, 29, 29)["rc"], 0)
        self.assertEqual(struct.unpack_from("<I", (self.store / "steam-29.bin").read_bytes(), 8)[0], 15)
        loaded = self.run_harness("load", self.store, 29)["profile"]
        self.assertEqual((loaded["fps_limit"], loaded["d3dx"]), (1, 1))
        # the encoded record alone (presets) carries no limit
        self.assertEqual(self.decode(record.read_bytes())["profile"]["fps_limit"], 0)
        # an older app saved the record since (another CRC): the sidecar is not used
        rec = bytearray(record.read_bytes()); rec[34] ^= 1                         # favorite (bytes[6] @28): another save
        record.write_bytes(self.reseal(bytes(rec)))
        r = self.run_harness("load", self.store, 28)
        self.assertEqual((r["rc"], r["profile"]["fps_limit"]), (0, 0))
        record.unlink(); side.unlink()
        self.assertEqual(self.run_harness("save", self.store, 28, 28)["rc"], 0)
        good = side.read_bytes()
        for case, bad in {"short": good[:55], "long": good + b"\0", "magic": b"PS5GPRF\0" + good[8:],
                          "version": good[:8] + bytes([1]) + good[9:], "crc": good[:20] + bytes([good[20] ^ 1]) + good[21:],
                          "global": None, "five": None, "pad": None, "appid": None}.items():
            if bad is None:   # a valid CRC, a bad field
                b = bytearray(good)
                if case == "global": b[28] = 0
                elif case == "five": b[28] = 5
                elif case == "pad": b[30] = 1
                else: struct.pack_into("<I", b, 16, 29)
                struct.pack_into("<I", b, 20, zlib.crc32(bytes(b[24:]), zlib.crc32(bytes(b[:20]))) & 0xFFFFFFFF)
                bad = bytes(b)
            with self.subTest(case=case):
                side.write_bytes(bad)
                r = self.run_harness("load", self.store, 28)
                self.assertEqual((r["rc"], r["profile"]["fps_limit"]), (0, 0))
        # back to 0 (the default of Ustawienia): the sidecar goes; removing the profile removes both
        side.write_bytes(good)
        self.assertEqual(self.run_harness("save", self.store, 28, 1)["rc"], 0)
        self.assertEqual((struct.unpack_from("<I", record.read_bytes(), 8)[0], side.exists()), (1, False))
        self.assertEqual(self.run_harness("save", self.store, 28, 28)["rc"], 0)
        self.assertTrue(side.exists())
        self.assertEqual(self.run_harness("remove", self.store, 28)["rc"], 0)
        self.assertEqual((record.exists(), side.exists()), (False, False))

    def test_cloud_on_lives_in_the_sidecar_and_the_previous_app_reads_cloud_on(self):
        """1.4.3 UX round: "Synchronizacja z chmurą" is Domyślnie / Włączona / Wyłączona. Wyłączona stays the record's cloud_off (v4,
        what 1.4.2 reads); Włączona over Ustawienia's "Zapisy w chmurze: Wyłączone" is cloud_on, byte 29 of the "<stem>.x.bin" sidecar
        (with or without a frame limit): the record stays version 1 with cloud_off 0, which 1.4.2 reads as on - its only meaning.
        Domyślnie writes no sidecar and removes one; byte 29 above 1 makes the sidecar foreign (both settings at their defaults)."""
        self.assertEqual(self.run_harness("save", self.store, 30, 30)["rc"], 0)
        record, side = self.store / "steam-30.bin", self.store / "steam-30.x.bin"
        rec = record.read_bytes()
        self.assertEqual(struct.unpack_from("<I", rec, 8)[0], 1)                      # what 1.4.2 reads (cloud_off 0: on)
        self.assertEqual(self.decode(rec)["profile"]["cloud_off"], 0)
        data = side.read_bytes()
        self.assertEqual((data[28], data[29], data[30:32]), (0, 8, b"\0\0"))         # version 4 flag SIDECAR_CLOUD_ON
        p = self.run_harness("load", self.store, 30)["profile"]
        self.assertEqual((p["cloud_on"], p["cloud_off"], p["fps_limit"]), (1, 0, 0))
        self.assertEqual(self.decode(rec)["profile"]["cloud_on"], 0)                 # an encoded record (presets) does not carry it
        self.assertEqual(self.run_harness("save", self.store, 31, 31)["rc"], 0)
        p = self.run_harness("load", self.store, 31)["profile"]
        self.assertEqual((p["cloud_on"], p["fps_limit"]), (1, 4))
        b = bytearray(side.read_bytes()); b[29] = 0x18                              # an unknown flag: foreign
        struct.pack_into("<I", b, 20, zlib.crc32(bytes(b[24:]), zlib.crc32(bytes(b[:20]))) & 0xFFFFFFFF)
        side.write_bytes(bytes(b))
        r = self.run_harness("load", self.store, 30)
        self.assertEqual((r["rc"], r["profile"]["cloud_on"]), (0, 0))
        self.assertEqual(self.run_harness("save", self.store, 30, 1)["rc"], 0)       # Domyślnie: no sidecar
        self.assertFalse(side.exists())

    def test_refresh_off_lives_in_its_own_file_and_the_sidecar_stays_version_4(self):
        """1.4.4: "Wyjście 120 Hz" is Domyślne (0, Ustawienia's default - every profile written before 1.4.4 that had no 120 Hz) /
        Włączone (1, the record's byte as before) / Wyłączone (2). The record holds 0/1 only (2 there is corrupt) and the sidecar stays
        version 4 byte for byte: Wyłączone is the record's 0 plus "<stem>.y.bin" (56 B, bound to the record file like the sidecar),
        which 1.4.3 and older never open. Foreign, unbound or beside a record with refresh 1: Domyślne."""
        self.assertEqual(self.run_harness("save", self.store, 34, 34)["rc"], 0)
        record, side, hz = self.store / "steam-34.bin", self.store / "steam-34.x.bin", self.store / "steam-34.y.bin"
        rec = record.read_bytes()
        self.assertEqual(struct.unpack_from("<I", rec, 8)[0], 1)                      # the record alone: version 1, refresh 0
        self.assertEqual(self.decode(rec)["profile"]["refresh"], 0)                   # an encoded record (presets): Domyślne
        d = side.read_bytes()
        self.assertEqual((len(d), struct.unpack_from("<I", d, 8)[0], d[28], d[29]), (56, 4, 2, 8))   # the 1.4.3 sidecar, unchanged
        y = hz.read_bytes()
        self.assertEqual((len(y), y[:8], struct.unpack_from("<III", y, 8), y[28], y[29:32]), (56, b"PS5GPRY\0", (1, 56, 34), 2, b"\0\0\0"))
        self.assertEqual(struct.unpack_from("<I", y, 24)[0], struct.unpack_from("<I", rec, 20)[0])
        self.assertEqual(y[32:], d[32:])                                            # the same record file identity
        self.assertEqual(struct.unpack_from("<I", y, 20)[0], zlib.crc32(y[24:], zlib.crc32(y[:20])) & 0xFFFFFFFF)
        p = self.run_harness("load", self.store, 34)["profile"]
        self.assertEqual((p["refresh"], p["fps_limit"], p["cloud_on"]), (2, 2, 1))
        # alone (no other sidecar setting): no .x.bin, only .y.bin
        self.assertEqual(self.run_harness("save", self.store, 33, 33)["rc"], 0)
        self.assertEqual(((self.store / "steam-33.x.bin").exists(), (self.store / "steam-33.y.bin").exists()), (False, True))
        self.assertEqual(self.run_harness("load", self.store, 33)["profile"]["refresh"], 2)
        # Włączone: the record's byte, no .y.bin; Domyślne removes it
        self.assertEqual(self.run_harness("save", self.store, 34, 19)["rc"], 0)
        self.assertEqual((struct.unpack_from("<I", record.read_bytes(), 8)[0], hz.exists()), (12, False))
        self.assertEqual(self.run_harness("load", self.store, 34)["profile"]["refresh"], 1)
        self.assertEqual(self.run_harness("save", self.store, 34, 34)["rc"], 0)
        good = hz.read_bytes()
        self.assertEqual(self.run_harness("save", self.store, 34, 1)["rc"], 0)
        self.assertEqual((hz.exists(), side.exists()), (False, False))
        self.assertEqual(self.run_harness("load", self.store, 34)["profile"]["refresh"], 0)
        # foreign or unbound: Domyślne, the rest of the profile untouched
        self.assertEqual(self.run_harness("save", self.store, 34, 34)["rc"], 0)
        good = hz.read_bytes()

        def sealed(b):
            b = bytearray(b); struct.pack_into("<I", b, 20, zlib.crc32(bytes(b[24:]), zlib.crc32(bytes(b[:20]))) & 0xFFFFFFFF); return bytes(b)
        for case, bad in {"short": good[:55], "long": good + b"\0", "flags": sealed(good[:29] + bytes([1]) + good[30:]), "magic": b"PS5GPRX\0" + good[8:], "crc": good[:20] + bytes([good[20] ^ 1]) + good[21:],
                          "version": sealed(good[:8] + bytes([2]) + good[9:]), "value1": sealed(good[:28] + bytes([1]) + good[29:]),
                          "pad": sealed(good[:30] + bytes([1]) + good[31:]), "appid": sealed(good[:16] + bytes([35]) + good[17:]),
                          "record": sealed(good[:24] + bytes([good[24] ^ 1]) + good[25:]), "inode": sealed(good[:32] + bytes([good[32] ^ 1]) + good[33:])}.items():
            with self.subTest(case=case):
                hz.write_bytes(bad)
                p = self.run_harness("load", self.store, 34)["profile"]
                self.assertEqual((p["refresh"], p["fps_limit"], p["cloud_on"]), (0, 2, 1))
        hz.write_bytes(good)
        self.assertEqual(self.run_harness("load", self.store, 34)["profile"]["refresh"], 2)
        # an older app saved the record since (another CRC): unused
        r = bytearray(record.read_bytes()); r[34] ^= 1; record.write_bytes(self.reseal(bytes(r)))
        self.assertEqual(self.run_harness("load", self.store, 34)["profile"]["refresh"], 0)
        # beside a record holding refresh 1 with the right binding: never both - Włączone wins
        self.assertEqual(self.run_harness("save", self.store, 35, 19)["rc"], 0)
        rec35 = self.store / "steam-35.bin"
        b = bytearray(good); struct.pack_into("<I", b, 16, 35); struct.pack_into("<I", b, 24, struct.unpack_from("<I", rec35.read_bytes(), 20)[0])
        st = rec35.stat(); struct.pack_into("<QqII", b, 32, st.st_ino, st.st_mtime_ns // 10**9, st.st_mtime_ns % 10**9, st.st_size)
        hz35 = self.store / "steam-35.y.bin"
        os.close(os.open(hz35, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600))
        hz35.write_bytes(sealed(bytes(b)))
        self.assertEqual(self.run_harness("load", self.store, 35)["profile"]["refresh"], 1)
        # removing the profile removes all three files
        self.assertEqual(self.run_harness("save", self.store, 34, 34)["rc"], 0)
        self.assertEqual(self.run_harness("remove", self.store, 34)["rc"], 0)
        self.assertEqual((record.exists(), side.exists(), hz.exists()), (False, False, False))
        # the record holds 0/1 only: 2 (and 3) on the wire is corrupt
        full = self.record(variant=19)
        for v in (2, 3):
            self.assertEqual(self.decode(self.reseal(full[:-6] + bytes([3, 2, v, 2, 1, 2]))), {"rc": -1, "errno": errno.EINVAL})

    def test_runtime_with_sud_is_ps5pcgl_39_or_later(self):
        """1.4.5 review: a Denuvo game starts with the option only on a runtime whose Wine reads PW_SUD - by version (caps word full)."""
        cases = {"0.2.0-ps5pcgl.39": 1, "0.2.0-ps5pcgl.40": 1, "0.2.0-ps5pcgl.123456": 1, "0.2.0-ps5pcgl.38": 0, "0.2.0-ps5pcgl.9": 0,
                 "0.2.0-ps5steam.39": 0, "0.2.0-ps5pcgl.": 0, "0.2.0-ps5pcgl.39x": 0, "0.2.0-ps5pcgl.1234567": 0, "0.2.0-ps5pcgl.-39": 0,
                 "0.2.1-ps5pcgl.39": 0, "": 0}
        self.assertEqual(self.run_harness("sud_runtime", *cases), list(cases.values()))

    def test_pad_switch_is_opt_in_for_this_exact_record(self):
        record, pad = self.store / "steam-40.bin", self.store / "steam-40.h.bin"
        def load():
            return self.run_harness("load", self.store, 40)["profile"]["pad_switch"]

        self.assertEqual(load(), 0)
        self.assertEqual(self.run_harness("save", self.store, 40, 40)["rc"], 0)
        self.assertEqual(record.read_bytes(), self.record(40, 1))   # unchanged for 1.4.5
        self.assertEqual(self.decode(record.read_bytes())["profile"]["pad_switch"], 0)
        self.assertEqual(load(), 1)
        good = pad.read_bytes()
        self.assertEqual((len(good), good[:8], struct.unpack_from("<III", good, 8)), (56, b"PS5GPRH\0", (1, 56, 40)))
        self.assertEqual((good[24:28], good[28:32], self.reseal(good)), (record.read_bytes()[20:24], b"\1\0\0\0", good))
        for offset in (0, 8, 16, 20, 24, 28, 29, 32):
            with self.subTest(offset=offset):
                bad = bytearray(good)
                bad[offset] ^= 3
                pad.write_bytes(bad if offset == 20 else self.reseal(bad))
                self.assertEqual(load(), 0)
        pad.write_bytes(good)
        self.assertEqual(self.run_harness("save", self.store, 40, 41)["errno"], errno.EINVAL)
        self.assertEqual(load(), 1)   # rejected before replacing the record
        replacement = self.store / "replacement"
        replacement.write_bytes(record.read_bytes())
        replacement.chmod(0o600)
        os.replace(replacement, record)
        self.assertEqual(load(), 0)

    def test_windows_language_only_in_bound_sidecar(self):
        record, locale = self.store / "steam-40.bin", self.store / "steam-40.l.bin"
        def load():
            return self.run_harness("load", self.store, 40)["profile"]["windows_language"]

        self.assertEqual(self.run_harness("save", self.store, 40, 43)["rc"], 0)
        self.assertEqual(record.read_bytes(), self.record(40, 1))
        self.assertEqual(load(), 8)
        self.assertEqual(self.run_harness("save", self.store, 40, 44)["errno"], errno.EINVAL)
        good = locale.read_bytes()
        for bad in (good[:-1], good + b"x", self.reseal(good[:28] + b"\xff" + good[29:])):
            locale.write_bytes(bad)
            self.assertEqual(load(), 0)
        locale.write_bytes(good)
        self.assertEqual(load(), 8)
        replacement = self.store / "replacement"
        replacement.write_bytes(record.read_bytes())
        replacement.chmod(0o600)
        replacement.replace(record)
        self.assertEqual(load(), 0)
        self.assertEqual(self.run_harness("save", self.store, 40, 1)["rc"], 0)
        self.assertFalse(locale.exists())

    def test_pad_switch_save_failure_and_reset(self):
        pad = self.store / "steam-40.h.bin"
        def save(variant, **env):
            return self.run_harness("save", self.store, 40, variant, env=env)

        self.assertEqual(save(40)["rc"], 0)
        self.assertEqual(save(40, GP_RENAME_FAIL_AT="2")["errno"], errno.EIO)
        self.assertEqual(self.run_harness("load", self.store, 40)["profile"]["pad_switch"], 0)
        self.assertEqual(save(40)["rc"], 0)
        result = save(1, GP_UNLINK_FAIL=".h.bin")
        self.assertEqual(result["rc"], 0)
        self.assertIn([12, errno.EIO], result["events"])
        self.assertTrue(pad.exists())
        self.assertEqual(self.run_harness("load", self.store, 40)["profile"]["pad_switch"], 0)
        self.assertEqual(save(1)["rc"], 0)
        self.assertFalse(pad.exists())
        self.assertEqual(save(42)["rc"], 0)
        p = self.run_harness("load", self.store, 40)["profile"]
        self.assertEqual((p["pad_switch"], p["cpu_cores"], p["refresh"], p["fps_limit"]), (1, 3, 2, 2))
        self.assertEqual(self.run_harness("remove", self.store, 40)["rc"], 0)
        self.assertFalse(any(self.store.glob("steam-40.*")))

    def test_denuvo_and_cpu_cores_live_in_their_own_file(self):
        """1.4.5 (docs/DENUVO.md): "Denuvo: bezpośrednie wywołania" and "Rdzenie CPU" are in "<stem>.d.bin" (56 B, the shape of
        "<stem>.y.bin", bound to the record file), never in the record (version 1 alone) nor the sidecar: 1.4.4 and older never open
        it, so a rollback plays the game with both off. Foreign, unbound, both off or out of range: both off, the rest untouched."""
        record, side, dn = self.store / "steam-37.bin", self.store / "steam-37.x.bin", self.store / "steam-37.d.bin"
        self.assertEqual(self.run_harness("save", self.store, 37, 37)["rc"], 0)
        rec = record.read_bytes()
        self.assertEqual((struct.unpack_from("<I", rec, 8)[0], side.exists()), (1, False))   # the record alone, version 1, no sidecar
        d = dn.read_bytes()
        self.assertEqual((len(d), d[:8], struct.unpack_from("<III", d, 8), d[28], d[29], d[30:32]), (56, b"PS5GPRD\0", (1, 56, 37), 1, 0, b"\0\0"))
        self.assertEqual(struct.unpack_from("<I", d, 24)[0], struct.unpack_from("<I", rec, 20)[0])
        self.assertEqual(struct.unpack_from("<I", d, 20)[0], zlib.crc32(d[24:], zlib.crc32(d[:20])) & 0xFFFFFFFF)
        p = self.run_harness("load", self.store, 37)["profile"]
        self.assertEqual((p["sud"], p["cpu_cores"]), (1, 0))
        self.assertEqual(self.decode(rec)["profile"]["sud"], 0)                       # an encoded record (presets) does not carry it
        # cores alone; all three files beside one record
        self.assertEqual(self.run_harness("save", self.store, 38, 38)["rc"], 0)
        self.assertEqual(self.run_harness("load", self.store, 38)["profile"]["cpu_cores"], 2)
        self.assertEqual(self.run_harness("save", self.store, 39, 39)["rc"], 0)
        p = self.run_harness("load", self.store, 39)["profile"]
        self.assertEqual((p["sud"], p["cpu_cores"], p["refresh"], p["fps_limit"]), (1, 3, 2, 2))
        self.assertTrue(all((self.store / f"steam-39{x}").exists() for x in (".bin", ".x.bin", ".y.bin", ".d.bin")))
        d39 = self.store / "steam-39.d.bin"
        self.assertEqual(d39.read_bytes()[32:], (self.store / "steam-39.y.bin").read_bytes()[32:])   # the same record file identity
        # both off removes the file
        self.assertEqual(self.run_harness("save", self.store, 37, 1)["rc"], 0)
        self.assertFalse(dn.exists())
        self.assertEqual(self.run_harness("load", self.store, 37)["profile"]["sud"], 0)
        # foreign or unbound: both off, the rest of the profile untouched
        self.assertEqual(self.run_harness("save", self.store, 39, 39)["rc"], 0)
        good = d39.read_bytes()

        def sealed(b):
            b = bytearray(b); struct.pack_into("<I", b, 20, zlib.crc32(bytes(b[24:]), zlib.crc32(bytes(b[:20]))) & 0xFFFFFFFF); return bytes(b)
        for case, bad in {"short": good[:55], "long": good + b"\0", "magic": b"PS5GPRY\0" + good[8:], "crc": good[:20] + bytes([good[20] ^ 1]) + good[21:],
                          "version": sealed(good[:8] + bytes([2]) + good[9:]), "sud2": sealed(good[:28] + bytes([2]) + good[29:]),
                          "cores4": sealed(good[:29] + bytes([4]) + good[30:]), "none": sealed(good[:28] + bytes([0, 0]) + good[30:]),
                          "pad": sealed(good[:30] + bytes([1]) + good[31:]), "appid": sealed(good[:16] + bytes([40]) + good[17:]),
                          "record": sealed(good[:24] + bytes([good[24] ^ 1]) + good[25:]), "inode": sealed(good[:32] + bytes([good[32] ^ 1]) + good[33:])}.items():
            with self.subTest(case=case):
                d39.write_bytes(bad)
                p = self.run_harness("load", self.store, 39)["profile"]
                self.assertEqual((p["sud"], p["cpu_cores"], p["refresh"], p["fps_limit"]), (0, 0, 2, 2))
        d39.write_bytes(good)
        self.assertEqual(self.run_harness("load", self.store, 39)["profile"]["cpu_cores"], 3)
        # an older app saved the record since (another CRC): unused
        r = bytearray((self.store / "steam-39.bin").read_bytes()); r[34] ^= 1; (self.store / "steam-39.bin").write_bytes(self.reseal(bytes(r)))
        self.assertEqual(self.run_harness("load", self.store, 39)["profile"]["sud"], 0)
        # a failed removal of a stale file does not fail the save (profile.stage 11); removing the profile removes all four files
        self.assertEqual(self.run_harness("save", self.store, 39, 39)["rc"], 0)
        self.assertEqual(self.run_harness("save", self.store, 39, 1, env={"GP_UNLINK_FAIL": ".d.bin"})["rc"], 0)
        self.assertEqual(self.run_harness("load", self.store, 39)["profile"]["sud"], 0)   # left over, bound to the replaced record: unused
        self.assertEqual(self.run_harness("save", self.store, 39, 39)["rc"], 0)
        self.assertEqual(self.run_harness("remove", self.store, 39)["rc"], 0)
        self.assertFalse(any((self.store / f"steam-39{x}").exists() for x in (".bin", ".x.bin", ".y.bin", ".d.bin")))

    def test_refresh_off_save_order_failures_and_a_removal_that_fails(self):
        """Review N5 + 1.4.5 (the crash window closed): a save of Wyłączone publishes a pending "<stem>.y.bin" (version 2, 64 B: the
        CRC of the record about to be written, the identity and CRC of the record file being replaced and whether it was Wyłączone),
        then the record, then the final "<stem>.y.bin" (version 1, bound to the new record file), then the sidecar. A crash or a
        failure at ANY step leaves the old or the new state - never Domyślne in between: a failed pending write fails the save before
        the record (nothing changed), a failed final write keeps the pending file (Wyłączone, profile.stage 10, the save stands). A
        failed removal of "<stem>.y.bin" (choice other than Wyłączone) does not fail the save: profile.stage 9, the leftover stays
        unused (also when the new record has the same bytes)."""
        def save_with(env, variant):
            return subprocess.run([str(self.harness), "save", str(self.store), "36", str(variant)], capture_output=True, text=True, timeout=60,
                                  env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0", **env})
        hz, side = self.store / "steam-36.y.bin", self.store / "steam-36.x.bin"
        # Wyłączone -> Wyłączone with another record (variant 36: players 2, frame limit 30):
        # renames 1 pending .y.bin, 2 record, 3 final .y.bin, 4 sidecar; (refresh, players, fps_limit, rc of a failure)
        want = {1: (2, 0, 0, -1), 2: (2, 0, 0, -1), 3: (2, 2, 2, 0), 4: (2, 2, 0, -1)}   # fps_limit 2 = the sidecar written
        for kind in ("GP_RENAME_CRASH_AT", "GP_RENAME_FAIL_AT"):
            for step, (refresh, players, fps, rc) in want.items():
                with self.subTest(kind=kind, step=step):
                    self.assertEqual(self.run_harness("save", self.store, 36, 33)["rc"], 0)     # Wyłączone, players 1, no sidecar
                    r = save_with({kind: str(step)}, 36)
                    if kind == "GP_RENAME_CRASH_AT": self.assertEqual(r.returncode, 3, r.stderr)
                    else: self.assertEqual((r.returncode, json.loads(r.stdout)["rc"]), (0, rc), r.stderr)
                    p = self.run_harness("load", self.store, 36)["profile"]
                    self.assertEqual(p["refresh"], refresh, (kind, step))
                    self.assertEqual(p["players"], players, (kind, step))
                    self.assertEqual(p["fps_limit"], fps if kind == "GP_RENAME_FAIL_AT" else 0, (kind, step))
                    if kind == "GP_RENAME_FAIL_AT" and step == 3: self.assertEqual(len(hz.read_bytes()), 64)   # the pending file stays
        # Domyślne -> Wyłączone (the same record bytes: variant 1 -> 33): a crash before the record keeps Domyślne, after it Wyłączone
        for step, refresh in ((1, 0), (2, 0), (3, 2)):
            with self.subTest(default_to_off=step):
                self.assertEqual(self.run_harness("save", self.store, 36, 1)["rc"], 0)
                self.assertEqual(save_with({"GP_RENAME_CRASH_AT": str(step)}, 33).returncode, 3)
                self.assertEqual(self.run_harness("load", self.store, 36)["profile"]["refresh"], refresh, step)
        # the pending file left by step 3: an older app saving the record later (byte for byte, a new file) is outside the window
        self.assertEqual(len(hz.read_bytes()), 64)
        record = self.store / "steam-36.bin"
        data = record.read_bytes(); record.unlink(); record.write_bytes(data); os.chmod(record, 0o600)
        later = hz.stat().st_mtime_ns + 60 * 10**9; os.utime(record, ns=(later, later))
        self.assertEqual(self.run_harness("load", self.store, 36)["profile"]["refresh"], 0)
        # a corrupt pending file (bit 0 beyond 1, nonzero tail, other CRC): Domyślne
        self.assertEqual(self.run_harness("save", self.store, 36, 1)["rc"], 0)
        self.assertEqual(save_with({"GP_RENAME_CRASH_AT": "3"}, 33).returncode, 3)
        good = hz.read_bytes()
        def sealed(b):
            b = bytearray(b); struct.pack_into("<I", b, 20, zlib.crc32(bytes(b[24:]), zlib.crc32(bytes(b[:20]))) & 0xFFFFFFFF); return bytes(b)
        for case, bad in {"flag": sealed(good[:29] + bytes([2]) + good[30:]), "tail": sealed(good[:63] + b"\1"),
                          "new_crc": sealed(good[:24] + bytes([good[24] ^ 1]) + good[25:]), "crc": good[:20] + bytes([good[20] ^ 1]) + good[21:]}.items():
            with self.subTest(pending=case):
                hz.write_bytes(bad)
                self.assertEqual(self.run_harness("load", self.store, 36)["profile"]["refresh"], 0)
        hz.write_bytes(good)
        self.assertEqual(self.run_harness("load", self.store, 36)["profile"]["refresh"], 2)
        # a removal that fails: Wyłączone -> Domyślne with the same record bytes (variant 33 -> 1) and -> Włączone (19)
        for variant, want_refresh in ((1, 0), (19, 1)):
            with self.subTest(removal=variant):
                self.assertEqual(self.run_harness("save", self.store, 36, 33)["rc"], 0)
                r = self.run_harness("save", self.store, 36, variant, env={"GP_UNLINK_FAIL": ".y.bin"})
                self.assertEqual(r["rc"], 0, r)
                self.assertTrue(hz.exists())                                                       # left behind
                self.assertEqual(self.run_harness("load", self.store, 36)["profile"]["refresh"], want_refresh)
        self.assertEqual(self.run_harness("save", self.store, 36, 1)["rc"], 0)
        self.assertFalse(hz.exists())

    def test_reset_stands_when_the_refresh_file_cannot_be_removed(self):
        """Review N5 leftover: "Przywróć domyślne" (game_profile_remove) removes the record and "<stem>.x.bin" and then
        "<stem>.y.bin"; when only that last removal fails the reset still succeeds (profile.stage 9, not an error): the leftover is
        bound to a record file that no longer exists, so a new profile of the game reads Domyślne."""
        self.assertEqual(self.run_harness("save", self.store, 34, 34)["rc"], 0)
        record, side, hz = self.store / "steam-34.bin", self.store / "steam-34.x.bin", self.store / "steam-34.y.bin"
        r = self.run_harness("remove", self.store, 34, env={"GP_UNLINK_FAIL": ".y.bin"})
        self.assertEqual(r["rc"], 0, r)
        self.assertEqual((record.exists(), side.exists(), hz.exists()), (False, False, True))
        self.assertEqual(self.run_harness("load", self.store, 34)["profile"]["refresh"], 0)
        self.assertEqual(self.run_harness("save", self.store, 34, 1)["rc"], 0)                    # a new profile: Domyślne
        self.assertEqual(self.run_harness("load", self.store, 34)["profile"]["refresh"], 0)
        # the record's own removal failing is still an error
        self.assertEqual(self.run_harness("save", self.store, 34, 34)["rc"], 0)
        self.assertEqual(self.run_harness("remove", self.store, 34, env={"GP_UNLINK_FAIL": "steam-34.bin"})["rc"], -1)

    def test_a_1_4_4_profile_loads_fully_in_the_v1_4_3_reader_and_round_trips_back(self):
        """1.4.4 rollback ("Przywróć" to 1.4.3, test-build users do roll back): the tagged v1.4.3 reader loads every profile this branch
        writes with every setting 1.4.3 knows - a local game's chosen and detected .bat targets, "Limit klatek", cloud "Włączona",
        120 Hz "Włączone" - also when the game chose "Wyjście 120 Hz: Wyłączone" (it never opens "<stem>.y.bin": the game plays at
        60 Hz, the same output). After 1.4.3 loads and saves the profile, 1.4.4 reads all of it back; only Wyłączone, which 1.4.3 cannot
        hold, returns to Domyślne (the settings of the app that saved last - the sidecar rule)."""
        tag = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "-q", "--verify", "v1.4.3^{commit}"], capture_output=True, text=True)
        if tag.returncode:
            self.skipTest("tag v1.4.3 not in this clone")
        old = self.dir / "v1.4.3"
        old.mkdir()
        archive = subprocess.run(["git", "-C", str(ROOT), "archive", "v1.4.3", "src"], capture_output=True, check=True).stdout
        subprocess.run(["tar", "-x", "-C", str(old)], input=archive, check=True)
        reader = self.dir / "reader143.c"
        reader.write_text(r"""
#include "diagnostics.h"
#include "game_profile.h"
#include "private_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void diag_emit(diag_event event, int result, int error) { (void)event; (void)result; (void)error; }
static void js(const char *k, const char *v) { printf(",\"%s\":\"", k); for (; *v; ++v) { if (*v == '"' || *v == '\\') putchar('\\'); if ((unsigned char)*v >= 32) putchar(*v); } putchar('"'); }
int main(int argc, char **argv)
{
    PrivateStore s; GameProfile *p = calloc(1, sizeof(*p));
    if (argc != 4 || !p || game_profile_store_open(&s, argv[2])) return 2;
    int rc = game_profile_load(&s, (uint32_t)strtoul(argv[3], NULL, 10), p), saved = 0;
    if (!rc && !strcmp(argv[1], "resave")) saved = game_profile_save(&s, p);
    printf("{\"rc\":%d,\"saved\":%d,\"refresh\":%u,\"fps_limit\":%u,\"cloud_on\":%u,\"cloud_off\":%u,\"overrides\":%u",
           rc, saved, p->refresh, p->fps_limit, p->cloud_on, p->cloud_off, (unsigned)p->overrides);
    js("executable", p->executable); js("detected", p->detected.executable); js("arguments", p->arguments); printf("}\n");
    private_store_close(&s); free(p);
    return 0;
}
""")
        src = old / "src"
        program = self.dir / "reader-1.4.3"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-w", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined",
                        "-I", str(src), str(reader), *[str(src / n) for n in ("game_profile.c", "i18n.c", "i18n_plural.c", "pe_image.c",
                                                                               "settings_platform.c", "private_store.c")],
                        "-o", str(program)], check=True)

        def old_app(op, store, appid):
            result = subprocess.run([str(program), op, str(store), str(appid)], capture_output=True, text=True, timeout=60,
                                    env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
            self.assertEqual(result.returncode, 0, result.stderr)
            return json.loads(result.stdout)
        # Steam games: (refresh, fps_limit, cloud_on) 1.4.3 sees for each 1.4.4 variant
        for variant, want in ((1, (0, 0, 0)), (19, (1, 0, 0)), (31, (0, 4, 1)), (33, (0, 0, 0)), (34, (0, 2, 1))):
            appid = 600 + variant
            with self.subTest(variant=variant):
                self.assertEqual(self.run_harness("save", self.store, appid, variant)["rc"], 0)
                got = old_app("read", self.store, appid)
                self.assertEqual((got["rc"], got["refresh"], got["fps_limit"], got["cloud_on"]), (0, *want))
                after = self.run_harness("load", self.store, appid)["profile"]   # reading in 1.4.3 changes nothing
                self.assertEqual((after["refresh"], after["fps_limit"], after["cloud_on"]), ((2 if variant in (33, 34) else want[0]), *want[1:]))
        # a local game with .bat targets, frame limit 40, cloud Włączona and 120 Hz Wyłączone
        local = (3 << 28) | 9
        store = self.dir / "combined143"
        r = self.run_harness("batch_save", store, local, "allhz")
        self.assertEqual((r["saved"], r["loaded"], r["same"], r["refresh"], r["fps_limit"], r["cloud_on"]), (0, 0, 1, 2, 3, 1), r)
        self.assertEqual(struct.unpack_from("<I", (store / "local-9.x.bin").read_bytes(), 8)[0], 4)
        got = old_app("read", store, local)
        self.assertEqual((got["rc"], got["executable"], got["detected"], got["arguments"], got["overrides"] & 1, got["fps_limit"], got["cloud_on"],
                          got["refresh"]), (0, "tools/run.bat", "start.bat", "-x", 1, 3, 1, 0), got)
        # 1.4.3 saves it (a launch does): 1.4.4 reads every setting back; Wyłączone (not 1.4.3's) is Domyślne again
        self.assertEqual(old_app("resave", store, local)["saved"], 0)
        back = self.run_harness("load", store, local)["profile"]
        self.assertEqual((back["executable"], back["arguments"], back["fps_limit"], back["cloud_on"], back["refresh"]),
                         ("tools/run.bat", "-x", 3, 1, 0), back)

    def test_profiles_written_now_load_in_the_v1_4_2_reader(self):
        """1.4.3 review, rollback ("Przywróć" to 1.4.2): the actual v1.4.2 reader (game_profile.c and its dependencies from the git
        tag, built here) loads the records this branch writes for every new setting - "Synchronizacja z chmurą: Włączona" alone and
        with a frame limit (sidecar, record version 1), the frame limit alone and beside a version 15 record, Wyłączona (record
        version 4) - as valid profiles with the meaning it knows: cloud_off 0 (on, its only default) unless the game chose Off."""
        tag = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "-q", "--verify", "v1.4.2^{commit}"], capture_output=True, text=True)
        if tag.returncode:
            self.skipTest("tag v1.4.2 not in this clone")
        old = self.dir / "v1.4.2"
        old.mkdir()
        archive = subprocess.run(["git", "-C", str(ROOT), "archive", "v1.4.2", "src"], capture_output=True, check=True).stdout
        subprocess.run(["tar", "-x", "-C", str(old)], input=archive, check=True)
        reader = self.dir / "reader.c"
        reader.write_text(r"""
#include "diagnostics.h"
#include "game_profile.h"
#include "private_store.h"
#include <stdio.h>
#include <stdlib.h>
void diag_emit(diag_event event, int result, int error) { (void)event; (void)result; (void)error; }
int main(int argc, char **argv)
{
    PrivateStore s; GameProfile *p = calloc(1, sizeof(*p));
    if (argc != 3 || !p || game_profile_store_open(&s, argv[1])) return 2;
    int rc = game_profile_load(&s, (uint32_t)strtoul(argv[2], NULL, 10), p);
    printf("{\"rc\":%d,\"cloud_off\":%u,\"favorite\":%u,\"mouse_speed\":%u,\"d3dx\":%u}\n", rc, p->cloud_off, p->favorite, p->mouse_speed, p->d3dx);
    private_store_close(&s); free(p);
    return 0;
}
""")
        src = old / "src"
        program = self.dir / "reader-1.4.2"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-w", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined",
                        "-I", str(src), str(reader), *[str(src / n) for n in ("game_profile.c", "i18n.c", "i18n_plural.c", "pe_image.c",
                                                                               "settings_platform.c", "private_store.c")],
                        "-o", str(program)], check=True)
        for variant, cloud_off in ((1, 0), (6, 1), (28, 0), (29, 0), (30, 0), (31, 0)):
            appid = 500 + variant
            with self.subTest(variant=variant):
                self.assertEqual(self.run_harness("save", self.store, appid, variant)["rc"], 0)
                new = self.run_harness("load", self.store, appid)["profile"]
                result = subprocess.run([str(program), str(self.store), str(appid)], capture_output=True, text=True, timeout=60,
                                        env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
                self.assertEqual(result.returncode, 0, result.stderr)
                got = json.loads(result.stdout)
                self.assertEqual((got["rc"], got["cloud_off"]), (0, cloud_off))
                self.assertEqual((got["favorite"], got["mouse_speed"], got["d3dx"]), (new["favorite"], new["mouse_speed"], new["d3dx"]))

    def test_frame_limit_sidecar_dies_with_its_record_file_not_only_its_crc(self):
        """Follow-up to runtime .37: after "Przywróć" to 1.4.1, deleting the profile and recreating an identical one gives the
        same bytes and CRC; the sidecar the old app never removes must not revive its limit. It is bound to the record file
        it was written with (inode, mtime, size): 1.4.1 replaces the record by rename (a new inode) and writes later, so either
        a new inode (here with the very same mtime) or a new mtime (here on the same inode) leaves it unused."""
        self.assertEqual(self.run_harness("save", self.store, 28, 28)["rc"], 0)
        record, side = self.store / "steam-28.bin", self.store / "steam-28.x.bin"
        good_record, good_side, st = record.read_bytes(), side.read_bytes(), record.stat()
        self.assertEqual(self.run_harness("load", self.store, 28)["profile"]["fps_limit"], 2)

        def write_like_141(data, mtime_ns):   # private_store_write of 1.4.1: a new 0600 file renamed over the record
            tmp = self.store / "steam-28.bin.tmp"
            fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            os.write(fd, data); os.fsync(fd); os.close(fd)
            os.utime(tmp, ns=(mtime_ns, mtime_ns))
            os.replace(tmp, record)
        # 1.4.1: remove the profile (the record only), recreate the identical one - same bytes, same CRC, same mtime
        record.unlink()
        write_like_141(good_record, st.st_mtime_ns)
        self.assertNotEqual(record.stat().st_ino, st.st_ino)
        self.assertEqual((record.read_bytes(), side.read_bytes()), (good_record, good_side))
        r = self.run_harness("load", self.store, 28)
        self.assertEqual((r["rc"], r["profile"]["fps_limit"]), (0, 0))
        # same inode and bytes, a later mtime (a rewrite in place): unused too
        self.assertEqual(self.run_harness("save", self.store, 28, 28)["rc"], 0)
        self.assertEqual(self.run_harness("load", self.store, 28)["profile"]["fps_limit"], 2)
        st = record.stat()
        os.utime(record, ns=(st.st_mtime_ns + 10**9, st.st_mtime_ns + 10**9))
        r = self.run_harness("load", self.store, 28)
        self.assertEqual((r["rc"], r["profile"]["fps_limit"]), (0, 0))
        # the untouched file again (mtime restored): the binding holds; a save by this app rebinds
        os.utime(record, ns=(st.st_mtime_ns, st.st_mtime_ns))
        self.assertEqual(self.run_harness("load", self.store, 28)["profile"]["fps_limit"], 2)
        self.assertEqual(self.run_harness("save", self.store, 28, 28)["rc"], 0)
        self.assertEqual(self.run_harness("load", self.store, 28)["profile"]["fps_limit"], 2)
        # a version 1 sidecar (32 B, CRC only, never released): foreign
        old = bytearray(side.read_bytes()[:32]); struct.pack_into("<II", old, 8, 1, 32)
        struct.pack_into("<I", old, 20, zlib.crc32(bytes(old[24:]), zlib.crc32(bytes(old[:20]))) & 0xFFFFFFFF)
        side.write_bytes(bytes(old))
        r = self.run_harness("load", self.store, 28)
        self.assertEqual((r["rc"], r["profile"]["fps_limit"]), (0, 0))

    def test_extended_overlay_keeps_one_environment_line_for_dxvk_hud(self):
        OK, HUD, TOO_MANY = 0, 6, 8
        r = self.run_harness("env", 2, "set:0:PW_A=1", "set:1:PW_B=1", "set:2:PW_C=1", "set:3:PW_D=1", "set:4:PW_E=1",
                             "set:0:DXVK_HUD=fps", "set:3:PW_F=1", "del:3", "fps:1", "set:3:PW_G=1", "set:4:PW_H=1", "fps:2", "fps:3")
        self.assertEqual(r["ops"], [[0, OK], [0, OK], [0, OK], [0, OK], [-1, TOO_MANY], [-1, HUD], [0, OK], [0, OK], [0, OK], [0, OK],
                                    [0, OK], [-1, 0], [-1, 0]])
        self.assertEqual((r["profile"]["runtime"]["show_fps"], len(r["profile"]["runtime"]["env"]), r["valid"]), (1, 5, 0))

    def test_light_bar_choices(self):
        self.assertEqual(self.run_harness("light_bar"),
                         [[-1, "?"], [-1, "Jak konsola"], [0x0030FF, "Niebieski"], [0xFF0000, "Czerwony"], [0x00C000, "Zielony"],
                          [0xFF6000, "Pomarańczowy"], [0xFF2080, "Różowy"], [0x00C0C0, "Turkusowy"], [0, "Wyłączony"], [-1, "?"]])

    def test_known_dualsense_games_by_executable_for_any_provider(self):
        """God of War from Epic (epic-N, docs/research/DUALSENSE_FEATURES.md 5.2): Sony's ports are matched by the file name
        of the executable (any folder, any case) - the player's choice or the detected one; Trine 2 stays on the Xbox list."""
        epic = str((1 << 28) | 5)
        XI, DS = 0, 1
        cases = [(epic, "GoW.exe", "-", [1, 1, DS, 16]), (epic, "-", "Game/gow.EXE", [1, 1, DS, 16]),
                 (epic, "bin/GoW.exe", "bin/Game.exe", [1, 1, DS, 16]), (epic, "bin/NotGoW.exe", "-", [0, 0, XI, 0]),
                 (epic, "GoW.exe.bak.exe", "-", [0, 0, XI, 0]), ("1593500", "-", "-", [1, 1, DS, 16]),
                 ("35720", "GoW.exe", "-", [-1, 0, XI, 32]), (epic, "RiftApart.exe", "-", [1, 1, DS, 16]),
                 (epic, "HorizonForbiddenWest.exe", "-", [1, 1, DS, 16]), ("220", "-", "-", [0, 0, XI, 0]),
                 # 1.4.8 (#15): Dying Light keeps the Xbox pad in any store; the player's program before the detected one.
                 (epic, "-", "DyingLightGame.exe", [-1, 0, XI, 32]), ("239140", "bin/DYINGLIGHTGAME.EXE", "-", [-1, 0, XI, 32]),
                 (epic, "DyingLightGame.exe", "GoW.exe", [-1, 0, XI, 32]), (epic, "DyingLightGame2.exe", "-", [0, 0, XI, 0])]
        out = self.run_harness("pad_exe", *[x for c in cases for x in c[:3]])
        for case, got in zip(cases, out):
            with self.subTest(case=case[:3]):
                self.assertEqual(got, case[3])

    def test_pad_signals_mask_for_diagnostics(self):
        # profile.stage 7 (game_launch): 1 SDL PS5, 2 libScePad, 4 Unity DualSense, 8 Rewired DualSense, 16 known, 32 Xbox list.
        self.assertEqual(self.run_harness("pad_signals", "sdl", "scepad", "unity_input", "rewired", "sdl_old", "game"),
                         [1, 2, 4, 8, 0, 0, 1 | 32, 16, 0])

    def test_wine_diagnostic_log_levels_are_valid_wine_channel_lists(self):
        # Off = no [debug] winedebug (the title's err+all,+loaddll,+process); both levels keep +loaddll,+process and
        # use Wine's class+channel syntax (a bare "err" would name a channel), within the 95-byte charset we write.
        self.assertEqual(self.run_harness("wine_channels"),
                         [[None, 0], ["err+all,+seh,+loaddll,+process", 1],
                          ["warn+all,+seh,+loaddll,+process,+file,+module", 1], [None, 0]])

    def test_executable_arguments_and_working_dir_choices(self):
        r = self.run_harness("choices")
        exe = r["exe"]
        # Another executable: its own folder, Steam arguments kept, arch from the picker.
        self.assertEqual((exe["executable"], exe["arch"], exe["working_dir"], exe["arguments"], exe["overrides"]),
                         ("tools/Other.exe", 32, "", "-windowed", 1))
        a = r["all"]
        self.assertEqual((a["arguments"], a["working_dir"], a["overrides"]), ('-mode "a b"', "tools", 1 | 2 | 4))
        self.assertEqual(r["redetect"]["executable"], "tools/Other.exe")              # a new launch check keeps the choices
        self.assertEqual((r["redetect"]["arguments"], r["redetect"]["working_dir"]), ('-mode "a b"', "tools"))
        self.assertEqual((r["dir_auto"]["working_dir"], r["dir_auto"]["overrides"]), ("", 1 | 2))  # automatic: the exe's folder
        self.assertEqual(r["exe_detected"]["working_dir"], "bin")                      # the detected exe: Steam's folder
        auto = r["auto"]
        self.assertEqual((auto["executable"], auto["arch"], auto["arguments"], auto["working_dir"], auto["overrides"]),
                         ("bin/Game.exe", 64, "-windowed", "bin", 0))
        self.assertEqual(r["rc"], [0, 0, 0, 0, 0, 0, 0, -1, -1, -1, -1, -1])
        self.assertEqual(r["valid"], 0)

    def test_launch_arguments_are_one_field_for_every_provider_and_stay_readable_by_1_4_2(self):
        # 1.4.3: "Parametry uruchomienia" is one generic row for Steam, Epic, GOG and local games. The player's arguments keep
        # the 1.4.2 field and override bit (GAME_OVERRIDE_ARGUMENTS): the record is still written as version 1 (1.4.2 reads up to
        # GAME_PROFILE_VERSION 15), no sidecar, and the arguments come back unchanged; "automatic" restores the detected ones.
        for appid, stem in ((220, "steam-220"), ((1 << 28) | 9, "epic-9"), ((2 << 28) | 9, "gog-9"), ((3 << 28) | 9, "local-9")):
            with self.subTest(stem=stem):
                store = self.dir / ("args-" + stem)
                r = self.run_harness("args_record", store, appid, "-novid +connect_lobby -lang=pl")
                self.assertEqual((r["set"], r["encode"], r["version"], r["saved"], r["loaded"], r["again"]), (0, 0, 1, 0, 0, 0), r)
                self.assertEqual((r["arguments"], r["overrides"]), ("-novid +connect_lobby -lang=pl", 2))
                self.assertEqual((r["reset"], r["after_reset"], r["reset_overrides"]), (0, "", 0))
                self.assertEqual(sorted(p.name for p in store.iterdir()), sorted([stem + ".bin", "profiles.lock"]))

    def reader_142(self):
        """The 1.4.2 codec, built from the tagged sources (git archive v1.4.2 src): what the app reads after a rollback."""
        cls = type(self)
        if not hasattr(cls, "_reader_142"):
            cls._reader_142 = None
            old = self.work / "v142"
            old.mkdir(exist_ok=True)
            tar = subprocess.run(["git", "-C", str(ROOT), "archive", "v1.4.2", "src"], capture_output=True)
            if tar.returncode == 0:
                subprocess.run(["tar", "-x", "-C", str(old)], input=tar.stdout, check=True)
                exe = self.work / "profile_reader_142"
                subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                                "-fno-sanitize-recover=undefined", "-I", str(old / "src"), str(ROOT / "tests/fixtures/game_profile/profile_reader_142.c"),
                                *[str(old / "src" / f) for f in ("game_profile.c", "i18n.c", "i18n_plural.c", "pe_image.c", "settings_platform.c", "private_store.c")],
                                "-o", str(exe)], check=True)
                cls._reader_142 = exe
        if cls._reader_142 is None:
            self.skipTest("tag v1.4.2 not available")
        return cls._reader_142

    def read_142(self, op, path):
        result = subprocess.run([str(self.reader_142()), op, str(path)], capture_output=True, text=True, timeout=60,
                                env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def test_local_batch_targets_keep_the_profile_readable_by_1_4_2(self):
        # Review fix (1.4.3): a local game may start a Windows batch file (local_batch), which the 1.4.2 reader refuses (its
        # executable paths must end in .exe): after "Przywróć" the whole profile read as damaged and the game did not start.
        # The record now leaves the batch paths out (and the executable override off) and the sidecar keeps them; 1.4.2 reads
        # the profile (its own default file, the player's arguments kept) and this app restores the batch target.
        local = (3 << 28) | 9
        for mode, exe, detected, chosen in (("chosen", "tools/run.bat", "bin/game.exe", True), ("detected", "start.bat", "start.bat", False),
                                            ("both", "tools/run.bat", "start.bat", True)):
            with self.subTest(mode=mode):
                store = self.dir / ("batch-" + mode)
                r = self.run_harness("batch_save", store, local, mode)
                self.assertEqual((r["set"], r["saved"], r["loaded"], r["same"]), (0, 0, 0, 1), r)
                self.assertEqual((r["executable"], r["detected"], r["arguments"], bool(r["overrides"] & 1)), (exe, detected, "-x", chosen))
                record, side = store / "local-9.bin", store / "local-9.x.bin"
                self.assertEqual(struct.unpack_from("<I", side.read_bytes(), 8)[0], 4)
                old = self.read_142("read", record)
                self.assertEqual((old["rc"], old["arguments"], old["overrides"] & 1), (0, "-x", 0), old)
                self.assertEqual((old["executable"], old["detected"]), ("", "" if detected.endswith(".bat") else detected))
                # 1.4.2 saves the profile after the rollback: the sidecar no longer belongs to that record, the batch target is
                # gone (the launch check finds the file again), the rest stays
                self.assertEqual(self.read_142("resave", record)["resaved"], 0)
                again = self.run_harness("load", store, local)
                self.assertEqual((again["rc"], again["profile"]["executable"], again["profile"]["arguments"]), (0, "", "-x"), again)
        # a profile with an .exe target, from 1.4.2 or this app: unchanged and without a sidecar
        store = self.dir / "batch-exe"
        r = self.run_harness("args_record", store, local, "-y")
        self.assertEqual((r["saved"], r["again"], r["arguments"]), (0, 0, "-y"))
        self.assertEqual(self.read_142("read", store / "local-9.bin")["rc"], 0)
        self.assertFalse((store / "local-9.x.bin").exists())
        # a corrupt version 3 sidecar: the record alone (no batch target), never an error
        store = self.dir / "batch-chosen"
        self.assertEqual(self.run_harness("batch_save", store, local, "chosen")["saved"], 0)
        side = store / "local-9.x.bin"
        good = side.read_bytes()
        for case, cut in (("short", good[:-1]), ("long", good + b"\0"), ("nul", good[:-2] + b"\0" + good[-1:])):
            with self.subTest(case=case):
                b = bytearray(cut); struct.pack_into("<I", b, 12, len(b))
                struct.pack_into("<I", b, 20, zlib.crc32(bytes(b[24:]), zlib.crc32(bytes(b[:20]))) & 0xFFFFFFFF)
                side.write_bytes(bytes(b))
                r = self.run_harness("load", store, local)
                self.assertEqual((r["rc"], r["profile"]["executable"], r["profile"]["overrides"] & 1), (0, "", 0), r)

    @staticmethod
    def resealed_sidecar(data, version, flags):
        b = bytearray(data); struct.pack_into("<I", b, 8, version); b[29] = flags
        struct.pack_into("<I", b, 20, zlib.crc32(bytes(b[24:]), zlib.crc32(bytes(b[:20]))) & 0xFFFFFFFF)
        return bytes(b)

    def test_one_sidecar_format_holds_every_setting_and_reads_every_earlier_1_4_3_sidecar(self):
        """Integration of the 1.4.3 branches (int143): one sidecar version 4 with every setting - "Limit klatek", cloud "Włączona"
        (flag 8) and a local game's .bat targets (flags 1/2/4 + paths) - beside a record the tagged v1.4.2 reader still loads.
        Every sidecar an earlier 1.4.3 build wrote is read: version 2 (frame limit, flags byte 0), version 2 of the first UX build
        (byte 29 = 1: cloud_on), version 3 of the batch build (batch flags only). Impossible combinations are foreign."""
        local = (3 << 28) | 9
        store = self.dir / "combined"
        r = self.run_harness("batch_save", store, local, "all")
        self.assertEqual((r["set"], r["saved"], r["loaded"], r["same"]), (0, 0, 0, 1), r)
        self.assertEqual((r["executable"], r["detected"], r["fps_limit"], r["cloud_on"], r["overrides"] & 1), ("tools/run.bat", "start.bat", 3, 1, 1))
        record, side = store / "local-9.bin", store / "local-9.x.bin"
        data = side.read_bytes()
        paths = struct.pack("<H", 13) + b"tools/run.bat" + struct.pack("<H", 9) + b"start.bat"
        self.assertEqual((struct.unpack_from("<II", data, 8), data[28], data[29], data[56:]), ((4, len(data)), 3, 1 | 2 | 4 | 8, paths))
        old = self.read_142("read", record)   # 1.4.2: the record, its own default file, cloud on (its only meaning)
        self.assertEqual((old["rc"], old["arguments"], old["executable"], old["detected"], old["overrides"] & 1), (0, "-x", "", "", 0), old)

        def load():
            p = self.run_harness("load", store, local)["profile"]
            return (p["fps_limit"], p["cloud_on"], p["executable"])
        full = load()
        self.assertEqual(full[:3], (3, 1, "tools/run.bat"))
        # version 3 (the batch build): batch flags and paths, no cloud flag; cloud flag in a version 3 file is foreign
        side.write_bytes(self.resealed_sidecar(data, 3, 7))
        self.assertEqual(load()[:3], (3, 0, "tools/run.bat"))
        side.write_bytes(self.resealed_sidecar(data, 3, 15))
        self.assertEqual(load()[:3], (0, 0, ""))
        # version 4 flags without their paths, or a chosen bit without the executable: foreign
        side.write_bytes(self.resealed_sidecar(data, 4, 8))
        self.assertEqual(load()[:3], (0, 0, ""))
        side.write_bytes(self.resealed_sidecar(data, 4, 4 | 2 | 8))
        self.assertEqual(load()[:3], (0, 0, ""))
        # version 2: 56 B, byte 29 0 (the frame limit build) or 1 (the first UX build's cloud_on); paths or other bits: foreign
        self.assertEqual(self.run_harness("save", self.store, 31, 31)["rc"], 0)       # Steam: frame limit 60 + Włączona
        s31 = self.store / "steam-31.x.bin"
        v4 = s31.read_bytes()
        self.assertEqual((len(v4), v4[29]), (56, 8))
        for version, flags, want in ((2, 1, (4, 1)), (2, 0, (4, 0)), (2, 8, (0, 0)), (2, 2, (0, 0)), (4, 8, (4, 1)), (4, 0, (4, 0)),
                                     (4, 0x10, (0, 0)), (3, 0, (0, 0)), (5, 8, (0, 0))):
            with self.subTest(version=version, flags=flags):
                s31.write_bytes(self.resealed_sidecar(v4, version, flags))
                p = self.run_harness("load", self.store, 31)["profile"]
                self.assertEqual((p["fps_limit"], p["cloud_on"]), want)
        # cloud_on in a sidecar beside a record whose game chose Wyłączona (cloud_off): never both - foreign
        self.assertEqual(self.run_harness("save", self.store, 32, 6)["rc"], 0)
        rec = (self.store / "steam-32.bin")
        b = bytearray(v4); struct.pack_into("<I", b, 16, 32); struct.pack_into("<I", b, 24, struct.unpack_from("<I", rec.read_bytes(), 20)[0])
        st = rec.stat(); struct.pack_into("<QqII", b, 32, st.st_ino, st.st_mtime_ns // 10**9, st.st_mtime_ns % 10**9, st.st_size)
        side32 = self.store / "steam-32.x.bin"
        os.close(os.open(side32, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600))   # the store reads only its own 0600 files
        side32.write_bytes(self.resealed_sidecar(bytes(b), 4, 8))
        p = self.run_harness("load", self.store, 32)["profile"]
        self.assertEqual((p["cloud_off"], p["cloud_on"], p["fps_limit"]), (1, 0, 0))
        b[28] = 2
        side32.write_bytes(self.resealed_sidecar(bytes(b), 4, 0))
        p = self.run_harness("load", self.store, 32)["profile"]
        self.assertEqual((p["cloud_off"], p["cloud_on"], p["fps_limit"]), (1, 0, 2))   # the same binding is valid: the check is real
        # 1.4.2 resaves the combined profile after a rollback: the sidecar no longer belongs to it, every sidecar setting at its default
        self.assertEqual(self.read_142("resave", record)["resaved"], 0)
        side.write_bytes(data)
        self.assertEqual(load()[:3], (0, 0, ""))

    def test_environment_variables_follow_the_runtime_rules(self):
        OK, FORMAT, NAME, FAMILY, RESERVED, VALUE, HUD, DUP = range(8)
        r = self.run_harness("env", 0, "set:0:DXVK_LOG_LEVEL=none", "set:4:PW_NATIVE_PROFILE=1", "set:2:MESA_DEBUG=silent",
                             "set:1:dxvk_x=1", "set:1:WINEDEBUG=+all", "set:1:PW_QPC_TSC_HZ=1", "set:1:GALLIUM_DRIVER=zink",
                             "set:1:PW_X=a b", "set:1:PW_X=", "set:1:PW_X", "set:1:MESA_DEBUG=x", "set:0:DXVK_HUD=fps", "fps:1",
                             "fps:0", "set:3:VK_LOADER_DEBUG=all", "set:4:RADV_PERFTEST=sam", "set:4:ZINK_DEBUG=x", "del:0", "del:4")
        self.assertEqual([op[1] for op in r["ops"]], [OK, OK, OK, NAME, FAMILY, RESERVED, RESERVED, VALUE, VALUE, FORMAT, DUP, OK, 0, 0,
                                                      OK, OK, OK, OK, OK])
        self.assertEqual(r["ops"][12][0], -1)                       # FPS counter with an explicit DXVK_HUD: refused
        # Slot 4 of a full list is replaced; a slot past the used ones appends; removal moves the rest up.
        self.assertEqual(r["profile"]["runtime"]["env"], ["PW_NATIVE_PROFILE=1", "MESA_DEBUG=silent", "VK_LOADER_DEBUG=all", "ZINK_DEBUG=x"])
        self.assertEqual(r["valid"], 0)
        long_name = "PW_" + "A" * 44
        r = self.run_harness("env", 1, f"set:0:{long_name}=1", f"set:0:{long_name}A=1", "set:1:PW_V=" + "v" * 95, "set:1:PW_V=" + "v" * 96,
                             "set:2:DXVK_HUD=fps", "set:2:GALLIUM_HUD=fps", "set:2:DXVK_FILTER_DEVICE_NAME=a,b.c:d/e+f-g_h=i")
        self.assertEqual([op[1] for op in r["ops"]], [OK, NAME, OK, VALUE, HUD, HUD, OK])

    # Store -----------------------------------------------------------------------------------------------------------
    def test_store_save_load_remove(self):
        self.assertEqual(self.run_harness("load", self.store, 10)["rc"], 1)
        self.assertEqual(self.store.stat().st_mode & 0o777, 0o700)
        for appid in (300, 10, 268435455, 55):
            saved = self.run_harness("save", self.store, appid, 1)
            self.assertEqual((saved["rc"], saved["events"]), (0, [[S_SAVED, 0]]))
        # Item 65 (src/game_id.h): ids >= 2^28 carry a provider; 2000000000 (provider 7) is no game id (intended change).
        self.assertEqual(self.run_harness("save", self.store, 2000000000, 1)["rc"], -1)
        saved = self.run_harness("save", self.store, (1 << 28) | 9, 1)   # Epic game 9: its own record name
        self.assertEqual((saved["rc"], saved["events"]), (0, [[S_SAVED, 0]]))
        record = self.store / "steam-55.bin"
        self.assertEqual(record.stat().st_mode & 0o777, 0o600)
        loaded = self.run_harness("load", self.store, 55)
        self.assertEqual((loaded["rc"], loaded["events"]), (0, [[S_LOADED, 0]]))
        self.assertEqual((loaded["profile"]["appid"], loaded["profile"]["mouse_speed"], loaded["profile"]["favorite"]), (55, 1501, 1))
        absent = self.run_harness("load", self.store, 56)
        self.assertEqual((absent["rc"], absent["profile"]["preset"], absent["events"]), (1, 1, [[S_ABSENT, 0]]))
        self.assertEqual(sorted(p.name for p in self.store.iterdir()),
                         ["epic-9.bin", "profiles.lock", "steam-10.bin", "steam-268435455.bin", "steam-300.bin", "steam-55.bin"])
        self.assertEqual(self.run_harness("remove", self.store, 55), {"rc": 0})
        self.assertFalse(record.exists())
        self.assertEqual(self.run_harness("remove", self.store, 55), {"rc": 0})
        self.assertEqual(self.run_harness("load", self.store, 55)["rc"], 1)

    def test_corrupt_newer_and_oversized_records(self):
        self.run_harness("save", self.store, 5, 1)
        target = self.store / "steam-5.bin"
        target.write_bytes(b"garbage")
        target.chmod(0o600)
        r = self.run_harness("load", self.store, 5)
        self.assertEqual((r["rc"], r["errno"], r["events"]), (-1, errno.EINVAL, [[S_CORRUPT, errno.EINVAL]]))
        self.assertEqual(self.run_harness("save", self.store, 5, 1)["rc"], 0)
        self.assertEqual(self.run_harness("load", self.store, 5)["rc"], 0)
        newer = bytearray(target.read_bytes())
        struct.pack_into("<I", newer, 8, 99)
        target.write_bytes(bytes(newer))
        r = self.run_harness("load", self.store, 5)
        self.assertEqual((r["rc"], r["errno"], r["events"]), (-1, errno.ENOTSUP, [[S_NEWER, errno.ENOTSUP]]))
        r = self.run_harness("save", self.store, 5, 2)
        self.assertEqual((r["rc"], r["errno"]), (-1, errno.ENOTSUP))
        self.assertEqual(target.read_bytes(), bytes(newer))
        target.write_bytes(b"PS5GPRF\0" + b"\x01" * 5000)
        r = self.run_harness("save", self.store, 5, 2)
        self.assertEqual((r["rc"], r["errno"], r["events"]), (-1, errno.EFBIG, [[S_NEWER, errno.EFBIG]]))
        # A record of another app under this name is treated as corrupt.
        self.run_harness("save", self.store, 6, 1)
        os.replace(self.store / "steam-6.bin", target)
        self.assertEqual(self.run_harness("load", self.store, 5)["errno"], errno.EINVAL)

    def test_interrupted_save_keeps_previous_record(self):
        self.assertEqual(self.run_harness("save", self.store, 8, 1)["rc"], 0)
        before = (self.store / "steam-8.bin").read_bytes()
        r = self.run_harness("save", self.store, 8, 2, env={"GP_FAIL_RENAME": "1"})
        self.assertEqual((r["rc"], r["errno"], r["events"]), (-1, errno.EIO, [[S_SAVE_FAILED, errno.EIO]]))
        self.assertEqual((self.store / "steam-8.bin").read_bytes(), before)
        self.assertFalse((self.store / "steam-8.bin.tmp").exists())
        self.assertEqual(self.run_harness("load", self.store, 8)["profile"]["preset"], 2)  # variant 1 = WASD, variant 2 = arrows
        self.assertEqual(self.run_harness("save_invalid", self.store), {"rc": -1, "errno": errno.EINVAL})

    def test_unsafe_records_and_arguments(self):
        self.run_harness("save", self.store, 9, 1)
        target = self.store / "steam-9.bin"
        real = self.dir / "elsewhere.bin"
        os.replace(target, real)
        target.symlink_to(real)
        self.assertEqual(self.run_harness("load", self.store, 9)["rc"], -1)
        target.unlink()
        os.replace(real, target)
        target.chmod(0o644)
        self.assertEqual(self.run_harness("load", self.store, 9)["rc"], -1)
        self.assertEqual(self.run_harness("load", self.store, 0)["rc"], -1)
        self.assertEqual(self.run_harness("nulls"), [-1, -1, -1, -1, -1, -1])


if __name__ == "__main__":
    unittest.main()
