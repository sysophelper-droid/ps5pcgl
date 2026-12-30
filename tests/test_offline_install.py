"""USB synthetic installers, C decoder and staged local import under ASan/UBSan."""
import hashlib
import io
import os
from pathlib import Path
import random
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib
import stat
import struct
import zipfile

from tests.make_test_inno import make_installer
from tests.make_test_pe import make_game

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import network_deps  # noqa: E402

SOURCES = ("inno_setup.c", "offline_install.c", "game_zip.c", "release_fetch.c", "runtime_prospero.c",
           "steam_transport.c", "net_platform.c", "tls_platform.c", "steam_lzma.c", "steam_inflate.c", "memory_budget.c",
           "storage_targets.c", "steam_wire.c", "i18n.c", "i18n_plural.c", "local_games.c", "local_batch.c",
           "pe_image.c", "private_store.c", "app_paths.c", "settings_platform.c")
OK, FORMAT, VERSION, CHECKSUM, PATH, LIMIT, ENCRYPTED, BZIP2, IO, MEMORY, CANCELLED, SPACE, EXISTS = range(13)
ZIP_INVALID, ZIP_SPLIT, ZIP_METHOD, ZIP_PATH, ZIP_LIMIT, ZIP_CRC = range(13, 19)


class OfflineInstallerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.build.cleanup)
        source, archive = network_deps.build(host=True)
        cls.harness = Path(cls.build.name) / "offline"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-pthread",
                        "-include", "tests/tracked_at.h", "-I", "src", "-I", str(source / "include"), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        "tests/tracked_at.c", "tests/offline_install_harness.c", *(f"src/{name}" for name in SOURCES), str(archive),
                        "-o", str(cls.harness)], cwd=ROOT, check=True)

    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name).resolve()
        self.data = self.root / "data"
        self.data.mkdir()
        self.mnt = self.root / "mnt"
        self.source = self.mnt / "usb0" / "gameinstall"
        self.source.mkdir(parents=True)
        self.games = self.data / "ps5pcgamelauncher" / "games"

    def run_job(self, source, mode="normal"):
        r = subprocess.run([self.harness, self.data, self.mnt, mode, source], capture_output=True, text=True, timeout=30,
                           env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0", "UBSAN_OPTIONS": "halt_on_error=1"})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("runtime error", r.stderr)
        self.assertIn("memory 0", r.stdout)
        return tuple(map(int, next(line for line in r.stdout.splitlines() if line.startswith("result ")).split()[1:])), r.stdout

    @staticmethod
    def galaxy(path, parts):
        entries = []
        file_hash = hashlib.md5(b"".join(parts)).hexdigest()
        for i, body in enumerate(parts):
            packed = zlib.compress(body)
            digest = hashlib.md5(body).hexdigest()
            options = {"after": f"after_install('{digest}', {len(packed)}, {len(body)})"}
            if not i:
                options["before"] = f"before_install('{file_hash}', '{path}', {len(parts)})"
            entries.append(("{tmp}/ab/cd/" + digest, packed, options))
        return entries

    def test_galaxy_chunks_and_shared_app_destination(self):
        parts = [random.Random(42).randbytes(180000), b"xyz" * 80000]
        files = self.galaxy(r"bin\Game.exe", parts) + self.galaxy("extra.zip", [b"old"])
        shared = self.galaxy("shared.dat", [parts[0]])[0]
        shared[2]["reuse"] = 0
        files += [shared, (r"{app}\extra.zip", b"new"), (r"{tmp}\helper.exe", b"helper",
                                                 {"before": "before_install_dependency('ignored')"})]
        f = make_installer(self.source / "setup_example.exe", files, version=(5, 6, 2), codec=0, separate=True)
        size = len(b"".join(parts)) + len(parts[0]) + 3
        result, output = self.run_job(f.name)
        self.assertEqual(result, (OK, 2, size, size, size), output)
        self.assertIn(f"sized 1 {size} 3", output)
        self.assertEqual(self.listing(f.stem), ["bin/Game.exe", "extra.zip", "shared.dat"])
        self.assertEqual((self.games / f.stem / "shared.dat").read_bytes(), parts[0])
        self.assertEqual((self.games / f.stem / "bin/Game.exe").read_bytes(), b"".join(parts))
        self.assertEqual((self.games / f.stem / "extra.zip").read_bytes(), b"new")
        self.assertIn("registered ", output)

    def test_galaxy_support_app_and_icewind_paths_use_the_final_game_directory(self):
        ini = b"; initial\r\n[Alias]\r\nHD0:=D:\\old\r\nCD1:=D:\\old\r\nCD2:=D:\\old\r\n[Options]\r\nHD0:=keep"
        files = self.galaxy("goggame-1207658891.info", [b"{}"])
        files += self.galaxy("__support/app\\IWD2.exe", [b"game"])
        files += self.galaxy("__support/app/icewind2.ini", [ini])
        files += self.galaxy("__support/app/sub/file", [b"extra"])
        files += self.galaxy("Keymap.ini", [b"primary"])
        files += self.galaxy("__support/app/Keymap.ini", [b"fallback"])
        f = make_installer(self.source / "setup_fixture.exe", files, version=(5, 6, 2), codec=0, separate=True)
        for mode, root in (("normal", self.data), ("usb", self.mnt / "usb0")):
            with self.subTest(mode=mode):
                result, output = self.run_job(f.name, mode)
                self.assertEqual(result[0], OK, output)
                top = root / "ps5pcgamelauncher/games" / f.stem
                win = ("Z:" + str(top).replace("/", "\\")).encode()
                self.assertEqual((top / "IWD2.exe").read_bytes(), b"game")
                self.assertEqual((top / "Keymap.ini").read_bytes(), b"primary")
                self.assertEqual((top / "sub/file").read_bytes(), b"extra")
                self.assertFalse((top / "__support").exists())
                self.assertEqual((top / "icewind2.ini").read_bytes(),
                                 b"; initial\r\n[Alias]\r\nHD0:=" + win + b"\r\nCD1:=" + win + b"\\Data\\\r\nCD2:=" +
                                 win + b"\\CD2\\;G:\\CD2\\\r\n[Options]\r\nHD0:=keep")
                self.assertFalse((top / ".ps5pcgl-offline-ini").exists())

    def test_alias_update_reclaims_only_a_regular_leftover(self):
        (self.data / "goggame-1207658891.info").write_bytes(b"{}")
        (self.data / "IWD2.exe").write_bytes(b"game")
        (self.data / ".ps5pcgl-offline").write_bytes(b"PCGL-INNO\nFixture")
        ini = self.data / "icewind2.ini"
        original = b"[Alias]\nHD0:=Z:\\old\nCD1:=Z:\\old\\Data\\\nCD2:=Z:\\old\\CD2\\;G:\\CD2\\\n"
        temp = self.data / ".ps5pcgl-offline-ini"
        keep = self.data / ".ps5pcgl-offline-ini.bak"
        keep.write_bytes(b"keep")
        ini.write_bytes(original)
        temp.symlink_to(keep)
        self.assertEqual(self.run_job("/old", "moved")[0], (IO,))
        self.assertTrue(temp.is_symlink())
        self.assertEqual(ini.read_bytes(), original)
        temp.unlink()
        temp.mkdir()
        self.assertEqual(self.run_job("/old", "moved")[0], (IO,))
        self.assertEqual(ini.read_bytes(), original)
        temp.rmdir()
        temp.write_bytes(b"partial")
        self.assertEqual(self.run_job("/old", "moved")[0], (OK,))
        win = ("Z:" + str(self.data).replace("/", "\\")).encode()
        self.assertEqual(ini.read_bytes(), original.replace(b"Z:\\old", win))
        self.assertFalse(temp.exists())
        self.assertEqual(keep.read_bytes(), b"keep")

    def test_galaxy_support_depth_counts_only_destination_components(self):
        for prefix in ("__support\\app/", "", "{app}/"):
            for depth, expected in ((16, OK), (17, PATH)):
                with self.subTest(prefix=prefix, depth=depth):
                    path = "d/" * (depth - 1) + "file"
                    files = [(prefix + path, b"x")] if prefix == "{app}/" else self.galaxy(prefix + path, [b"x"])
                    f = make_installer(self.source / f"setup_depth{len(prefix)}_{depth}.exe", files,
                                       version=(5, 6, 2), codec=0, separate=True)
                    self.assertEqual(self.run_job(f.name)[0][0], expected)
                    if expected == OK:
                        self.assertEqual((self.games / f.stem / path).read_bytes(), b"x")
                    else:
                        self.assertFalse((self.games / f.stem).exists())

    def test_galaxy_support_app_rechecks_destination_after_removing_prefix(self):
        for suffix in ("../escape", ".ps5pcgl-offline", "/absolute"):
            files = self.galaxy("__support/app/" + suffix, [b"bad"])
            f = make_installer(self.source / "setup_bad.exe", files, version=(5, 6, 2), codec=0, separate=True)
            self.assertEqual(self.run_job(f.name)[0][0], PATH)
            self.assertFalse((self.games / f.stem).exists())

    def test_galaxy_rejects_bad_metadata_and_cleans_up(self):
        for case, expected in (("path", PATH), ("count", FORMAT), ("part", CHECKSUM), ("file", CHECKSUM),
                               ("script", FORMAT), ("cancel", CANCELLED), ("inno", CHECKSUM)):
            with self.subTest(case=case):
                entries = self.galaxy("../bad" if case == "path" else "game.exe", [b"body" * 20000, b"tail"])
                opts = entries[0][2]
                if case == "count":
                    entries.pop()
                if case in ("part", "file"):
                    field = "after" if case == "part" else "before"
                    opts[field] = opts[field].replace(opts[field].split("'")[1], "0" * 32)
                if case == "script":
                    opts["after"] += "; extra()"
                f = make_installer(self.source / "setup_bad.exe", entries, version=(5, 6, 2),
                                   codec=0, separate=True, bad_hash=case == "inno")
                result, output = self.run_job(f.name, "cancel" if case == "cancel" else "normal")
                self.assertEqual(result[0], expected, output)
                self.assertEqual(list(self.games.glob("*")), [])

    def test_lzma2_continues_after_uncompressed_segment(self):
        from tests.make_test_inno import lzma2
        # The zero history and alignment are unchanged after copying another 16 KiB.
        packed = lzma2(bytes(3 << 20))
        at = 7 + int.from_bytes(packed[4:6], "big") + 1
        self.assertEqual(packed[at] >> 5, 4)
        mixed = packed[:at] + bytes([2, 63, 255]) + bytes(16384) + packed[at:]
        body = bytes((3 << 20) + 16384)
        with patch("tests.make_test_inno.lzma2", return_value=mixed):
            f = make_installer(self.source / "setup_mixed.exe", [(r"{app}\Game.exe", body)], codec=4)
        result, output = self.run_job(f.name)
        self.assertEqual(result[0], OK, output)
        self.assertEqual((self.games / f.stem / "Game.exe").read_bytes(), body)

    def test_inno_55_lzma1_slices_and_local_registration(self):
        body = random.Random(42).randbytes(180000) + b"finish" * 1000
        paths = [(r"{app}\bin\game.exe", body), (r"{tmp}\vcredist.exe", b"skipped"), (r"{app}\empty", b"")]
        file = make_installer(self.source / "Game" / "setup_fixture.exe", paths, split=True)
        result, output = self.run_job(str(file.relative_to(self.source)))
        self.assertEqual(result, (OK, 1, len(body), len(body), len(body)), output)
        self.assertIn("Synthetic Game É [2.7]", output)
        self.assertIn("skipped {tmp}/vcredist.exe", output)
        self.assertRegex(output, r"registered \d+ Synthetic Game É")
        self.assertEqual((self.games / file.stem / "bin/game.exe").read_bytes(), body)
        self.assertEqual((self.games / file.stem / "empty").read_bytes(), b"")
        self.assertEqual(self.run_job(str(file.relative_to(self.source)))[0][0], EXISTS)

    def test_inno_6_lzma2_and_ansi_zlib(self):
        body = random.Random(77).randbytes(170000) + b"test" * 4000
        for version, wide, codec in [((6, 0, 0), True, 4), ((6, 3, 0), True, 4), ((6, 4, 0), True, 3), ((6, 4, 2), True, 4),
                                       ((6, 5, 0), True, 4), ((6, 5, 2), True, 4), ((6, 6, 0), True, 4),
                                       ((6, 6, 1), True, 4), ((6, 7, 0), True, 4),
                                       ((5, 5, 0), False, 1), ((5, 2, 5), False, 3)]:
            with self.subTest(version=version, codec=codec):
                name = f"setup_layout_{version[0]}_{version[1]}_{version[2]}.exe"
                make_installer(self.source / name, [(r"{app}\café.exe", body)],
                               version=version, wide=wide, codec=codec, pe_resource=wide, split=version >= (6, 5, 0))
                result, output = self.run_job(name)
                self.assertEqual(result[0], OK, output)
                self.assertEqual((self.games / Path(name).stem / "café.exe").read_bytes(), body)

    def test_bad_crc_hash_truncation_paths_limits_and_encryption(self):
        cases = [
            ("badcrc", r"{app}\Game.exe", {"bad_crc": True}, CHECKSUM),
            ("badhash", r"{app}\Game.exe", {"bad_hash": True}, CHECKSUM),
            ("truncated", r"{app}\Game.exe", {}, FORMAT),
            ("traversal", r"{app}\..\escape.exe", {}, PATH),
            ("drive", r"C:\escape.exe", {}, PATH),
            ("absolute", r"\escape.exe", {}, PATH),
            ("device", r"{app}\CON.txt", {}, PATH),
            ("huge", r"{app}\Game.exe", {"huge": True}, LIMIT),
            ("packed_short", r"{app}\Game.exe", {"ratio_limit": True}, FORMAT),
            ("encrypted", r"{app}\Game.exe", {"encrypted": True}, ENCRYPTED),
            ("chunk_encrypted", r"{app}\Game.exe", {"chunk_encrypted": True}, ENCRYPTED),
            ("bzip", r"{app}\Game.exe", {"codec": 2}, BZIP2),
        ]
        for label, path, options, expected in cases:
            with self.subTest(case=label):
                name = f"setup_{label}.exe"
                f = make_installer(self.source / name, [(path, b"content" * 70000)], **options)
                if label == "truncated":
                    f.write_bytes(f.read_bytes()[:-3])
                result, output = self.run_job(name)
                self.assertEqual(result[0], expected, output)
                self.assertEqual(list(self.games.glob("*")), [])

    def test_no_space_cancel_missing_part_and_symlinks(self):
        f = make_installer(self.source / "setup_fixture.exe", [(r"{app}\Game.exe", b"content" * 18000)], split=True)
        self.assertEqual(self.run_job(f.name, "low-space")[0][0], SPACE)
        self.assertEqual(self.run_job(f.name, "cancel")[0][0], CANCELLED)
        missing = f.with_name(f.stem + "-2.bin")
        missing.unlink()
        self.assertEqual(self.run_job(f.name)[0][0], IO)
        self.assertEqual(list(self.games.glob("*")), [])
        outside = self.root / "outside"
        outside.mkdir()
        (self.source / "setup_link.exe").symlink_to(f)
        (self.source / "linked").symlink_to(outside, target_is_directory=True)
        self.assertNotIn("setup_link", self.run_job(f.name)[1])

    # ---- review fixes (2026-12-13) ----
    def listing(self, stem):
        top = self.games / stem
        return sorted(str(p.relative_to(top)) for p in top.rglob("*") if p.is_file() and not p.name.startswith(".ps5pcgl"))

    def test_m1_duplicate_destinations_follow_inno(self):
        """Per-language copies and 32/64-bit pairs of one {app} file: the entry Inno would install wins (chosen language,
        64-bit mode, else the later entry); the others are skipped instead of failing the install."""
        en, de, fr = b"EN" * 40000, b"DE" * 40000, b"FR" * 40000
        b64, b32 = b"64" * 30000, b"32" * 30000
        files = [(r"{app}\data\lang.pak", de, {"languages": "de"}),
                 (r"{app}\Data\LANG.pak", en, {"languages": "en"}),
                 (r"{app}\data\lang.pak", fr, {"languages": "fr"}),
                 (r"{app}\bin\core.dll", b64, {"check": "Is64BitInstallMode"}),
                 (r"{app}\bin\core.dll", b32, {"check": "not Is64BitInstallMode"}),
                 (r"{app}\cfg.ini", b"first"), (r"{app}\CFG.INI", b"second"),
                 (r"{app}\Game.exe", b"game" * 5000)]
        for version, codec in [((5, 5, 7), 3), ((6, 7, 0), 4), ((5, 2, 3), 1)]:
            with self.subTest(version=version):
                name = f"setup_dups_{version[0]}{version[1]}{version[2]}.exe"
                make_installer(self.source / name, files, version=version, codec=codec, wide=version >= (5, 5, 0),
                               language_names=("de", "en", "fr"))
                result, output = self.run_job(name)
                self.assertEqual(result[0], OK, output)
                self.assertEqual(result[1], 4, output)                 # four losing entries, nothing else skipped
                top = self.games / Path(name).stem
                self.assertEqual(len(self.listing(Path(name).stem)), 4, self.listing(Path(name).stem))
                paks = [p for p in top.rglob("*") if p.name.lower() == "lang.pak"]
                self.assertEqual([p.read_bytes() for p in paks], [en])
                self.assertEqual((top / "bin" / "core.dll").read_bytes(), b64)
                cfg = [p for p in top.iterdir() if p.name.lower() == "cfg.ini"]
                self.assertEqual([p.read_bytes() for p in cfg], [b"second"])
                self.assertIn(f"sized 1 {len(en) + len(b64) + len(b'second') + 20000} 4", output)

    def test_m2_offline_key_does_not_depend_on_the_usb_slot(self):
        """A game installed onto a USB drive keeps its key when the drive comes back in another port (usb0 -> usb1)."""
        make_installer(self.source / "setup_moved.exe", [(r"{app}\Game.exe", b"game" * 9000)])
        result, output = self.run_job("setup_moved.exe", "usb")
        self.assertEqual(result[0], OK, output)
        self.assertIn("key offline-usb/setup_moved", output)
        self.assertNotIn("key offline/", output)
        (self.mnt / "usb0").rename(self.mnt / "usb1")
        _, moved = self.run_job("setup_moved.exe", "scan")
        self.assertIn("key offline-usb/setup_moved", moved)
        make_installer(self.mnt / "usb1" / "gameinstall" / "setup_inside.exe", [(r"{app}\Game.exe", b"x" * 9000)])
        (self.mnt / "usb1").rename(self.mnt / "usb0")
        result, output = self.run_job("setup_inside.exe")
        self.assertEqual(result[0], OK, output)
        self.assertIn("key offline-data/setup_inside", output)

    def test_l1_stale_staging_is_swept_before_the_next_job(self):
        stale = self.games / ".offline-0000abcd"
        (stale / "deep" / "er").mkdir(parents=True)
        (stale / "deep" / "er" / "big.bin").write_bytes(b"x" * 4096)
        other = self.games / ".offline-keep"           # not our 8-hex-digit pattern
        other.mkdir()
        outside = self.root / "outside"
        outside.mkdir()
        (outside / "precious").write_bytes(b"keep")
        (self.games / ".offline-0000beef").symlink_to(outside, target_is_directory=True)
        make_installer(self.source / "setup_sweep.exe", [(r"{app}\Game.exe", b"game" * 9000)])
        result, output = self.run_job("setup_sweep.exe")
        self.assertEqual(result[0], OK, output)
        self.assertFalse(stale.exists())
        self.assertTrue(other.is_dir())
        self.assertTrue((self.games / ".offline-0000beef").is_symlink())
        self.assertEqual((outside / "precious").read_bytes(), b"keep")
        self.assertEqual(sorted(p.name for p in self.games.iterdir()), [".offline-0000beef", ".offline-keep", "setup_sweep"])

    def test_l2_zero_filled_data_beyond_the_old_ratio(self):
        """64 MiB of zeros packs ~7000:1 with LZMA: not a bomb (the output is bounded by the declared sizes)."""
        zeros = bytes(64 << 20)
        for codec in (3, 4):
            with self.subTest(codec=codec):
                name = f"setup_zeros_{codec}.exe"
                make_installer(self.source / name, [(r"{app}\data\cache.bin", zeros), (r"{app}\Game.exe", b"g" * 5000)],
                               codec=codec, version=(6, 3, 0) if codec == 4 else (5, 5, 7))
                self.assertLess((self.source / name).stat().st_size, len(zeros) // 4096)
                result, output = self.run_job(name)
                self.assertEqual(result[0], OK, output)
                self.assertEqual((self.games / Path(name).stem / "data/cache.bin").stat().st_size, len(zeros))

    def test_l3_external_entries_are_skipped_with_a_note(self):
        make_installer(self.source / "setup_external.exe",
                       [(r"{app}\Game.exe", b"game" * 9000), (r"{app}\movies\intro.bik", b"", {"external": True})])
        result, output = self.run_job("setup_external.exe")
        self.assertEqual(result[0], OK, output)
        self.assertEqual(result[1], 1, output)
        self.assertIn("external 1", output)
        self.assertIn("skipped {app}/movies/intro.bik", output)
        self.assertFalse((self.games / "setup_external" / "movies").exists())
        listed = (self.games / "setup_external" / ".ps5pcgl-offline-skipped").read_text()
        self.assertIn("{app}/movies/intro.bik", listed)

    def test_l6_scan_reports_the_declared_size(self):
        body = b"size" * 20000
        make_installer(self.source / "setup_sized.exe", [(r"{app}\Game.exe", body), (r"{tmp}\x.exe", b"x" * 100)])
        _, output = self.run_job("setup_sized.exe", "scan")
        self.assertIn(f"installer 0 Synthetic Game É [2.7] sized 1 {len(body)} 1", output)
        bad = make_installer(self.source / "setup_badtable.exe", [(r"{app}\..\x.exe", body)])
        _, output = self.run_job(bad.name, "scan")
        self.assertIn(f"installer {PATH} Synthetic Game É [2.7] sized 0 0 0", output)

    def test_zip_discovery_mixed_methods_wrapper_and_local_program(self):
        path = self.source.parent / "gAmEs" / "My Game.ZIP"
        path.parent.mkdir()
        pe, body = make_game().build(), random.Random(30).randbytes(1300000)
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("Outer/", b"")
            z.writestr("Outer/empty/", b"", zipfile.ZIP_DEFLATED)
            z.writestr("Outer/bin/Game.exe", pe)
            with z.open("Outer/data/Łódź.bin", "w", force_zip64=True) as f:
                f.write(body)
            z.writestr("Outer/data/more.bin", body, zipfile.ZIP_DEFLATED)
        original = path.read_bytes()
        total = len(pe) + 2 * len(body)
        result, output = self.run_job("gAmEs/My Game.ZIP")
        self.assertEqual(result, (OK, 0, total, total, total), output)
        self.assertIn(f"packed {len(original)} dirs 3", output)
        self.assertIn("key offline-data/My Game", output)
        self.assertIn("program bin/Game.exe", output)
        game = self.games / "My Game"
        self.assertTrue((game / "empty").is_dir())
        self.assertEqual((game / "data/Łódź.bin").read_bytes(), body)
        self.assertEqual((game / "data/more.bin").read_bytes(), body)
        (game / "bin/Game.exe").write_bytes(b"keep")
        self.assertEqual(self.run_job("gAmEs/My Game.ZIP")[0][0], EXISTS)
        self.assertEqual((game / "bin/Game.exe").read_bytes(), b"keep")
        self.assertEqual(path.read_bytes(), original)

    def test_zip_from_the_mac_finder_leaves_its_own_files_out(self):
        """PS5 2026-12-30: "Compress" in the Finder adds a __MACOSX tree, so the outer folder stayed and the junk came along."""
        pe, body = make_game().build(), random.Random(31).randbytes(50000)
        for first in (True, False):
            path = self.source / f"Finder {int(first)}.zip"
            junk = [("__MACOSX/", b""), ("__MACOSX/._Outer", b"fork" * 40), ("__MACOSX/Outer/._Game.exe", b"fork" * 40)]
            game = [("Outer/", b""), ("Outer/.DS_Store", b"view" * 99), ("Outer/Game.exe", pe), ("Outer/data/.DS_Store", b"view"),
                    ("Outer/data/a.bin", body)]
            with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
                for name, data in junk + game if first else game + junk:
                    z.writestr(name, data)
            result, output = self.run_job(path.name)
            total = len(pe) + len(body)
            self.assertEqual(result, (OK, 0, total, total, total), output)
            folder = self.games / path.stem
            self.assertEqual({str(p.relative_to(folder)) for p in folder.rglob("*") if not p.name.startswith(".ps5pcgl")},
                             {"Game.exe", "data", "data/a.bin"})
            self.assertEqual((folder / "data/a.bin").read_bytes(), body)
        path = self.source / "Only.zip"
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("__MACOSX/._Game.exe", b"fork")
        self.assertNotEqual(self.run_job(path.name)[0][0], OK)

    def test_zip_roots_non_games_and_links(self):
        roots = [self.data, self.data / "ps5pcgamelauncher/local", self.source.parent,
                 self.source, self.source / "set", self.data / "gameinstall"]
        for i, root in enumerate(roots):
            root.mkdir(parents=True, exist_ok=True)
            with zipfile.ZipFile(root / f"Title{i}.zip", "w") as z:
                z.writestr("play.exe", make_game().build())
        for i, names in enumerate([["saves/slot.dat"], ["mods/Fix.exe"], ["PPSA99587/Game.exe"],
                                   ["drive_c/windows/wine.exe"], ["redist/tool.exe"], ["setup_game.exe"], ["install.bat"],
                                   ["ps5pcgl/runtime/template/v1/files/wine.exe"], ["Title/data/Mods/patch.exe"],
                                   ["ps5pcgl-runtime.json", "wine.exe"], ["a.bat", "b.cmd"]]):
            with zipfile.ZipFile(self.source / f"Other{i}.zip", "w") as z:
                for n in names:
                    z.writestr(n, b"data")
        (self.source / "OtherLink.zip").symlink_to(self.data / "Title0.zip")
        _, output = self.run_job("", "scan")
        self.assertNotIn("Other", output)
        self.assertEqual(output.count("installer "), len(roots), output)
        result, output = self.run_job("Title1.zip", "usb")
        self.assertEqual(result[0], OK, output)
        self.assertIn("key offline-usb/Title1", output)
        self.assertIn("program play.exe", output)

    def test_zip_slip_collisions_and_links_are_disabled(self):
        path = self.source / "Bad.zip"
        for names in [["../escape"], ["/escape"], ["C:/file"], [r"..\escape"], ["dir//file"],
                      ["dir/./file"], ["NUL.txt"], [".ps5pcgl-offline"], [".ps5steam/install.rec"],
                      ["A", "A.txt", "a/file"], ["A/", "a/"], ["dir/", "DIR/foo"],
                      ["Łódź/x", "łódź/y"], ["ABC", "abc"], ["link"]]:
            with self.subTest(names=names):
                with zipfile.ZipFile(path, "w") as z:
                    z.writestr("play.exe", b"exe")
                    for n in names:
                        if n == "link":
                            n = zipfile.ZipInfo(n)
                            n.external_attr = (stat.S_IFLNK | 0o777) << 16
                        z.writestr(n, b"" if isinstance(n, str) and n.endswith("/") else b"file")
                result, output = self.run_job(path.name)
                self.assertIn(f"installer {ZIP_PATH} Bad", output)
                self.assertEqual(result[0], ZIP_PATH, output)
                self.assertFalse(any(self.games.glob("*")))
        self.assertFalse((self.games / "escape").exists())

    def test_zip_unsupported_formats_bombs_crc_and_exact_stream(self):
        path = self.source / "Bad.zip"
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("Game.exe", b"hello world")
            z.writestr("Read.txt", b"hi")
        original = path.read_bytes()
        cd = original.index(b"PK\x01\x02")
        second = original.index(b"PK\x01\x02", cd+1)
        for offset, data, expected in [(cd+8, b"\x01", ENCRYPTED), (cd+10, b"\x0c", ZIP_METHOD),
                                       (-18, b"\x01", ZIP_SPLIT), (cd+34, b"\x01", ZIP_SPLIT),
                                       (second+42, bytes(4), ZIP_INVALID), (38, b"!", ZIP_CRC),
                                       (30, b"x", ZIP_INVALID), (18, b"\x01", ZIP_INVALID)]:
            with self.subTest(offset=offset):
                damaged = bytearray(original)
                damaged[offset:offset+len(data)] = data
                path.write_bytes(damaged)
                result, output = self.run_job(path.name)
                self.assertEqual(result[0], expected, output)
                self.assertFalse(any(self.games.glob("*")))
                self.assertEqual(path.read_bytes(), damaged)
        path.write_bytes(original.replace(b"Read.txt", b"Game.exe"))
        self.assertEqual(self.run_job(path.name)[0][0], ZIP_PATH)
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("Game.exe", bytes(2000000))
        self.assertEqual(self.run_job(path.name)[0][0], ZIP_LIMIT)
        damaged = bytearray(path.read_bytes())
        # One zero-filled file (about 1000:1) inside an ordinary game is not a bomb.
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("Game.exe", os.urandom(100000))
            z.writestr("data/padding.bin", bytes(8000000))
        self.assertEqual(self.run_job(path.name)[0][0], OK)
        self.assertEqual((self.games / "Bad/data/padding.bin").stat().st_size, 8000000)
        shutil.rmtree(self.games / "Bad")
        cd = damaged.index(b"PK\x01\x02")
        for off in (22, cd+24):
            struct.pack_into("<I", damaged, off, 64)
        path.write_bytes(damaged)
        self.assertEqual(self.run_job(path.name)[0][0], ZIP_INVALID)
        self.assertFalse(any(self.games.glob("*")))

    def test_zip_data_descriptors_and_size_mismatch(self):
        class Stream(io.BytesIO):
            def seekable(self):
                return False

            def seek(self, *args):
                raise io.UnsupportedOperation()

        for force64 in (False, True):
            stream = Stream()
            path = self.data / f"Stream{int(force64)}.zip"
            with zipfile.ZipFile(stream, "w", zipfile.ZIP_DEFLATED) as z:
                with z.open("Title.exe", "w", force_zip64=force64) as f:
                    f.write(make_game().build())
            data = bytearray(stream.getvalue())
            data[data.index(b"PK\x07\x08")+8] ^= 1
            path.write_bytes(data)
            self.assertEqual(self.run_job(path.name)[0][0], ZIP_INVALID)
            path.write_bytes(stream.getvalue())
            self.assertEqual(self.run_job(path.name)[0][0], OK)

    def test_zip64_sparse_member_and_directory_over_four_gib(self):
        path = self.data / "Big.zip"
        size = (1 << 32) + 123
        name = b"Game.exe"
        extra = struct.pack("<HHQQ", 1, 16, size, size)
        with path.open("wb") as f:
            f.write(struct.pack("<I5H3I2H", 0x04034b50, 45, 0, 0, 0, 0, 0, 0xffffffff, 0xffffffff,
                                len(name), len(extra)) + name + extra)
            f.seek(size, 1)
            cd = f.tell()
            f.write(struct.pack("<I6H3I5H2I", 0x02014b50, 45, 45, 0, 0, 0, 0, 0, 0xffffffff, 0xffffffff,
                                len(name), len(extra), 0, 0, 0, 0, 0) + name + extra)
            end = f.tell()
            f.write(struct.pack("<IQ2H2I4Q", 0x06064b50, 44, 45, 45, 0, 0, 1, 1, end-cd, cd))
            f.write(struct.pack("<IIQI", 0x07064b50, 0, end, 1))
            f.write(struct.pack("<I4H2IH", 0x06054b50, 0, 0, 1, 1, end-cd, 0xffffffff, 0))
        _, output = self.run_job(path.name, "scan")
        self.assertIn(f"sized 1 {size} 1", output)
        self.assertIn(f"packed {path.stat().st_size}", output)
        self.assertEqual(self.run_job(path.name, "low-space")[0][0], SPACE)
        # An impossible 64-bit total never wraps into the usable range.
        with path.open("r+b") as f:
            f.seek(cd+46+len(name)+4)
            f.write(struct.pack("<Q", (1 << 64)-1))
        self.assertEqual(self.run_job(path.name)[0][0], ZIP_LIMIT)

    def test_zip_cancellation_changed_source_and_recovery(self):
        path = self.source / "Title.zip"
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("Title.exe", make_game().build())
            z.writestr("data", random.Random(3).randbytes(2300000))
        original = path.read_bytes()
        for mode, expected in (("low-space", SPACE), ("replaced", IO), ("changed", IO), ("cancel", CANCELLED)):
            result, output = self.run_job(path.name, mode)
            self.assertEqual(result[0], expected, output)
            if mode == "cancel":
                self.assertTrue(0 < result[3] < result[4])
            self.assertFalse(any(self.games.glob("*")))
        cut = subprocess.run([self.harness, self.data, self.mnt, "cut", path.name], timeout=30)
        self.assertEqual(cut.returncode, 42)
        self.assertEqual(len(list(self.games.glob(".offline-*/.ps5pcgl-offline.part"))), 1)
        self.assertFalse((self.games / "Title").exists())
        keep = self.games / ".offline-0000beef"
        keep.mkdir()
        (keep / "save.dat").write_bytes(b"keep")
        stage = self.games / ".offline-0000ab12"
        stage.mkdir()
        (stage / "game.exe").write_bytes(b"partial")
        (stage / ".ps5pcgl-offline").write_bytes(b"PCGL-INNO\nTitle")
        self.assertNotIn("registered ", self.run_job("", "scan")[1])
        self.assertEqual(list(self.games.iterdir()), [keep])
        self.assertEqual(self.run_job(path.name)[0][0], OK)
        self.assertEqual((keep / "save.dat").read_bytes(), b"keep")
        self.assertFalse(stage.exists())
        self.assertEqual(path.read_bytes(), original)
