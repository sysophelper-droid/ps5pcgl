"""PE32/PE32+ analysis, import/graphics detection, roles and launch executable choice (src/pe_image.c)."""
import errno
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_test_pe as M  # noqa: E402

FLAGS = {"d3d8": 1, "d3d9": 2, "d3d10": 4, "d3d11": 8, "d3d12": 16, "dxgi": 32, "opengl": 64, "vulkan": 128, "ddraw": 256,
         "steam_api": 512, "steam_api64": 1024, "mscoree": 2048, "xinput": 4096, "dinput": 8192, "ubisoft": 16384,
         "eos": 32768, "galaxy": 65536, "anticheat": 131072, "sdl": 1 << 18, "scepad": 1 << 19, "signature": 1 << 22}
ROLE = {"game": 0, "launcher": 1, "third_party": 2, "anticheat": 3, "tool": 4}


class PeImageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.work = Path(cls.tmp.name)
        cls.harness = cls.work / "pe_harness"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-I", str(ROOT / "src"),
                        str(ROOT / "tests/fixtures/pe_image/pe_harness.c"), str(ROOT / "src/pe_image.c"),
                        "-o", str(cls.harness)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_harness(self, *args):
        result = subprocess.run([str(self.harness), *map(str, args)], capture_output=True, text=True, timeout=120,
                                env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def write(self, name, data):
        path = self.work / name
        path.write_bytes(data)
        return path

    def parse(self, data, name="t.exe"):
        path = self.write(name, data)
        result = self.run_harness("parse", path)
        if result["rc"] == 0:
            self.assertEqual(result, self.run_harness("parsemem", path))
        return result

    def test_denuvo_sections_give_the_denuvo_hint(self):
        """Planet Coaster, Marvel's Midnight Suns: .xtext, .xcode and .srdata together are Denuvo; two of them are not."""
        DENUVO = 1 << 29
        pe = M.make_game(arch=64)
        for name in (".xtext", ".xcode", ".srdata"):
            pe.add(name, 0x200, M.TEXT_CHARS)
        info = self.parse(pe.build())
        self.assertEqual(info["rc"], 0)
        self.assertTrue(info["import_flags"] & DENUVO)
        pe = M.make_game(arch=64)
        for name in (".xtext", ".xcode"):
            pe.add(name, 0x200, M.TEXT_CHARS)
        self.assertFalse(self.parse(pe.build())["import_flags"] & DENUVO)

    def test_unnamed_rwx_sections_give_the_denuvo_hint(self):
        """Deathloop (Epic): Denuvo's sections without names, one of them ~440 MB read+write+execute (0xE0000020).
        Fewer than three unnamed sections, a small or non-writable unnamed blob, or named packer sections are not Denuvo."""
        DENUVO, RWX, RX, RW = 1 << 29, 0xE0000020, 0x60000020, 0xC0000020

        def build(sections, extra=(".rsrc", ".reloc")):
            pe = M.make_game(arch=64)
            for name in ("_RDATA", ".mydata"):
                pe.add(name, 0x200, M.DATA_CHARS)
            for name, vsize, chars in sections:
                pe.add(name, 0x200, chars, vsize)
            for name in extra:
                pe.add(name, 0x200, M.RDATA_CHARS)
            return self.parse(pe.build())

        deathloop = [("", 0x1B9BDFF6, RWX), ("", 0x1E464, 0x40000020), ("", 0x2E6C, RX), ("", 0x9, RX), ("", 0x61, RWX),
                     ("", 0x1F10, RW)]
        cases = [("deathloop", deathloop, True),
                 ("three unnamed, 64 MiB RWX", [("", 64 << 20, RWX), ("", 0x200, RX), ("", 0x200, RW)], True),
                 ("two unnamed", [("", 0x1B9BDFF6, RWX), ("", 0x200, RX)], False),
                 ("RWX below 64 MiB", [("", (64 << 20) - 1, RWX), ("", 0x200, RX), ("", 0x200, RW)], False),
                 ("big but not writable", [("", 0x1B9BDFF6, RX), ("", 0x200, RX), ("", 0x200, RW)], False),
                 ("big RWX named (packer)", [("UPX1", 0x1B9BDFF6, RWX), ("", 0x200, RX), ("", 0x200, RW), ("", 0x200, RW)], False)]
        for label, sections, found in cases:
            with self.subTest(label):
                info = self.parse_rc0(build(sections))
                self.assertEqual(bool(info["import_flags"] & DENUVO), found)

    def parse_rc0(self, info):
        self.assertEqual(info["rc"], 0)
        return info

    def test_pe32_plus_game_headers_sections_imports_and_checksum(self):
        pe = M.make_game(arch=64, imports=("KERNEL32.dll", "D3D11.DLL", "dxgi.dll", "steam_api64.dll", "XINPUT1_3.dll"))
        data = pe.build()
        info = self.parse(data)
        self.assertEqual((info["rc"], info["arch"], info["magic"], info["machine"], info["subsystem"]), (0, 64, 0x20B, 0x8664, 2))
        self.assertEqual([s["name"] for s in info["sections"]], [".text", ".rdata", ".data"])
        self.assertEqual(info["sections"][0]["code"], 1)
        self.assertEqual(info["sections"][1]["code"], 0)
        self.assertEqual((info["entry_rva"], info["entry_mapped"]), (pe.entry, 1))
        self.assertEqual(info["image_base"], 0x140000000)
        self.assertEqual(info["imports_valid"], 1)
        self.assertEqual(info["import_dll_count"], 5)
        self.assertEqual(info["import_flags"], FLAGS["d3d11"] | FLAGS["dxgi"] | FLAGS["steam_api64"] | FLAGS["xinput"])
        self.assertEqual(info["graphics"], 1)
        self.assertEqual((info["is_dll"], info["is_dotnet"], info["has_tls"]), (0, 0, 0))
        expected = M.pe_checksum(data, pe.checksum_offset)
        self.assertEqual((info["checksum"], info["computed_checksum"], info["checksum_rc"]), (expected, expected, 0))
        self.assertEqual(info["overlay"], len(data))

    def test_pe32_delay_imports_tls_dotnet_and_console_dll(self):
        pe = M.make_game(arch=32, imports=("kernel32.dll", "d3d9.dll", "mscoree.dll"), delay=("steam_api.dll", "OpenGL32.dll"),
                         tls=True, clr=True, subsystem=3, dll=True)
        info = self.parse(pe.build())
        self.assertEqual((info["rc"], info["arch"], info["magic"], info["machine"]), (0, 32, 0x10B, 0x14C))
        self.assertEqual((info["subsystem"], info["is_dll"], info["is_dotnet"], info["has_tls"]), (3, 1, 1, 1))
        self.assertEqual((info["import_dll_count"], info["delay_dll_count"]), (3, 2))
        self.assertEqual(info["import_flags"], FLAGS["d3d9"] | FLAGS["mscoree"] | FLAGS["steam_api"] | FLAGS["opengl"])
        self.assertEqual(info["tls_callback_rva"], pe.section(".text").rva + 0x40)
        self.assertEqual(info["image_base"], 0x400000)

    def test_signature_check_functions_are_found_by_name(self):
        """DiRT Rally: wintrust!WinVerifyTrust / imagehlp!ImageEnumerateCertificates beside steam_api - the game
        verifies Valve's signature of steam_api.dll (Steamworks layer: steamclient mode). DLL names alone do not count."""
        cases = [((("kernel32.dll", "WINTRUST.dll:WinVerifyTrust", "steam_api.dll")), (), 32, True),
                 ((("imagehlp.dll:ImageEnumerateCertificates", "steam_api64.dll")), (), 64, True),
                 ((("kernel32.dll", "steam_api.dll")), ("imagehlp.dll:ImageGetCertificateData",), 32, True),
                 ((("wintrust.dll:CryptCATAdminAcquireContext", "imagehlp.dll:MapFileAndCheckSumA")), (), 32, False),
                 ((("wintrust.dll", "imagehlp.dll")), (), 64, False)]
        for imports, delay, arch, found in cases:
            with self.subTest(imports=imports, delay=delay):
                info = self.parse(M.make_game(arch=arch, imports=imports, delay=delay).build())
                self.assertEqual(bool(info["import_flags"] & FLAGS["signature"]), found)
                self.assertEqual(info["imports_valid"], 1)

    def test_graphics_recommendation_from_imports(self):
        cases = [(("d3d12.dll", "dxgi.dll", "d3d11.dll"), 4), (("d3d8.dll",), 1), (("d3dx9_43.dll",), 1), (("d3d10_1.dll",), 1),
                 (("opengl32.dll",), 2), (("vulkan-1.dll",), 0), (("ddraw.dll",), 2), (("d3dim.dll",), 2), (("ddraw.dll", "d3d8.dll"), 1), (("kernel32.dll",), 0)]
        for imports, graphics in cases:
            with self.subTest(imports=imports):
                info = self.parse(M.make_game(imports=imports).build())
                self.assertEqual(info["graphics"], graphics)

    def test_graphics_recommendation_counts_the_d3d12_hint(self):
        # PE_HINT_D3D12 (Agility SDK shipped, "d3d12.dll" named in the executable) recommends Direct3D 12 like the import.
        info = self.run_harness("hint_graphics", 1 << 26, (1 << 26) | 8, 8, 64 | (1 << 26))
        self.assertEqual(info, [4, 4, 1, 4])

    def test_vulkan_with_dxgi_in_regular_or_delay_imports(self):
        for imports, delay in (((), ()), (("DXGI.DLL",), ()), ((), ("Dxgi.dll",))):
            with self.subTest(imports=imports, delay=delay):
                info = self.parse(M.make_game(imports=("vulkan-1.dll", *imports), delay=delay).build())
                dxgi = bool(imports or delay)
                self.assertEqual(info["import_flags"], FLAGS["vulkan"] | (FLAGS["dxgi"] if dxgi else 0))
                self.assertEqual(info["graphics"], 1 if dxgi else 0)

    def test_content_markers_ascii_utf16_case_and_block_boundaries(self):
        """pe_scan_markers (DualSense support of shipped SDL / Unity Input System / Rewired, d3d12.dll for LoadLibrary):
        ASCII any case or UTF-16LE, across the 16 KiB read blocks, only within the limit, every needle reported once."""
        sdl, ds, d3d = "SDL_JOYSTICK_HIDAPI_PS5", "DualSenseGamepadHID", "d3d12.dll"
        def scan(data, *needles, limit=1 << 30):
            return self.run_harness("markers", self.write("m.bin", data), limit, *needles)
        filler = bytes(range(1, 200)) * 200
        for at in (0, 16384 - 5, 16384 - 40, 16384, 3 * 16384 - 11, len(filler)):
            with self.subTest(at=at):
                data = filler[:at] + sdl.encode() + filler[at:]
                r = scan(data, sdl, ds, d3d)
                self.assertEqual((r["rc"], r["memory"]), (1, 1))
                wide = filler[:at] + ds.encode("utf-16-le") + filler[at:]
                self.assertEqual(scan(wide, sdl, ds, d3d)["rc"], 2)
        self.assertEqual(scan(b"xx" + b"D3D12.DLL" + b"yy" + sdl.lower().encode(), sdl, ds, d3d)["rc"], 1 | 4)
        self.assertEqual(scan(filler + sdl[:-1].encode() + b"\0" + filler, sdl)["rc"], 0)                 # cut marker
        self.assertEqual(scan(b"S\0D\0L\0_\0" + b"x" * 40, sdl)["rc"], 0)
        self.assertEqual(scan(filler + sdl.encode(), sdl, limit=len(filler))["rc"], 0)                  # past the limit
        self.assertEqual(scan(filler + sdl.encode(), sdl, limit=len(filler) + len(sdl))["rc"], 1)
        self.assertEqual(scan(b"", sdl)["rc"], 0)
        for bad in ("", "x" * 65, "tab\there", "zażółć"):
            with self.subTest(bad=bad):
                self.assertEqual(scan(b"abc", sdl, bad), {"rc": -1, "errno": errno.EINVAL, "memory": -1})
        self.assertEqual(scan(b"abc", *["n%d" % i for i in range(33)])["errno"], errno.EINVAL)

    def test_version_resource_strings(self):
        """pe_version_string (1.4.5, Death Stranding rule by exe traits): StringFileInfo texts by key, bounded and safe."""
        def version(pe, *keys, cap=64):
            return self.run_harness("version", self.write("v.exe", pe.build()), cap, *keys)
        pe = M.make_game()
        M.add_version_resource(pe, {"CompanyName": "Synthetic Studio", "ProductName": "DEATH STRANDING DIRECTOR'S CUT",
                                               "FileDescription": "Gra \u017c\u00f3\u0142w"})
        r = version(pe, "ProductName", "CompanyName", "FileDescription", "productname", "InternalName")
        self.assertEqual(r, {"ProductName": [0, "DEATH STRANDING DIRECTOR'S CUT"], "CompanyName": [0, "Synthetic Studio"],
                             "FileDescription": [0, "Gra ???w"], "productname": [1, ""], "InternalName": [1, ""]})
        self.assertEqual(version(pe, "ProductName", cap=6)["ProductName"], [0, "DEATH"])          # cut to the capacity
        self.assertEqual(version(M.make_game(), "ProductName")["ProductName"], [1, ""])  # no resources
        other = M.make_game()
        M.add_version_resource(other, {"ProductName": "X"}, type_id=3)                   # icons only
        self.assertEqual(version(other, "ProductName")["ProductName"], [1, ""])
        # damaged blocks: a length past the resource, a zero length, a key without its end
        for blob in (struct.pack("<HHH", 0x7000, 0, 0) + b"V\0S\0\0\0", struct.pack("<HHH", 0, 0, 0) * 4,
                     struct.pack("<HHH", 14, 0, 0) + b"V\0S\0_\0V\0"):
            with self.subTest(blob=blob):
                bad = M.make_game()
                M.add_version_resource(bad, blob=blob)
                self.assertEqual(version(bad, "ProductName")["ProductName"][0], -1)
        # a resource larger than PE_VERSION_MAX is read in part: a string in the first 8 KiB is still found
        big = M.make_game()
        strings = {"ProductName": "DEATH STRANDING"}
        strings.update({"Pad%d" % i: "x" * 200 for i in range(60)})
        M.add_version_resource(big, strings)
        self.assertEqual(version(big, "ProductName", "Pad59")["ProductName"], [0, "DEATH STRANDING"])
        self.assertIn(version(big, "Pad59")["Pad59"][0], (1, -1))                                 # past the 8 KiB read
        self.assertEqual(version(big, "", cap=8), {"": [-1, ""]})

    def test_import_name_table_is_case_insensitive_with_prefixes(self):
        names = ["D3D9.dll", "d3dx11_43.dll", "VULKAN-1.DLL", "uplay_r1_loader64.dll", "upc_r2_loader64.dll",
                 "EOSSDK-Win64-Shipping.dll", "Galaxy64.dll", "EasyAntiCheat_x64.dll", "BEClient_x64.dll", "dinput8.dll",
                 "steam_api.dll.bak", "", "x" * 300, "SDL2.dll", "sdl3.DLL", "libScePad.dll", "libScePadUser64.dll", "SDL2_mixer.dll"]
        self.assertEqual(self.run_harness("imports", *names),
                         [FLAGS["d3d9"], FLAGS["d3d11"], FLAGS["vulkan"], FLAGS["ubisoft"], FLAGS["ubisoft"], FLAGS["eos"],
                          FLAGS["galaxy"], FLAGS["anticheat"], FLAGS["anticheat"], FLAGS["dinput"], 0, 0, 0,
                          FLAGS["sdl"], FLAGS["sdl"], FLAGS["scepad"], FLAGS["scepad"], 0])

    def test_other_machines_parse_with_unknown_arch_but_mismatched_magic_is_rejected(self):
        info = self.parse(M.make_game(arch=64, machine=0xAA64).build())
        self.assertEqual((info["rc"], info["arch"], info["machine"]), (0, 0, 0xAA64))
        pe = M.make_game(arch=64)
        pe.machine = 0x14C
        self.assertEqual(self.parse(pe.build())["rc"], -1)
        pe = M.make_game(arch=32)
        pe.machine = 0x8664
        self.assertEqual(self.parse(pe.build())["rc"], -1)

    def test_malformed_headers_are_rejected_without_crash(self):
        good = M.make_game().build()
        lfanew = 0x80

        def patched(offset, fmt, value):
            data = bytearray(good)
            struct.pack_into(fmt, data, offset, value)
            return bytes(data)
        cases = {
            "not_mz": b"ZM" + good[2:],
            "lfanew_beyond": patched(0x3C, "<I", len(good) + 16),
            "lfanew_small": patched(0x3C, "<I", 8),
            "lfanew_huge": patched(0x3C, "<I", 0xFFFFFFF0),
            "no_pe_signature": patched(lfanew, "<I", 0x4551),
            "zero_sections": patched(lfanew + 6, "<H", 0),
            "too_many_sections": patched(lfanew + 6, "<H", 97),
            "optional_too_small": patched(lfanew + 20, "<H", 64),
            "bad_magic": patched(lfanew + 24, "<H", 0x107),
            "zero_image_size": patched(lfanew + 24 + 56, "<I", 0),
            "raw_beyond_eof": patched(lfanew + 24 + 240 + 16, "<I", 0x100000),
            "va_overflow": patched(lfanew + 24 + 240 + 12, "<I", 0xFFFFF000),
            "descending_va": patched(lfanew + 24 + 240 + 40 + 12, "<I", 0x800),
            "sections_past_eof": patched(lfanew + 6, "<H", 96),
        }
        for name, data in cases.items():
            with self.subTest(case=name):
                result = self.parse(data, name + ".exe")
                self.assertEqual((result["rc"], result["errno"]), (-1, errno.EINVAL))
        for cut in list(range(0, 0x400, 37)) + [len(good) - 1]:
            with self.subTest(cut=cut):
                self.assertEqual(self.parse(good[:cut], "cut.exe")["rc"], -1)

    def test_bad_import_tables_degrade_without_failing_the_parse(self):
        pe = M.make_game(imports=("kernel32.dll", "d3d11.dll"))
        pe.dirs[1] = (0x7FFF0000, 40)
        info = self.parse(pe.build())
        self.assertEqual((info["rc"], info["imports_valid"], info["import_flags"]), (0, 0, 0))
        # Name RVA at the very end of .rdata without a terminator.
        pe = M.make_game(imports=("kernel32.dll",))
        rdata = pe.section(".rdata")
        rdata.data[0x1000 - 8:0x1000] = b"ABCDEFGH"
        struct.pack_into("<I", rdata.data, 12, rdata.rva + 0x1000 - 8)
        info = self.parse(pe.build())
        self.assertEqual((info["rc"], info["imports_valid"], info["import_dll_count"]), (0, 0, 0))
        # More than 512 descriptors: truncated, never an endless walk.
        pe = M.PE(arch=64)
        text = pe.add(".text", 0x200, M.TEXT_CHARS)
        text.data[:] = M.synthetic_code(0x200, 3)
        big = pe.add(".idata", 0x3000, M.RDATA_CHARS)
        name_at = 0x2F00
        big.data[name_at:name_at + 10] = b"d3d9.dll\0\0"
        for i in range(520):
            struct.pack_into("<IIIII", big.data, 20 * i, 0, 0, 0, big.rva + name_at, 0)
        pe.dirs[1] = (big.rva, 20 * 521)
        pe.entry = text.rva
        info = self.parse(pe.build())
        self.assertEqual((info["rc"], info["imports_truncated"], info["import_dll_count"], info["import_flags"]),
                         (0, 1, 512, FLAGS["d3d9"]))

    def test_tls_pointing_outside_the_image_is_ignored(self):
        pe = M.make_game(arch=64, tls=True)
        rdata = pe.section(".rdata")
        struct.pack_into("<Q", rdata.data, pe.tls_callbacks_offset, 0x10)
        info = self.parse(pe.build())
        self.assertEqual((info["rc"], info["has_tls"], info["tls_callback_rva"]), (0, 1, 0))

    def test_entry_point_outside_sections_is_reported_unmapped(self):
        pe = M.make_game()
        pe.entry = 0x7FFF0000
        info = self.parse(pe.build())
        self.assertEqual((info["rc"], info["entry_mapped"]), (0, 0))

    def test_reader_refuses_symlinks_directories_and_missing_files(self):
        target = self.write("real.exe", M.make_game().build())
        link = self.work / "link.exe"
        if link.exists() or link.is_symlink():
            link.unlink()
        link.symlink_to(target)
        self.assertEqual(self.run_harness("parse", link)["errno"], errno.ELOOP)
        self.assertEqual(self.run_harness("parse", self.work)["errno"], errno.EINVAL)
        self.assertEqual(self.run_harness("parse", self.work / "missing.exe")["errno"], errno.ENOENT)
        self.assertEqual(self.run_harness("nulls"), [-1, -1, -1, -1, 1, -1, 1])

    def test_fuzzed_headers_never_crash_under_sanitizers(self):
        for arch in (32, 64):
            with self.subTest(arch=arch):
                path = self.write(f"fuzz{arch}.exe", M.make_game(arch=arch, tls=True, delay=("steam_api.dll",)).build())
                result = self.run_harness("fuzz", path, 4000, 1000 + arch)
                self.assertEqual(result["iterations"], 4000)
                self.assertGreater(result["parsed"], 100)

    def test_fuzzed_version_resource_never_crashes_under_sanitizers(self):
        """1.4.5 review: pe_version_string on mutated resource directories and VS_VERSIONINFO blobs (flips aimed at .rsrc)."""
        pe = M.make_game()
        rsrc = M.add_version_resource(pe, {"CompanyName": "Synthetic", "ProductName": "DEATH STRANDING", "FileDescription": "x" * 40})
        data = pe.build()
        path = self.write("fuzz_rsrc.exe", data)
        for seed in (7, 8):
            with self.subTest(seed=seed):
                result = self.run_harness("fuzz", path, 6000, seed, rsrc.raw_offset)
                self.assertEqual(result["iterations"], 6000)
                self.assertGreater(result["parsed"], 1000)
                self.assertGreater(result["version_found"], 100)      # the parser is reached and still finds the text
                self.assertGreater(result["version_errors"], 10)      # and damaged blobs are refused

    def test_role_classification_by_name_and_directory(self):
        cases = {
            "Game.exe": "game", "bin/win64/MyGame.exe": "game", "Launcher.exe": "launcher", "GameConfig.exe": "launcher",
            "unins000.exe": "tool", "_CommonRedist/vcredist/2019/VC_redist.x64.exe": "tool", "DirectX/DXSETUP.exe": "tool",
            "UnityCrashHandler64.exe": "tool", "Engine/Binaries/Win64/CrashReportClient.exe": "tool",
            "EasyAntiCheat/EasyAntiCheat_Setup.exe": "anticheat", "start_protected_game.exe": "anticheat",
            "BEService_x64.exe": "anticheat", "Uplay/upc.exe": "third_party", "EADesktop.exe": "third_party",
            "Link2EA.exe": "third_party", "PlayGTAV.exe": "third_party", "Redist\\dxwebsetup.exe": "tool",
            "Support/Readme.exe": "tool", "x" * 400: "tool", "trine1_launcher.exe": "launcher", "trine1_game.exe": "game",
            "editor.exe": "launcher", "Editor_Initialize.exe": "launcher", "GameSetup.exe": "launcher", "CrashSender.exe": "tool",
            "BugReporter.exe": "tool", "Settings.exe": "launcher",
            "bin/BREAKPAD_SERVER.EXE": "tool", "crashpad_handler.exe": "tool", "UnityCrashHandler32.exe": "tool",
            "BsSndRpt.exe": "tool", "BugSplat64.exe": "tool", "WERFAULT.EXE": "tool", "WargamingErrorMonitor.exe": "tool",
            "Crash_Reporter.exe": "tool", "Crash-Reporter.exe": "tool", "CrashReporter.exe": "tool",
            "DetroitBecomeHuman.ps5steam.exe": "game", "breakpad_server/Game.exe": "game",
        }
        self.assertEqual(self.run_harness("classify", *cases), [ROLE[v] for v in cases.values()])

    def test_path_normalisation(self):
        cases = [("bin\\Game.exe", [0, "bin/Game.exe"]), ("./a//b/./c.exe", [0, "a/b/c.exe"]), ("", [0, ""]), (".", [0, ""]),
                 ("..\\evil.exe", [-1, ""]), ("a/../b.exe", [-1, ""]), ("/abs/x.exe", [-1, ""]), ("\\abs.exe", [-1, ""]),
                 ("C:\\Games\\x.exe", [-1, ""]), ("a:b.exe", [-1, ""]), ("tab\there.exe", [-1, ""]),
                 ("zażółć/gęślą.exe", [0, "zażółć/gęślą.exe"]), ("a" * 300, [-1, ""])]
        self.assertEqual(self.run_harness("normalize", *[c[0] for c in cases]), [c[1] for c in cases])
        self.assertEqual(self.run_harness("normalize_small", "abcdefgh"), {"rc": -1, "errno": errno.ENAMETOOLONG})

    # Launch selection -------------------------------------------------------------------------------------------
    def select(self, launches, files, prefer=64):
        lines = []
        for l in launches:
            d = {"exe": "", "args": "", "wd": "", "win": 1, "other": 0, "arch": 0, "default": 1, "beta": "", **l}
            lines.append("\t".join(["L", d["exe"], d["args"], d["wd"], str(d["win"]), str(d["other"]), str(d["arch"]),
                                    str(d["default"]), d["beta"]]))
        for f in files:
            lines.append("N" if f is None else "\t".join(["F", f[0], str(f[1])]) if isinstance(f, tuple) else "\t".join(["F", f, "1"]))
        spec = self.work / "spec.txt"
        spec.write_text("\n".join(lines) + "\n", encoding="utf-8")
        return self.run_harness("select", spec, prefer)

    def test_default_windows_option_matches_case_insensitively_and_keeps_exact_case(self):
        r = self.select([{"exe": "BIN\\win64\\GAME.EXE", "args": "\x02 -novid  -w 1920\x01 "}],
                        ["readme.txt", "bin/Win64/Game.exe", "bin/Win64/data.pak"])
        self.assertEqual((r["rc"], r["launch_index"], r["file_index"], r["confidence"]), (0, 0, 1, 2))
        self.assertEqual((r["executable"], r["working_dir"], r["arguments"]), ("bin/Win64/Game.exe", "bin/Win64", "-novid  -w 1920"))
        self.assertEqual(r["role"], ROLE["game"])

    def test_beta_and_non_windows_options_are_skipped_unspecified_os_accepted(self):
        files = ["linux/game.exe", "beta.exe", "any.exe"]
        r = self.select([{"exe": "beta.exe", "beta": "public_beta"}, {"exe": "linux/game.exe", "win": 0, "other": 1},
                         {"exe": "any.exe", "win": 0, "other": 0}], files)
        self.assertEqual((r["rc"], r["launch_index"], r["executable"]), (0, 2, "any.exe"))

    def test_architecture_preference_and_default_type_ordering(self):
        files = ["x86/game.exe", "x64/game.exe"]
        options = [{"exe": "x86/game.exe", "arch": 32}, {"exe": "x64/game.exe", "arch": 64}]
        self.assertEqual(self.select(options, files, 64)["executable"], "x64/game.exe")
        self.assertEqual(self.select(options, files, 32)["executable"], "x86/game.exe")
        self.assertEqual(self.select(options, files, 0)["executable"], "x86/game.exe")
        self.assertEqual(self.select(options, files, 64)["arch_hint"], 64)
        options = [{"exe": "x64/game.exe", "arch": 64, "default": 0}, {"exe": "x86/game.exe", "arch": 32}]
        self.assertEqual(self.select(options, files, 64)["executable"], "x86/game.exe")
        options = [{"exe": "x86/game.exe", "arch": 32}, {"exe": "x64/game.exe", "arch": 0}]
        self.assertEqual(self.select(options, files, 64)["executable"], "x64/game.exe")

    def test_missing_files_and_traversal_fall_through_to_next_option(self):
        r = self.select([{"exe": "missing.exe"}, {"exe": "..\\..\\evil.exe"}, {"exe": "tool.bat"}, {"exe": "ok.exe"}],
                        ["ok.exe", "tool.bat", "evil.exe"])
        self.assertEqual((r["rc"], r["launch_index"], r["executable"]), (0, 3, "ok.exe"))

    def test_third_party_launcher_option_loses_to_game_option(self):
        files = ["Uplay/upc.exe", "Bin/GameApp.exe"]
        r = self.select([{"exe": "Uplay\\upc.exe"}, {"exe": "Bin\\GameApp.exe", "default": 0}], files)
        self.assertEqual((r["launch_index"], r["executable"], r["role"]), (1, "Bin/GameApp.exe", ROLE["game"]))
        # Only blocked options and nothing else installed: the option is reported with its role.
        r = self.select([{"exe": "start_protected_game.exe"}], ["start_protected_game.exe"])
        self.assertEqual((r["rc"], r["launch_index"], r["role"]), (0, 0, ROLE["anticheat"]))

    def test_heuristic_without_usable_launch_options(self):
        files = [("_CommonRedist/vcredist_x64.exe", 9000), ("Game/Binaries/Win64/Game-Win64-Shipping.exe", 90000),
                 ("Game.exe", 300), ("UnityCrashHandler64.exe", 5000), ("Launcher.exe", 100000), ("data.pak", 10 ** 9), None]
        r = self.select([{"exe": "nothere.exe"}], files)
        self.assertEqual((r["rc"], r["launch_index"], r["confidence"], r["executable"], r["working_dir"]),
                         (0, -1, 1, "Game/Binaries/Win64/Game-Win64-Shipping.exe", "Game/Binaries/Win64"))
        r = self.select([], [("b/one.exe", 10), ("a/two.exe", 10), ("c/big.exe", 50)])
        self.assertEqual(r["executable"], "c/big.exe")
        r = self.select([], [("b/one.exe", 10), ("a/two.exe", 10)])
        self.assertEqual(r["executable"], "a/two.exe")
        r = self.select([], [("launcher.exe", 10), ("sub/game.exe", 1)])
        self.assertEqual(r["executable"], "sub/game.exe")

    def test_debug_build_yields_only_to_its_release_sibling(self):
        files = [("Bin/Foo_dEBug.EXE", 900), ("Bin/FOO.exe", 20), ("Bin/FooLauncher.exe", 30)]
        for choice in ([], [{"exe": "Bin\\FooLauncher.exe"}], [{"exe": "Bin/Foo_Debug.exe", "args": "-debug", "arch": 32}]):
            with self.subTest(choice=choice):
                r = self.select(choice, files)
                self.assertEqual((r["executable"], r["working_dir"], r["file_index"]), ("Bin/FOO.exe", "Bin", 1))
                self.assertEqual((r["launch_index"], r["arguments"], r["arch_hint"]), (-1, "", 0))
        r = self.select([{"exe": "Bin/Foo_Debug.exe"}, {"exe": "Bin/Foo.exe", "default": 0, "args": "-play", "wd": "."}], files)
        self.assertEqual((r["executable"], r["launch_index"], r["arguments"], r["working_dir"]), ("Bin/FOO.exe", 1, "-play", ""))
        for other in ([], ["Other/Foo.exe"], ["Bin/FooBar.exe"]):
            r = self.select([{"exe": "Bin/Foo_Debug.exe", "args": "-keep"}], files[:1] + other)
            self.assertEqual((r["executable"], r["arguments"]), ("Bin/Foo_dEBug.EXE", "-keep"))
        self.assertEqual(self.select([], [("Debugger.exe", 900), "Debug.exe"])["executable"], "Debugger.exe")

    def test_aow3_prefers_game_even_when_tools_are_larger(self):
        files = [("AoW3.exe", 1), ("AoW3Launcher.exe", 2), ("AoW3_Debug.exe", 3), ("AoW3_Editor.exe", 4),
                 ("AoW3_PackageManager.exe", 5), ("ModContentEd.exe", 6), ("ModResourceEd.exe", 7)]
        for choice in ([], [{"exe": "AoW3Launcher.exe", "args": "-qt"}], [{"exe": "AoW3_Debug.exe"}]):
            r = self.select(choice, files)
            self.assertEqual((r["executable"], r["arguments"], r["launch_index"]), ("AoW3.exe", "", -1))

    def test_bootstrapper_option_runs_its_game_sibling(self):
        """Trine 4 (690640): the default option trine4.exe is the EOS bootstrapper that CreateProcess-es
        trine4_game.exe (unsupported on prospero-win); "<stem>_game.exe" beside it is chosen."""
        files = [("trine4.exe", 2_632_704), ("trine4_game.exe", 71_769_600), ("tools/crashreporter.exe", 400_000)]
        r = self.select([{"exe": "trine4.exe", "args": ""}], files)
        self.assertEqual((r["rc"], r["executable"], r["launch_index"]), (0, "trine4_game.exe", -1))
        # Fahrenheit: Indigo Prophecy (312840): Fahrenheit.exe is a Qt launcher (its DLLs in Fahrenheit.exe.local/,
        # which Wine does not search); the game is FahrenheitSub.exe beside it.
        r = self.select([{"exe": "Fahrenheit.exe", "args": ""}], [("Fahrenheit.exe", 1_000_000), ("FahrenheitSub.exe", 9_175_040),
                                                                  ("DrvSetup.exe", 389_120), ("Fahrenheit.exe.local/SDL2.dll", 1_148_416)])
        self.assertEqual((r["rc"], r["executable"], r["launch_index"]), (0, "FahrenheitSub.exe", -1))
        # A plain game without a sibling keeps Steam's option and its arguments.
        r = self.select([{"exe": "game.exe", "args": "-fullscreen"}], [("game.exe", 10_000), ("game_editor.exe", 20_000)])
        self.assertEqual((r["executable"], r["arguments"], r["launch_index"]), ("game.exe", "-fullscreen", 0))

    def test_unity_bootstrap_runs_its_player_and_known_starters_their_game(self):
        """Night 2026-11-16 (PEERS A22/A24): SUPERHOT.exe beside UnityPlayer.dll without a SUPERHOT_Data folder starts SH.exe,
        the one program whose SH_Data holds Unity's data (globalgamemanagers, data.unity3d, mainData, Managed/, il2cpp_data/);
        the heuristic does the same. A player itself, two players, none, or no UnityPlayer.dll: the chosen file stays.
        GTA IV's PlayGTAIV.exe (and the older LaunchGTAIV.exe / LaunchEFLC.exe) start the game beside them."""
        files = [("SUPERHOT.exe", 650_000), ("UnityPlayer.dll", 25_000_000), ("SH.exe", 650_000), ("SH_Data/globalgamemanagers", 9),
                 ("SH_Data/level0", 9)]
        r = self.select([{"exe": "SUPERHOT.exe", "args": "-x"}], files)
        self.assertEqual((r["rc"], r["executable"], r["launch_index"], r["confidence"], r["arguments"]), (0, "SH.exe", -1, 1, ""))
        for data in ("SH_Data/data.unity3d", "SH_Data/mainData", "SH_Data/Managed/Assembly-CSharp.dll", "sh_data/il2cpp_data/Metadata/x.dat"):
            with self.subTest(data=data):
                self.assertEqual(self.select([{"exe": "SUPERHOT.exe"}], files[:3] + [(data, 9)])["executable"], "SH.exe")
        self.assertEqual(self.select([], [("Game/Boot.exe", 9_000_000), ("Game/UnityPlayer.dll", 9), ("Game/Real.exe", 600_000),
                                          ("Game/Real_Data/globalgamemanagers", 9)])["executable"], "Game/Real.exe")
        for other in ([("SUPERHOT_Data/globalgamemanagers", 9)], [("Two.exe", 9), ("Two_Data/mainData", 9)], ):
            with self.subTest(other=other):
                self.assertEqual(self.select([{"exe": "SUPERHOT.exe"}], files + other)["executable"], "SUPERHOT.exe")
        self.assertEqual(self.select([{"exe": "SUPERHOT.exe"}], [f for f in files if f[0] != "UnityPlayer.dll"])["executable"], "SUPERHOT.exe")
        self.assertEqual(self.select([{"exe": "SUPERHOT.exe"}], files[:3] + [("SH_Data/readme.txt", 9)])["executable"], "SUPERHOT.exe")
        for starter, game in (("PlayGTAIV.exe", "GTAIV.exe"), ("LaunchGTAIV.exe", "GTAIV.exe"), ("LaunchEFLC.exe", "EFLC.exe"),
                              ("Control.exe", "Control_DX11.exe")):
            with self.subTest(starter=starter):
                r = self.select([{"exe": "GTAIV\\" + starter}], [("GTAIV/" + starter, 9), ("GTAIV/" + game, 15_000_000), ("GTAIV/x.exe", 1)])
                self.assertEqual((r["executable"], r["working_dir"]), ("GTAIV/" + game, "GTAIV"))
        r = self.select([{"exe": "BeamNG.drive.exe"}], [("BeamNG.drive.exe", 9), ("Bin64/BeamNG.drive.x64.exe", 90_000_000)])
        self.assertEqual((r["executable"], r["working_dir"]), ("Bin64/BeamNG.drive.x64.exe", "Bin64"))
        r = self.select([{"exe": "PlayGTAIV.exe"}], [("PlayGTAIV.exe", 9), ("other/GTAIV.exe", 9)])
        self.assertEqual(r["executable"], "PlayGTAIV.exe")
        # Another game's Control.exe, and Control with its Direct3D 12 program only, stay as they are.
        for beside in ("Game.dll", "Control_DX12.exe"):
            with self.subTest(beside=beside):
                r = self.select([{"exe": "Control.exe"}], [("Control.exe", 90_000), (beside, 9)])
                self.assertEqual(r["executable"], "Control.exe")

    def test_unreal_bootstrap_runs_its_shipping_build(self):
        """Demon of the Dark (2582100): the option DemonOfTheDark.exe is the Unreal bootstrap that CreateProcess-es
        Updated/Binaries/Win64/Updated-Win64-Shipping.exe; alone it shows a small error window."""
        files = [("DemonOfTheDark.exe", 273_920), ("Updated/Binaries/Win64/Updated-Win64-Shipping.exe", 90_000_000),
                 ("Updated/Binaries/Win32/Updated-Win32-Shipping.exe", 95_000_000),
                 ("Engine/Binaries/Win64/CrashReportClient.exe", 30_000_000), ("Updated/Content/Paks/Updated-WindowsNoEditor.pak", 10 ** 9)]
        r = self.select([{"exe": "DemonOfTheDark.exe", "args": ""}], files)
        self.assertEqual((r["rc"], r["executable"], r["launch_index"], r["confidence"], r["working_dir"]),
                         (0, "Updated/Binaries/Win64/Updated-Win64-Shipping.exe", -1, 1, "Updated/Binaries/Win64"))
        self.assertEqual(self.select([], files)["executable"], "Updated/Binaries/Win64/Updated-Win64-Shipping.exe")
        # Another project's build, a nested root exe or a non-shipping build is not a bootstrap pair.
        for other in ([("Other/Binaries/Win64/Updated-Win64-Shipping.exe", 9)], [("Updated/Binaries/Win64/Updated.exe", 9)],
                      [("Updated/Binaries/Win64/Updated-Win64-Test.exe", 9)]):
            r = self.select([{"exe": "DemonOfTheDark.exe", "args": "-x"}], [("DemonOfTheDark.exe", 273_920)] + other)
            self.assertEqual((r["executable"], r["arguments"], r["launch_index"]), ("DemonOfTheDark.exe", "-x", 0))
        r = self.select([{"exe": "bin\\Game.exe"}], [("bin/Game.exe", 10), ("Game/Binaries/Win64/Game-Win64-Shipping.exe", 9)])
        self.assertEqual(r["executable"], "bin/Game.exe")

    def test_launcher_option_runs_the_game_behind_it(self):
        """Trine (35700): Steam's default option is trine1_launcher.exe, a configurator whose "Start"
        spawns trine1_game.exe; prospero-win runs one process, so the game itself is chosen."""
        trine = [("_enchanted_edition_/trine1_launcher.exe", 5_000_000), ("_enchanted_edition_/trine1.exe", 2_600_000),
                 ("_enchanted_edition_/trine1_game.exe", 39_000_000), ("_enchanted_edition_/editor.exe", 41_000_000),
                 ("_enchanted_edition_/editor_initialize.exe", 300_000), ("_enchanted_edition_/data/level.fbq", 10 ** 8)]
        r = self.select([{"exe": "_enchanted_edition_\\trine1_launcher.exe", "args": "-launcher-only"}], trine)
        self.assertEqual((r["rc"], r["executable"], r["role"], r["confidence"], r["launch_index"], r["arguments"], r["working_dir"]),
                         (0, "_enchanted_edition_/trine1_game.exe", ROLE["game"], 1, -1, "", "_enchanted_edition_"))
        # Without launch options the same set gives the game too (editors never win on size).
        self.assertEqual(self.select([], trine)["executable"], "_enchanted_edition_/trine1_game.exe")
        # No stem match: the largest game executable, a nested one included.
        r = self.select([{"exe": "GameLauncher.exe"}], [("GameLauncher.exe", 900), ("bin/x64/Shipping.exe", 800), ("tiny.exe", 10)])
        self.assertEqual(r["executable"], "bin/x64/Shipping.exe")
        # A Windows game option beats a default launcher option.
        r = self.select([{"exe": "Configurator.exe"}, {"exe": "Game.exe", "default": 0}], ["Configurator.exe", "Game.exe"])
        self.assertEqual((r["launch_index"], r["executable"], r["confidence"]), (1, "Game.exe", 2))
        # Only the launcher installed: it stays (nothing better), reported as a launcher.
        r = self.select([{"exe": "Launcher.exe", "args": "-x"}], [("Launcher.exe", 10), ("unins000.exe", 99)])
        self.assertEqual((r["executable"], r["role"], r["arguments"], r["confidence"]), ("Launcher.exe", ROLE["launcher"], "-x", 2))

    def test_working_directory_rules(self):
        files = ["Bin/Game.exe", "Data/Levels/a.dat"]
        r = self.select([{"exe": "bin/game.exe", "wd": "data\\levels"}], files)
        self.assertEqual((r["working_dir"], r["working_dir_fallback"]), ("Data/Levels", 0))
        r = self.select([{"exe": "bin/game.exe", "wd": "nowhere"}], files)
        self.assertEqual((r["working_dir"], r["working_dir_fallback"]), ("Bin", 1))
        r = self.select([{"exe": "bin/game.exe", "wd": "."}], files)
        self.assertEqual((r["working_dir"], r["working_dir_fallback"]), ("", 0))
        r = self.select([{"exe": "bin/game.exe", "wd": "..\\up"}], files)
        self.assertEqual((r["working_dir"], r["working_dir_fallback"]), ("Bin", 1))

    def test_nothing_usable_and_invalid_arguments(self):
        r = self.select([], ["readme.txt", "_CommonRedist/dxsetup.exe"])
        self.assertEqual((r["rc"], r["launch_index"], r["executable"]), (1, -1, ""))
        self.assertEqual(self.select([], [])["rc"], 1)
        self.assertEqual(self.select([{"exe": "a.exe"}], ["a.exe"], 48)["rc"], -1)


if __name__ == "__main__":
    unittest.main()
