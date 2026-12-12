"""SteamStub detection and licence-bound removal on synthetic PE files (src/steamstub.c).

Round trip: build an unprotected PE -> wrap it with the clean-room format model of
tests/make_test_pe.py -> detect -> unwrap a copy -> compare with the original.

TLS starts (3.x) use the model of docs/STEAMSTUB.md 2.1: the stub replaces slot 0 of the TLS
callback array and stores the original first callback in the header OEP field (wrap_v3 is
reused with the entry point temporarily set to that callback).

2.1/2.0 (x86) use wrap_v21/wrap_v20 (after Playden's fixture, docs/STEAMSTUB.md 2.2). An optional
check on a real 2.1 game runs when STEAMSTUB_REAL_PE names its executable (never copied into the
repository); STEAMSTUB_REAL_APPID gives its app id (default 209000)."""
import errno
import hashlib
import json
import math
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_test_pe as M  # noqa: E402

V10, V20, V21, V30, V31, UNKNOWN = 1, 2, 3, 4, 5, 6
R_NONE, R_VARIANT, R_TLS, R_FLAGS, R_UNKNOWN, R_LAYOUT = 0, 1, 2, 3, 4, 5
S_DETECT, S_ABSENT, S_LICENCE, S_UNSUPPORTED, S_COPY, S_DECRYPTED, S_VERIFIED, S_PUBLISHED, S_VERIFY_FAILED, S_IO = range(1, 11)


def sections(data):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    count, optional = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    table = pe + 24 + optional
    out = {}
    for i in range(count):
        name, vsize, va, raw_size, raw = struct.unpack_from("<8sIIII", data, table + 40 * i)
        out[name.rstrip(b"\0").decode()] = (va, raw, raw_size)
    return out


def entry_and_checksum(data):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    opt = pe + 24
    return struct.unpack_from("<I", data, opt + 16)[0], struct.unpack_from("<I", data, opt + 64)[0], opt + 64


class SteamStubTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.work = Path(cls.tmp.name)
        cls.harness = cls.work / "steamstub_harness"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=undefined", "-DSTEAMSTUB_TEST", "-I", str(ROOT / "src"),
                        "-I", str(ROOT / ".toolchain/mbedtls-3.6.7/include"), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(ROOT / "tests/fixtures/steamstub/steamstub_harness.c"), str(ROOT / "src/pe_image.c"),
                        str(ROOT / "src/steamstub.c"), str(ROOT / "src/i18n.c"), str(ROOT / "src/i18n_plural.c"), str(ROOT / "src/memory_budget.c"),
                        str(ROOT / ".toolchain/tls/host/libmbedtls.a"), "-o", str(cls.harness)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(dir=self.work))

    def run_harness(self, *args, expect=0):
        result = subprocess.run([str(self.harness), *map(str, args)], capture_output=True, text=True, timeout=180,
                                env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
        self.assertEqual(result.returncode, expect, result.stderr)
        return json.loads(result.stdout) if expect == 0 else None

    def write(self, name, data):
        path = self.dir / name
        path.write_bytes(data)
        return path

    def protected(self, arch=64, variant="3.1", appid=480, code_size=0x3000, **kw):
        game = M.make_game(arch=arch, code_size=code_size, tls=kw.pop("tls", False), seed=kw.pop("seed", 1))
        original = game.build()
        meta = M.wrap_v3(game, variant, appid=appid, **kw)
        return original, game.build(), meta

    def unwrap(self, source, destination, appid=480, confirmed=1, owned=()):
        return self.run_harness("unwrap", source, destination, appid, confirmed, *owned)

    def tls_protected(self, arch=64, variant="3.1", header_size=None, flags=0, oep_as_va=False, extra=(), code_size=0x3000,
                      seed=1, appid=480):
        """3.x started from TLS slot 0; extra = further original callbacks (offsets into .text)."""
        game = M.make_game(arch=arch, code_size=code_size, tls=True, seed=seed)
        rdata, text = game.section(".rdata"), game.section(".text")
        fmt = "<Q" if game.ptr == 8 else "<I"
        slots = [game.va(text.rva + 0x40)] + [game.va(text.rva + x) for x in extra] + [0]
        for i, value in enumerate(slots):
            struct.pack_into(fmt, rdata.data, game.tls_callbacks_offset + i * game.ptr, value)
        original = game.build()
        entry = game.entry
        game.entry = text.rva + 0x40
        meta = M.wrap_v3(game, variant, header_size=header_size, flags=flags, oep_as_va=oep_as_va, seed=seed, appid=appid)
        stub, game.entry = game.entry, entry
        struct.pack_into(fmt, rdata.data, game.tls_callbacks_offset, game.va(stub))
        meta.update(entry=entry, callback=text.rva + 0x40, stub_rva=stub, slot=game.tls_callbacks_offset, ptr=game.ptr,
                    array_rva=rdata.rva + game.tls_callbacks_offset)
        return original, game.build(), meta, game

    def assert_round_trip(self, original, wrapped, result, out_path, meta, encrypted=True):
        output = out_path.read_bytes()
        via_tls = "callback" in meta
        self.assertEqual(len(output), len(wrapped))
        sec_o, sec_w = sections(original), sections(output)
        for name in (".text", ".rdata", ".data"):
            va, raw, size = sec_o[name]
            self.assertEqual(output[sec_w[name][1]:sec_w[name][1] + size], original[raw:raw + size], name)
        self.assertIn(".bind", sec_w)
        entry, checksum, offset = entry_and_checksum(output)
        self.assertEqual(entry, meta["entry"] if via_tls else meta["oep"])
        self.assertEqual(result["entry_rva"], entry)
        self.assertEqual(result["tls_callback_rva"], meta["oep"] if via_tls else 0)
        self.assertEqual(checksum, M.pe_checksum(output, offset))
        differing = [i for i in range(len(output)) if output[i] != wrapped[i]]
        text_va, text_raw, text_size = sec_w[".text"]
        allowed = set(range(offset, offset + 4))
        if via_tls:  # slot 0 of the TLS callback array (in .rdata), entry point untouched
            slot = sec_w[".rdata"][1] + meta["slot"]
            allowed |= set(range(slot, slot + meta["ptr"]))
        else:
            allowed |= set(range(offset - 48, offset - 44))
        if encrypted:
            allowed |= set(range(text_raw, text_raw + text_size))
        self.assertTrue(set(differing) <= allowed, "bytes outside text/entry/checksum changed")
        self.assertEqual(result["memory_current"], 0)
        self.assertLess(result["entropy"], 7200)
        self.assertEqual(result["events"][-1], [S_PUBLISHED, result["variant"]])
        self.assertFalse(Path(str(out_path) + ".tmp").exists())

    # Detection --------------------------------------------------------------------------------------------------
    def test_plain_executable_and_unused_bind_section_are_not_stubs(self):
        plain = self.write("plain.exe", M.make_game().build())
        info = self.run_harness("detect", plain)
        self.assertEqual((info["variant"], info["has_bind"], info["text"]), (0, 0, "brak SteamStub"))
        game = M.make_game()
        game.add(".bind", 0x200, M.BIND_CHARS)
        info = self.run_harness("detect", self.write("bind.exe", game.build()))
        self.assertEqual((info["variant"], info["has_bind"]), (0, 1))
        result = self.unwrap(plain, self.dir / "out.exe")
        self.assertEqual((result["rc"], result["events"]), (1, [[S_DETECT, 0], [S_ABSENT, 0]]))
        self.assertFalse((self.dir / "out.exe").exists())

    def test_detects_3x_variants_and_header_fields(self):
        cases = [(64, "3.1", None, False), (32, "3.1", None, True), (32, "3.0", 0xD0, True), (64, "3.0", 0xB0, False),
                 (32, "3.0", 0xB0, False)]
        for arch, variant, size, as_va in cases:
            with self.subTest(arch=arch, variant=variant, size=size):
                _, wrapped, meta = self.protected(arch, variant, appid=1234567, header_size=size, oep_as_va=as_va, flags=0x22)
                info = self.run_harness("detect", self.write("w.exe", wrapped))
                self.assertEqual(info["variant"], V31 if variant == "3.1" else V30)
                self.assertEqual((info["arch"], info["app_id"], info["flags"], info["encrypted"]), (arch, 1234567, 0x22, 1))
                self.assertEqual((info["stub_rva"], info["oep_rva"]), (meta["stub_rva"], meta["oep"]))
                self.assertEqual((info["header_size"], info["header_rva"]), (meta["header_size"], meta["stub_rva"] - meta["header_size"]))
                self.assertEqual((info["code_size"], info["unwrap_supported"], info["reason"]), (meta["code_size"], 1, R_NONE))
                self.assertEqual(info["text"], f"SteamStub {variant} ({'x64' if arch == 64 else 'x86'})")

    def test_tls_start_with_unknown_original_callback_is_refused(self):
        # Hand-over to the program entry point: the original first callback is not recorded anywhere we know.
        _, wrapped, meta = self.protected(64, "3.1", tls=True, via_tls=True)
        path = self.write("tls.exe", wrapped)
        info = self.run_harness("detect", path)
        self.assertEqual((info["variant"], info["via_tls"], info["unwrap_supported"], info["reason"]), (V31, 1, 0, R_TLS))
        self.assertEqual(info["text"], "niewspierane: SteamStub 3.1 (x64), start z TLS")
        self.assertEqual(info["reason_text"], "start z TLS bez jednoznacznego oryginalnego wywołania")
        result = self.unwrap(path, self.dir / "o.exe")
        self.assertEqual((result["rc"], result["events"][-1]), (3, [S_UNSUPPORTED, R_TLS]))
        self.assertFalse((self.dir / "o.exe").exists())
        # Hand-over to a callback that is still in the table (the stub may have prepended itself).
        _, wrapped, meta, game = self.tls_protected(32, "3.0", header_size=0xD0, extra=(0x80,))
        rdata = game.section(".rdata")
        struct.pack_into("<I", rdata.data, meta["slot"] + 4, game.va(meta["callback"]))
        info = self.run_harness("detect", self.write("tls2.exe", game.build()))
        self.assertEqual((info["variant"], info["via_tls"], info["unwrap_supported"], info["reason"]), (V30, 1, 0, R_TLS))

    def test_tls_start_layout_errors_are_unsupported(self):
        cases = {}
        # Another TLS callback still starts inside .bind.
        _, _, meta, game = self.tls_protected(64, "3.1", extra=(0x80,))
        struct.pack_into("<Q", game.section(".rdata").data, meta["slot"] + 8, game.va(game.section(".bind").rva + 4))
        cases["second_callback_in_bind"] = game.build()
        # The program entry point is not code.
        _, _, meta, game = self.tls_protected(64, "3.1")
        game.entry = game.section(".data").rva
        cases["entry_in_data"] = game.build()
        # More callbacks than the bounded walk accepts (no terminator within 64 entries).
        _, _, meta, game = self.tls_protected(64, "3.1")
        for i in range(1, 70):
            struct.pack_into("<Q", game.section(".rdata").data, meta["slot"] + 8 * i, game.va(meta["callback"] + 16))
        cases["table_overflow"] = game.build()
        # Entry-point start while a TLS callback also starts inside .bind (3.1 and 1.0).
        game = M.make_game(arch=64, tls=True)
        M.wrap_v3(game, "3.1")
        struct.pack_into("<Q", game.section(".rdata").data, game.tls_callbacks_offset, game.va(game.section(".bind").rva + 8))
        cases["entry_start_tls_into_bind"] = game.build()
        game = M.make_game(arch=32, tls=True)
        M.wrap_v1(game)
        struct.pack_into("<I", game.section(".rdata").data, game.tls_callbacks_offset, game.va(game.section(".bind").rva + 8))
        cases["v1_tls_into_bind"] = game.build()
        for name, data in cases.items():
            with self.subTest(case=name):
                path = self.write(f"{name}.exe", data)
                info = self.run_harness("detect", path)
                self.assertNotEqual(info["variant"], 0)
                self.assertEqual((info["unwrap_supported"], info["reason"]), (0, R_LAYOUT))
                self.assertTrue(info["text"].startswith("niewspierane: "))
                result = self.unwrap(path, self.dir / "o.exe")
                self.assertEqual((result["rc"], result["events"][-1]), (3, [S_UNSUPPORTED, R_LAYOUT]))
                self.assertFalse((self.dir / "o.exe").exists())

    def test_round_trip_tls_start_every_3x_kind(self):
        cases = [(64, "3.1", None, False, 0), (32, "3.1", None, True, 0), (32, "3.0", 0xD0, True, 0), (64, "3.0", 0xB0, False, 0),
                 (32, "3.0", 0xB0, False, 0x4), (64, "3.1", None, True, 0x24)]
        for arch, variant, size, as_va, flags in cases:
            with self.subTest(arch=arch, variant=variant, size=size, flags=flags):
                original, wrapped, meta, _ = self.tls_protected(arch, variant, header_size=size, oep_as_va=as_va, flags=flags,
                                                                extra=(0x80, 0xC0), seed=arch + (size or 0) + flags, appid=730)
                source = self.write("tls_game.exe", wrapped)
                info = self.run_harness("detect", source)
                self.assertEqual((info["via_tls"], info["unwrap_supported"], info["reason"]), (1, 1, R_NONE))
                self.assertEqual((info["stub_rva"], info["oep_rva"], info["tls_array_rva"]), (meta["stub_rva"], meta["callback"], meta["array_rva"]))
                self.assertEqual(info["text"], f"SteamStub {variant} ({'x64' if arch == 64 else 'x86'}), start z TLS")
                before = hashlib.sha256(wrapped).hexdigest()
                out = self.dir / "tls_game.ps5steam.exe"
                result = self.unwrap(source, out, appid=730)
                self.assertEqual(result["rc"], 0, result)
                self.assertEqual(result["encrypted"], 0 if flags & 4 else 1)
                self.assert_round_trip(original, wrapped, result, out, meta, encrypted=not flags & 4)
                # assert_round_trip compared .rdata with the unprotected original: TLS slot 0 is restored.
                self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), before)
                again = self.run_harness("detect", out)
                self.assertEqual((again["variant"], again["has_bind"], again["via_tls"]), (0, 1, 0))

    def test_tls_start_with_wrong_key_fails_verification(self):
        game = M.make_game(arch=64, tls=True)
        text = game.section(".text")
        game.entry, entry = text.rva + 0x40, game.entry
        meta = M.wrap_v3(game, "3.1", corrupt_key=True)
        stub, game.entry = game.entry, entry
        struct.pack_into("<Q", game.section(".rdata").data, game.tls_callbacks_offset, game.va(stub))
        out = self.dir / "tls_bad.out.exe"
        result = self.unwrap(self.write("tls_bad.exe", game.build()), out)
        self.assertEqual((result["rc"], result["verify_failure"], result["via_tls"]), (4, 3, 1))
        self.assertFalse(out.exists())
        self.assertFalse(Path(str(out) + ".tmp").exists())
        self.assertEqual(result["memory_current"], 0)

    # 2.x (x86, ported from Playden) -------------------------------------------------------------------------------
    def v2_game(self, wrap, text_size=0x3000, tls=False, seed=1, **kw):
        game = M.make_game(arch=32, code_size=text_size, tls=tls, seed=seed)
        original = game.build()
        meta = wrap(game, **kw)
        return original, game.build(), meta, game

    def assert_v2_round_trip(self, original, wrapped, result, out_path, meta):
        output = out_path.read_bytes()
        self.assertEqual(len(output), len(wrapped))
        sec_o, sec_w = sections(original), sections(output)
        for name in (".text", ".rdata", ".data"):
            va, raw, size = sec_o[name]
            self.assertEqual(output[sec_w[name][1]:sec_w[name][1] + size], original[raw:raw + size], name)
        entry, checksum, offset = entry_and_checksum(output)
        self.assertEqual((entry, result["entry_rva"], checksum), (meta["oep"], meta["oep"], 0))  # checksum cleared (2.x)
        text_raw, text_size = sec_w[".text"][1], sec_w[".text"][2]
        allowed = set(range(offset, offset + 4)) | set(range(offset - 48, offset - 44))
        if meta["encrypted"]:
            allowed |= set(range(text_raw, text_raw + text_size))
        self.assertTrue({i for i in range(len(output)) if output[i] != wrapped[i]} <= allowed, "bytes outside text/entry/checksum changed")
        self.assertEqual(result["memory_current"], 0)
        self.assertLess(result["entropy"], 7200)
        self.assertEqual(result["events"][-1], [S_PUBLISHED, result["variant"]])
        self.assertFalse(Path(str(out_path) + ".tmp").exists())
        again = self.run_harness("detect", out_path)
        self.assertEqual((again["variant"], again["has_bind"]), (0, 1))

    def test_round_trip_2_1_every_form(self):
        cases = [("plain", 0x3000, {}), ("d0-header", 0x3000, {"d0_header": True}), ("pushes-in-tail", 0x3000, {"tail": "pushes"}),
                 ("a3-form", 0x3000, {"tail": "a3"}), ("not-encrypted", 0x3000, {"flags": 0x26}),
                 ("large-drmp", 0x3000, {"drmp_size": 0x3000}), ("code-over-copy-block", 0x120000, {})]
        for name, code, kw in cases:
            with self.subTest(case=name):
                original, wrapped, meta, game = self.v2_game(M.wrap_v21, text_size=code, seed=len(name), **kw)
                source = self.write("v21.exe", wrapped)
                before = hashlib.sha256(wrapped).hexdigest()
                info = self.run_harness("detect", source)
                self.assertEqual((info["variant"], info["app_id"], info["unwrap_supported"], info["reason"], info["text"], info["oep_rva"]),
                                 (V21, 208670, 1, R_NONE, "SteamStub 2.1 (x86)", meta["oep"]))
                self.assertEqual((info["header_rva"], info["header_size"], info["encrypted"]), (meta["header_rva"], meta["header_size"], int(meta["encrypted"])))
                if meta["encrypted"]:
                    self.assertEqual((info["code_rva"], info["code_size"]), (game.section(".text").rva, meta["code_size"] - 16))
                out = self.dir / "v21.ps5steam.exe"
                result = self.unwrap(source, out, appid=208670)
                self.assertEqual(result["rc"], 0, result)
                self.assert_v2_round_trip(original, wrapped, result, out, meta)
                self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), before)   # original untouched
                self.assertEqual([e[0] for e in result["events"]], [S_DETECT, S_COPY, S_DECRYPTED, S_VERIFIED, S_PUBLISHED])

    def test_round_trip_2_0_header_sizes_and_xor_code(self):
        for size in (856, 884, 952):
            for flags in (0x04, 0x00):
                with self.subTest(size=size, flags=flags):
                    original, wrapped, meta, _ = self.v2_game(M.wrap_v20, header_size=size, flags=flags, seed=size + flags)
                    source = self.write("v20.exe", wrapped)
                    info = self.run_harness("detect", source)
                    self.assertEqual((info["variant"], info["app_id"], info["unwrap_supported"], info["text"], info["header_size"],
                                      info["encrypted"], info["flags"]), (V20, 2000, 1, "SteamStub 2.0 (x86)", size, flags >> 2, flags))
                    out = self.dir / "v20.ps5steam.exe"
                    result = self.unwrap(source, out, appid=2000)
                    self.assertEqual(result["rc"], 0, result)
                    self.assert_v2_round_trip(original, wrapped, result, out, meta)

    def test_2x_refusals(self):
        def bad(name, wrap, reason, variant=V21, **kw):
            with self.subTest(case=name):
                _, wrapped, meta, _ = self.v2_game(wrap, **kw)
                source = self.write(f"{name}.exe", wrapped)
                info = self.run_harness("detect", source)
                self.assertEqual((info["variant"], info["unwrap_supported"], info["reason"]), (variant, 0, reason), name)
                self.assertTrue(info["text"].startswith("niewspierane: SteamStub "), info["text"])
                out = self.dir / f"{name}.out.exe"
                result = self.unwrap(source, out, appid=meta.get("appid") or 480)
                self.assertEqual((result["rc"], result["events"][-1]), (3, [S_UNSUPPORTED, reason]))
                self.assertFalse(out.exists())
                self.assertEqual(result["memory_current"], 0)
        bad("v21-flags", M.wrap_v21, R_FLAGS, flags=0x100)
        bad("v21-flag-40", M.wrap_v21, R_FLAGS, flags=0x40)
        bad("v21-no-drmp-pattern", M.wrap_v21, R_VARIANT, pattern=False)
        bad("v21-start", lambda g: M.wrap_v2(g, "2.1"), R_LAYOUT)
        bad("v21-oep-in-bind", M.wrap_v21, R_LAYOUT, entry=0x400000 + 0x6C00)
        bad("v21-oep-outside", M.wrap_v21, R_LAYOUT, entry=0x7FFF0000)
        bad("v21-oep-in-data", M.wrap_v21, R_LAYOUT, entry=0x400000 + 0x5010)
        bad("v21-code-not-section-start", M.wrap_v21, R_LAYOUT, code_va=0x401010)
        bad("v21-code-size-odd", M.wrap_v21, R_LAYOUT, code_size=0x3008)
        bad("v21-code-size-big", M.wrap_v21, R_LAYOUT, code_size=0x3010)
        bad("v21-code-size-small", M.wrap_v21, R_LAYOUT, code_size=0)
        bad("v21-drmp-too-big", M.wrap_v21, R_LAYOUT, declared_drmp_size=(16 << 20) + 8)
        bad("v21-drmp-too-small", M.wrap_v21, R_LAYOUT, declared_drmp_size=1016)
        bad("v21-drmp-unaligned", M.wrap_v21, R_LAYOUT, declared_drmp_size=0x4FC)
        bad("v21-drmp-past-file", M.wrap_v21, R_LAYOUT, declared_drmp_size=0x100000)
        bad("v20-header-size", lambda g: M.wrap_v2(g, "2.0", dwords=100), R_LAYOUT, variant=V20)
        bad("v20-no-oep", lambda g: M.wrap_v2(g, "2.0"), R_LAYOUT, variant=V20)
        bad("v20-oep-in-bind", M.wrap_v20, R_LAYOUT, variant=V20, bind_entry=True)
        bad("v20-oep-outside", M.wrap_v20, R_LAYOUT, variant=V20, entry=0x10)
        bad("v20-code-size-big", M.wrap_v20, R_LAYOUT, variant=V20, code_size=0x3004)
        bad("v20-code-size-zero", M.wrap_v20, R_LAYOUT, variant=V20, code_size=0)
        # A TLS callback that still starts .bind after the entry point is restored.
        for name, wrap in (("v21-tls", M.wrap_v21), ("v20-tls", M.wrap_v20)):
            with self.subTest(case=name):
                game = M.make_game(arch=32, tls=True)
                wrap(game)
                struct.pack_into("<I", game.section(".rdata").data, game.tls_callbacks_offset, game.va(game.section(".bind").rva + 0x10))
                info = self.run_harness("detect", self.write(f"{name}.exe", game.build()))
                self.assertEqual((info["unwrap_supported"], info["reason"]), (0, R_LAYOUT))
        self.assertEqual(self.run_harness("detect", self.write("v20-dw.exe", self.v2_game(lambda g: M.wrap_v2(g, "2.0", dwords=100))[1]))["app_id"], 0)

    def test_2x_licence_and_verification(self):
        _, wrapped, _, _ = self.v2_game(M.wrap_v21, appid=4000)
        source = self.write("lic21.exe", wrapped)
        out = self.dir / "lic21.out.exe"
        for result in (self.unwrap(source, out, 4001, 1), self.unwrap(source, out, 4000, 0), self.run_harness("nolicence", source, out)):
            self.assertEqual((result["rc"], result["events"][-1]), (2, [S_LICENCE, 0]))
            self.assertFalse(out.exists())
        self.assertEqual(self.unwrap(source, out, 7, 1, owned=(4000,))["rc"], 0)
        _, wrapped, _, _ = self.v2_game(M.wrap_v20, appid=4002)
        self.assertEqual(self.unwrap(self.write("lic20.exe", wrapped), self.dir / "lic20.out.exe", 4003, 1)["rc"], 2)
        # Wrong AES key: high-entropy "code", nothing published, the previous copy stays.
        _, wrapped, _, _ = self.v2_game(M.wrap_v21, corrupt_key=True)
        out = self.dir / "bad21.out.exe"
        out.write_bytes(b"previous good copy")
        result = self.unwrap(self.write("bad21.exe", wrapped), out, 208670)
        self.assertEqual((result["rc"], result["verify_failure"], result["events"][-1]), (4, 3, [S_VERIFY_FAILED, 3]))
        self.assertGreater(result["entropy"], 7200)
        self.assertEqual(out.read_bytes(), b"previous good copy")
        self.assertFalse(Path(str(out) + ".tmp").exists())
        self.assertEqual(result["memory_current"], 0)
        # Random (encrypted-looking) code that the header says is not encoded.
        game = M.make_game(arch=32)
        text = game.section(".text")
        text.data[:] = random.Random(6).randbytes(len(text.data))
        M.wrap_v20(game, flags=0)
        result = self.unwrap(self.write("rand20.exe", game.build()), self.dir / "rand20.out.exe", 2000)
        self.assertEqual((result["rc"], result["verify_failure"]), (4, 3))

    @unittest.skipUnless(os.environ.get("STEAMSTUB_REAL_PE"), "STEAMSTUB_REAL_PE (path to a real SteamStub executable) not set")
    def test_real_executable_from_environment(self):
        """Optional: a real wrapped game, e.g. Batman: Arkham Origins (2.1, app 209000) or Beyond: Two Souls (3.1 x64,
        app 960990). STEAMSTUB_REAL_APPID: its app id (default 209000); STEAMSTUB_REAL_VARIANT (optional): "2.1", "3.1"...
        The file is only read; the copy goes to a temporary dir."""
        source = Path(os.environ["STEAMSTUB_REAL_PE"])
        appid = int(os.environ.get("STEAMSTUB_REAL_APPID", "209000"))
        before = hashlib.sha256(source.read_bytes()).hexdigest()
        info = self.run_harness("detect", source)
        self.assertEqual((info["rc"], info["unwrap_supported"], info["reason"], info["via_tls"]), (0, 1, R_NONE, 0), info)
        self.assertIn(info["variant"], (V10, V20, V21, V30, V31))
        if os.environ.get("STEAMSTUB_REAL_VARIANT"):
            self.assertEqual(info["name"], os.environ["STEAMSTUB_REAL_VARIANT"])
        if info["variant"] != V10:
            self.assertEqual(info["app_id"], appid)
        out = self.dir / "Real.ps5steam.exe"
        result = self.unwrap(source, out, appid)
        self.assertEqual((result["rc"], result["verify_failure"], result["memory_current"]), (0, 0, 0), result)
        self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), before)
        original, copy = source.read_bytes(), out.read_bytes()
        self.assertEqual(len(copy), len(original))
        entry, checksum, offset = entry_and_checksum(copy)
        self.assertEqual((entry, result["entry_rva"]), (info["oep_rva"], info["oep_rva"]))
        self.assertEqual(checksum, 0 if info["variant"] in (V20, V21) else M.pe_checksum(copy, offset))  # 2.x clears it
        # The OEP lies in a code section (not .bind) and the copy no longer starts the stub.
        pe = struct.unpack_from("<I", copy, 0x3C)[0]
        count, optional = struct.unpack_from("<H", copy, pe + 6)[0], struct.unpack_from("<H", copy, pe + 20)[0]
        holder = None
        for i in range(count):
            name, vsize, va, raw_size, raw = struct.unpack_from("<8sIIII", copy, pe + 24 + optional + 40 * i)
            chars = struct.unpack_from("<I", copy, pe + 24 + optional + 40 * i + 36)[0]
            if va <= entry < va + max(vsize, raw_size):
                holder = (name.rstrip(b"\0"), chars)
        self.assertIsNotNone(holder)
        self.assertNotEqual(holder[0], b".bind")
        self.assertTrue(holder[1] & 0x20000020)
        again = self.run_harness("detect", out)
        self.assertEqual((again["variant"], again["has_bind"]), (0, 1))
        # Entropy of the code section holding the OEP: below the limit, and lower than before when it was encrypted.
        def entropy(data):
            counts = [0] * 256
            for value in range(256):
                counts[value] = data.count(bytes([value]))
            return -sum(c / len(data) * math.log2(c / len(data)) for c in counts if c)
        va, raw, raw_size = next(v for v in sections(copy).values() if v[0] <= entry < v[0] + v[2])
        before_bits, after_bits = entropy(original[raw:raw + raw_size]), entropy(copy[raw:raw + raw_size])
        self.assertLess(after_bits, 7.2)
        self.assertLess(result["entropy"], 7200)
        oep_bytes = copy[raw + entry - va:raw + entry - va + 16]
        self.assertGreater(len(set(oep_bytes)), 4, oep_bytes.hex())   # code under the OEP, not padding
        header_end = 4096
        if info["encrypted"]:   # clearly lower entropy; outside the code section only the PE header changed
            self.assertLess(after_bits, before_bits - 0.5)
            code = next(v for v in sections(copy).values() if v[0] == info["code_rva"])
            self.assertEqual(copy[header_end:code[1]], original[header_end:code[1]])
            self.assertEqual(copy[code[1] + code[2]:], original[code[1] + code[2]:])
        else:   # only the entry point and the checksum change
            self.assertEqual(after_bits, before_bits)
            changed = {i for i in range(0, 4096) if copy[i] != original[i]}
            self.assertTrue(changed <= set(range(offset, offset + 4)) | set(range(offset - 48, offset - 44)), changed)
            self.assertEqual(copy[4096:], original[4096:])
        print(f"\nreal {info['name']} x{info['arch']}: oep_rva=0x{entry:x} [{oep_bytes.hex()}] section={holder[0].decode()} "
              f"entropy {before_bits:.3f} -> {after_bits:.3f} size={len(copy)} encrypted={info['encrypted']} "
              f"code_size={info['code_size']} flags=0x{info['flags']:x}", file=sys.stderr)

    def test_x64_files_never_match_x86_only_variants_and_unknown_is_reported(self):
        game = M.make_game(arch=64)
        M.wrap_v2(game, "2.0")
        info = self.run_harness("detect", self.write("x64v2.exe", game.build()))
        self.assertEqual((info["variant"], info["reason"]), (UNKNOWN, R_UNKNOWN))
        game = M.make_game(arch=32)
        M.wrap_unknown(game)
        path = self.write("unknown.exe", game.build())
        info = self.run_harness("detect", path)
        self.assertEqual((info["variant"], info["reason"], info["text"]), (UNKNOWN, R_UNKNOWN, "niewspierane: SteamStub (nieznany wariant, x86)"))
        self.assertEqual(self.unwrap(path, self.dir / "o.exe")["rc"], 3)

    def test_unknown_flags_and_inconsistent_headers_are_unsupported(self):
        for kw, reason in (({"flags": 0x1}, R_FLAGS), ({"flags": 0x80}, R_FLAGS)):
            _, wrapped, _ = self.protected(**kw)
            info = self.run_harness("detect", self.write("f.exe", wrapped))
            self.assertEqual((info["unwrap_supported"], info["reason"]), (0, reason))
        # OEP pointing into .bind, outside the image, or a code size that does not fit the section.
        for patch in ("oep_bind", "oep_far", "size_odd", "size_big", "size_wrap", "code_rva"):
            with self.subTest(patch=patch):
                game = M.make_game()
                original_entry = game.entry
                meta = M.wrap_v3(game, "3.1")
                bind = game.section(".bind")
                header = bytearray(self.decode_chain(bytes(bind.data[0x10:0x10 + 0xF0])))
                if patch == "oep_bind":
                    struct.pack_into("<Q", header, 0x20, bind.rva + 4)
                elif patch == "oep_far":
                    struct.pack_into("<Q", header, 0x20, 0x7FFFFFFF)
                elif patch == "size_odd":
                    struct.pack_into("<Q", header, 0x50, meta["code_size"] - 8)
                elif patch == "size_big":
                    struct.pack_into("<Q", header, 0x50, meta["code_size"] + 0x1000)
                elif patch == "size_wrap":  # u64 size + 16 must not wrap around to a "fitting" value
                    struct.pack_into("<Q", header, 0x50, 0xFFFFFFFFFFFFFFF0)
                else:
                    struct.pack_into("<Q", header, 0x48, game.section(".rdata").rva + 0x10)
                bind.data[0x10:0x10 + 0xF0] = M.xor_chain_encode(bytes(header))
                self.assertNotEqual(original_entry, game.entry)
                info = self.run_harness("detect", self.write("p.exe", game.build()))
                self.assertEqual((info["variant"], info["unwrap_supported"], info["reason"]), (V31, 0, R_LAYOUT))

    def test_read_errors_during_detection_are_reported_not_hidden(self):
        samples = [self.protected(64, "3.1")[1], self.protected(32, "3.0", header_size=0xD0)[1]]
        for arch, wrap in ((32, M.wrap_v1), (32, M.wrap_v20), (32, M.wrap_v21)):
            game = M.make_game(arch=arch)
            wrap(game)
            samples.append(game.build())
        for i, data in enumerate(samples):
            with self.subTest(sample=i):
                path = self.write(f"io{i}.exe", data)
                self.assertNotEqual(self.run_harness("detect", path)["variant"], 0)
                self.assertEqual(self.run_harness("ioerror", path), {"rc": -1, "errno": errno.EBADF, "variant": 0})
        # A plain PE without .bind performs no further reads: still "no stub".
        plain = self.write("plain_io.exe", M.make_game().build())
        self.assertEqual(self.run_harness("ioerror", plain), {"rc": 0, "errno": 0, "variant": 0})

    @staticmethod
    def decode_chain(raw):
        words = struct.unpack("<%dI" % (len(raw) // 4), raw)
        out, previous = [], 0
        for word in words:
            out.append(word ^ previous)
            previous = word
        return struct.pack("<%dI" % len(out), *out)

    # Removal ----------------------------------------------------------------------------------------------------
    def test_round_trip_3x_whole_section_size_convention(self):
        """Header code size == SizeOfRawData (Playden's convention, Beyond: Two Souls): stolen block + the first
        size-16 section bytes decrypt to the whole section."""
        cases = [(64, "3.1", None, 0x3000), (32, "3.1", None, 0x2200), (64, "3.1", None, 0x180000), (32, "3.0", 0xD0, 0x1800),
                 (64, "3.0", 0xB0, 0x2000)]
        for arch, variant, size, code in cases:
            with self.subTest(arch=arch, variant=variant, size=size, code=code):
                original, wrapped, meta = self.protected(arch, variant, appid=960990, header_size=size, code_size=code, seed=code + 1,
                                                         whole_section=True)
                source = self.write("whole.exe", wrapped)
                info = self.run_harness("detect", source)
                text = sections(wrapped)[".text"]
                self.assertEqual(meta["code_size"], text[2])
                self.assertEqual((info["variant"], info["unwrap_supported"], info["code_size"]), (V31 if variant == "3.1" else V30, 1, text[2] - 16))
                out = self.dir / "whole.ps5steam.exe"
                result = self.unwrap(source, out, appid=960990)
                self.assertEqual(result["rc"], 0, result)
                self.assert_round_trip(original, wrapped, result, out, meta)
        # Wrong key in this convention: still caught by the entropy check.
        _, wrapped, _ = self.protected(64, "3.1", whole_section=True, corrupt_key=True)
        result = self.unwrap(self.write("whole_bad.exe", wrapped), self.dir / "whole_bad.out.exe")
        self.assertEqual((result["rc"], result["verify_failure"]), (4, 3))
        # Sizes between the two conventions (raw-16 < size < raw) stay refused.
        game = M.make_game()
        M.wrap_v3(game, "3.1", whole_section=True)
        bind = game.section(".bind")
        header = bytearray(self.decode_chain(bytes(bind.data[0x10:0x10 + 0xF0])))
        struct.pack_into("<Q", header, 0x50, game.section(".text").raw_size - 8)
        bind.data[0x10:0x10 + 0xF0] = M.xor_chain_encode(bytes(header))
        info = self.run_harness("detect", self.write("between.exe", game.build()))
        self.assertEqual((info["unwrap_supported"], info["reason"]), (0, R_LAYOUT))

    def test_round_trip_3x_all_architectures_and_header_sizes(self):
        cases = [(64, "3.1", None, False, 0x3000), (32, "3.1", None, True, 0x2200), (32, "3.0", 0xD0, True, 0x1800),
                 (64, "3.0", 0xB0, False, 0x2000), (64, "3.1", None, False, 0x300000)]
        for arch, variant, size, as_va, code in cases:
            with self.subTest(arch=arch, variant=variant, size=size, code=code):
                original, wrapped, meta = self.protected(arch, variant, appid=730, header_size=size, oep_as_va=as_va, code_size=code,
                                                         seed=code)
                source = self.write("game.exe", wrapped)
                before = hashlib.sha256(wrapped).hexdigest()
                out = self.dir / "game.ps5steam.exe"
                result = self.unwrap(source, out, appid=730)
                self.assertEqual(result["rc"], 0, result)
                self.assert_round_trip(original, wrapped, result, out, meta)
                self.assertEqual(hashlib.sha256(source.read_bytes()).hexdigest(), before)
                again = self.run_harness("detect", out)
                self.assertEqual((again["variant"], again["has_bind"]), (0, 1))
                stages = [e[0] for e in result["events"]]
                self.assertEqual(stages, [S_DETECT, S_COPY, S_DECRYPTED, S_VERIFIED, S_PUBLISHED])

    def test_unencrypted_3x_and_1_0_only_restore_the_entry_point(self):
        original, wrapped, meta = self.protected(64, "3.1", flags=0x4 | 0x20)
        out = self.dir / "a.exe"
        result = self.unwrap(self.write("a_src.exe", wrapped), out)
        self.assertEqual((result["rc"], result["encrypted"]), (0, 0))
        self.assert_round_trip(original, wrapped, result, out, meta, encrypted=False)
        game = M.make_game(arch=32)
        original = game.build()
        meta = M.wrap_v1(game)
        wrapped = game.build()
        source = self.write("v1.exe", wrapped)
        info = self.run_harness("detect", source)
        self.assertEqual((info["variant"], info["oep_rva"], info["app_id"], info["unwrap_supported"], info["header_size"]),
                         (V10, meta["oep"], 0, 1, 0x6B * 4))
        out = self.dir / "v1.out.exe"
        result = self.unwrap(source, out, appid=99)
        self.assertEqual(result["rc"], 0, result)
        self.assert_round_trip(original, wrapped, result, out, meta, encrypted=False)
        game = M.make_game(arch=32)
        M.wrap_v1(game, oep_override=0x10)
        info = self.run_harness("detect", self.write("v1bad.exe", game.build()))
        self.assertEqual((info["variant"], info["unwrap_supported"], info["reason"]), (V10, 0, R_LAYOUT))

    def test_licence_is_required_and_bound_to_the_stub_app_id(self):
        _, wrapped, _ = self.protected(appid=4000)
        source = self.write("lic.exe", wrapped)
        out = self.dir / "lic.out.exe"
        refused = [self.run_harness("nolicence", source, out), self.unwrap(source, out, 4000, 0), self.unwrap(source, out, 4001, 1),
                   self.unwrap(source, out, 0, 1, owned=(4000,)), self.unwrap(source, out, 4001, 2)]
        for result in refused:
            self.assertEqual((result["rc"], result["events"][-1]), (2, [S_LICENCE, 0]))
            self.assertFalse(out.exists())
            self.assertEqual(result["memory_current"], 0)
        self.assertEqual(self.unwrap(source, out, 4001, 1, owned=(7, 4000))["rc"], 0)
        self.assertEqual([int(self.run_harness("licence", *a)) for a in
                          [(5, 5, 1), (6, 5, 1), (6, 5, 1, 6), (0, 5, 1), (0, 0, 1), (5, 5, 0), (0, 5, 3)]], [1, 0, 1, 1, 0, 0, 0])
        self.assertEqual(self.run_harness("licence_overflow"), 0)

    def test_wrong_key_or_encrypted_looking_code_fails_verification_and_publishes_nothing(self):
        _, wrapped, _ = self.protected(corrupt_key=True)
        source = self.write("bad.exe", wrapped)
        out = self.dir / "bad.out.exe"
        out.write_bytes(b"previous good copy")
        result = self.unwrap(source, out)
        self.assertEqual((result["rc"], result["verify_failure"]), (4, 3))
        self.assertGreater(result["entropy"], 7200)
        self.assertEqual(out.read_bytes(), b"previous good copy")
        self.assertFalse(Path(str(out) + ".tmp").exists())
        self.assertEqual(result["memory_current"], 0)
        self.assertEqual(result["events"][-1], [S_VERIFY_FAILED, 3])
        game = M.make_game(arch=32)
        text = game.section(".text")
        text.data[:] = random.Random(5).randbytes(len(text.data))
        M.wrap_v1(game)
        result = self.unwrap(self.write("rand.exe", game.build()), self.dir / "rand.out.exe")
        self.assertEqual((result["rc"], result["verify_failure"]), (4, 3))

    def test_write_failures_leave_no_partial_output(self):
        _, wrapped, _ = self.protected(code_size=0x200000, seed=9)
        source = self.write("f.exe", wrapped)
        out = self.dir / "f.out.exe"
        out.write_bytes(b"old")
        for index in range(40):
            with self.subTest(index=index):
                result = self.run_harness("fault", source, out, 480, 1, index)
                if result["rc"] == 0:
                    break
                self.assertEqual((result["rc"], result["errno"], result["events"][-1]), (-1, errno.EIO, [S_IO, errno.EIO]))
                self.assertEqual(out.read_bytes(), b"old")
                self.assertFalse(Path(str(out) + ".tmp").exists())
                self.assertEqual(result["memory_current"], 0)
        else:
            self.fail("fault index never exceeded the number of writes")
        self.assertGreater(index, 6)  # copy (3 blocks) + decrypt (3 blocks) + entry + checksum

    def test_crash_mid_copy_then_restart_produces_identical_output(self):
        original, wrapped, meta = self.protected(code_size=0x180000, seed=11)
        source = self.write("c.exe", wrapped)
        reference = self.dir / "ref.exe"
        self.assertEqual(self.unwrap(source, reference)["rc"], 0)
        out = self.dir / "c.out.exe"
        for index in (0, 1, 2):
            self.run_harness("crash", source, out, 480, 1, index, expect=42)
            self.assertFalse(out.exists())
            self.assertTrue(Path(str(out) + ".tmp").exists())
        result = self.unwrap(source, out)
        self.assertEqual(result["rc"], 0)
        self.assertFalse(Path(str(out) + ".tmp").exists())
        self.assertEqual(out.read_bytes(), reference.read_bytes())
        self.assert_round_trip(original, wrapped, result, out, meta)

    def test_concurrent_unwraps_of_one_game_never_publish_a_partial_copy(self):
        # Several worker threads unwrap the same file to the same destination (shared "<dest>.tmp").
        # Before the per-process lock most calls failed and a successful call could return while the
        # published copy was still another run's partly written temporary file.
        _, wrapped, _ = self.protected(code_size=0x40000, seed=4)
        source = self.write("conc.exe", wrapped)
        reference = self.dir / "conc.ref.exe"
        self.assertEqual(self.unwrap(source, reference)["rc"], 0)
        out = self.dir / "conc.ps5steam.exe"
        result = self.run_harness("concurrent", source, out, reference, 4, 5, 480)
        self.assertEqual(result, {"ok": 20, "failed": 0, "torn": 0, "final_same": 1, "tmp_left": 0, "memory_current": 0})

    def test_temporary_replaced_by_another_writer_is_neither_published_nor_deleted(self):
        _, wrapped, _ = self.protected(code_size=0x180000, seed=12)
        source = self.write("sw.exe", wrapped)
        out = self.dir / "sw.out.exe"
        for index in (0, 2):
            with self.subTest(index=index):
                result = self.run_harness("swap", source, out, 480, 1, index)
                self.assertEqual((result["rc"], result["errno"], result["events"][-1]), (-1, errno.EBUSY, [S_IO, errno.EBUSY]))
                self.assertFalse(out.exists())
                self.assertEqual(Path(str(out) + ".tmp").read_bytes(), b"other writer")
                self.assertEqual(result["memory_current"], 0)
        # The next run removes the stale temporary file and publishes normally.
        self.assertEqual(self.unwrap(source, out)["rc"], 0)
        self.assertFalse(Path(str(out) + ".tmp").exists())

    def test_destination_safety(self):
        _, wrapped, _ = self.protected()
        source = self.write("s.exe", wrapped)
        result = self.unwrap(source, source)
        self.assertEqual((result["rc"], result["errno"]), (-1, errno.EINVAL))
        tmp_source = self.write("x.exe.tmp", wrapped)
        result = self.unwrap(tmp_source, self.dir / "x.exe")
        self.assertEqual((result["rc"], result["errno"]), (-1, errno.EINVAL))
        self.assertEqual(tmp_source.read_bytes(), wrapped)
        hard = self.dir / "hard.exe"
        os.link(source, hard)
        self.assertEqual(self.unwrap(source, hard)["errno"], errno.EINVAL)
        self.assertEqual(self.unwrap(source, self.dir / "missing" / "o.exe")["errno"], errno.ENOENT)
        target = self.dir / "elsewhere.bin"
        target.write_bytes(b"keep")
        link = self.dir / "link.exe"
        link.symlink_to(target)
        self.assertEqual(self.unwrap(source, link)["rc"], 0)
        self.assertFalse(link.is_symlink())
        self.assertEqual(target.read_bytes(), b"keep")
        source_link = self.dir / "srclink.exe"
        source_link.symlink_to(source)
        self.assertEqual(self.unwrap(source_link, self.dir / "y.exe")["errno"], errno.ELOOP)
        self.assertEqual(self.run_harness("nulls"), [-1, -1, -1, -1, -1])

    def test_unwrapped_copy_name(self):
        self.assertEqual(self.run_harness("path", "dir/Game.exe", "Game.EXE", "noext", "dir/.exe", "a/" + "x" * 80 + ".exe", ""),
                         [[0, "dir/Game.ps5steam.exe"], [0, "Game.ps5steam.exe"], [0, "noext.ps5steam.exe"], [-1, ""], [-1, ""], [-1, ""]])

    def test_variant_names(self):
        self.assertEqual(self.run_harness("names"), ["?", "", "1.0", "2.0", "2.1", "3.0", "3.1", "?", "?"])

    def test_round_trip_unencrypted_entry_start_every_kind(self):
        for arch, variant, size in ((32, "3.1", None), (64, "3.0", 0xD0), (32, "3.0", 0xB0), (64, "3.0", 0xB0)):
            with self.subTest(arch=arch, variant=variant, size=size):
                original, wrapped, meta = self.protected(arch, variant, header_size=size, flags=0x4 | 0x40, seed=arch + (size or 1))
                out = self.dir / "plain_code.exe"
                result = self.unwrap(self.write("plain_code_src.exe", wrapped), out)
                self.assertEqual((result["rc"], result["encrypted"], result["tls_callback_rva"]), (0, 0, 0), result)
                self.assert_round_trip(original, wrapped, result, out, meta, encrypted=False)

    def test_oep_readable_as_va_and_as_rva_is_flagged_and_rva_wins(self):
        # x86 image based at 0x10000 with 0x12000 bytes of code; the header stores the OEP as an RVA (0x11010), which is also a
        # code VA (RVA 0x1010) — as Car Mechanic Simulator 2015 (SteamStub 3.1 x86, OEP field 0x4A5E23, base 0x400000):
        # the RVA reading is the program's start (Steamless writes the field to AddressOfEntryPoint unchanged).
        game = M.make_game(arch=32, code_size=0x12000, seed=3)
        game.image_base = 0x10000
        game.entry = 0x11010
        original = game.build()
        meta = M.wrap_v3(game, "3.1")
        wrapped = game.build()
        source = self.write("amb.exe", wrapped)
        info = self.run_harness("detect", source)
        self.assertEqual((info["oep_ambiguous"], info["oep_rva"], info["unwrap_supported"]), (1, meta["oep"], 1))
        out = self.dir / "amb.out.exe"
        result = self.unwrap(source, out)
        self.assertEqual(result["rc"], 0, result)
        self.assert_round_trip(original, wrapped, result, out, meta)
        _, wrapped, _ = self.protected(32, "3.1", oep_as_va=True)
        self.assertEqual(self.run_harness("detect", self.write("plain_va.exe", wrapped))["oep_ambiguous"], 0)

    def samples(self):
        """One wrapped file per variant kind (entry and TLS starts, 1.0, 2.0, 2.1 with and without AES), app id 480."""
        out = {}
        out["3.1-x64"] = self.protected(64, "3.1", appid=480)[1]
        out["3.0-x86-D0"] = self.protected(32, "3.0", header_size=0xD0, appid=480)[1]
        out["3.1-x86-tls"] = self.tls_protected(32, "3.1", extra=(0x80,))[1]
        out["3.0-x64-B0-tls"] = self.tls_protected(64, "3.0", header_size=0xB0)[1]
        for name, wrap in (("1.0", M.wrap_v1), ("2.0", lambda g: M.wrap_v20(g, appid=480)), ("2.1", lambda g: M.wrap_v21(g, appid=480)),
                           ("2.1-plain", lambda g: M.wrap_v21(g, appid=480, flags=0x26))):
            game = M.make_game(arch=32, tls=True)
            wrap(game)
            out[name] = game.build()
        return out

    def test_every_truncation_is_rejected_without_output(self):
        for name, data in self.samples().items():
            with self.subTest(sample=name):
                work = Path(tempfile.mkdtemp(dir=self.dir))
                source = self.write(f"trunc_{name}.exe", data)
                result = self.run_harness("truncate", source, work, 61, 480, 0)
                self.assertEqual(result["violations"], 0, result)
                self.assertGreater(result["runs"], len(data) // 61)
                # Only the complete file may produce a copy; every truncation fails before publishing.
                self.assertEqual(result["rc"][1], 1, result)
                self.assertEqual(result["published_clean"], result["rc"][1])
                self.assertEqual(result["rc"][0] + result["rc"][1] + result["rc"][4], result["runs"], result)
                self.assertEqual(sorted(p.name for p in work.iterdir()), ["t.exe", "t.out.exe"])

    def test_truncated_but_consistent_files_never_publish_a_broken_copy(self):
        """The section table is cut to the truncated size: headers, stub and code become unbacked step by step."""
        for name, data in self.samples().items():
            with self.subTest(sample=name):
                work = Path(tempfile.mkdtemp(dir=self.dir))
                result = self.run_harness("truncate", self.write(f"fit_{name}.exe", data), work, 29, 480, 1)
                self.assertEqual(result["violations"], 0, result)
                self.assertEqual(result["published_clean"], result["rc"][1])
                self.assertGreater(result["detect_stubs"], 1, result)  # truncated files still reach stub detection
                self.assertGreater(result["rc"][0], 0, result)        # and many are rejected as malformed
                self.assertGreater(result["rc"][1], 0, result)    # cut only inside the unused .bind tail
                self.assertGreater(result["rc"][4], 0, result)    # cut inside the stub header/.bind start

    def test_random_damage_never_publishes_a_copy_that_still_starts_the_stub(self):
        for i, (name, data) in enumerate(self.samples().items()):
            with self.subTest(sample=name):
                work = Path(tempfile.mkdtemp(dir=self.dir))
                result = self.run_harness("fuzz_unwrap", self.write(f"dmg_{name}.exe", data), work, 300, 1000 + i, 480)
                self.assertEqual(result["runs"], 300)
                self.assertEqual(result["violations"], 0, result)
                self.assertEqual(result["published_clean"], result["rc"][1])
                self.assertGreater(result["rc"][1], 0, result)  # damage outside critical bytes still unwraps
                self.assertGreater(sum(result["rc"][2:]) + result["rc"][0], 0, result)

    def test_reason_texts(self):
        self.assertEqual(self.run_harness("reasons"), ["", "", "nierozpoznany układ nagłówka tego wariantu",
                                                       "start z TLS bez jednoznacznego oryginalnego wywołania", "nieznane flagi nagłówka",
                                                       "nierozpoznany wariant nakładki", "nagłówek niezgodny z plikiem", ""])

    def test_fuzzed_stub_headers_never_crash(self):
        builders = []
        _, wrapped, _ = self.protected(64, "3.1")
        builders.append(wrapped)
        _, wrapped, _ = self.protected(32, "3.0", header_size=0xD0)
        builders.append(wrapped)
        game = M.make_game(arch=32)
        M.wrap_v1(game)
        builders.append(game.build())
        for wrap in (M.wrap_v20, M.wrap_v21, lambda g: M.wrap_v21(g, flags=0x26)):
            game = M.make_game(arch=32)
            wrap(game)
            builders.append(game.build())
        builders.append(self.tls_protected(64, "3.1", extra=(0x80,))[1])
        for i, data in enumerate(builders):
            with self.subTest(sample=i):
                result = self.run_harness("fuzz", self.write(f"fz{i}.exe", data), 2500, 77 + i)
                self.assertEqual(result["iterations"], 2500)
                self.assertGreater(result["stubs"], 100)


if __name__ == "__main__":
    unittest.main()
