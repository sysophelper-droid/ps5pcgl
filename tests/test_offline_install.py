"""USB synthetic installers, C decoder and staged local import under ASan/UBSan."""
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest

from tests.make_test_inno import make_installer

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import network_deps  # noqa: E402

SOURCES = ("inno_setup.c", "offline_install.c", "steam_lzma.c", "steam_inflate.c", "memory_budget.c",
           "storage_targets.c", "steam_wire.c", "i18n.c", "i18n_plural.c", "local_games.c", "local_batch.c",
           "pe_image.c", "private_store.c", "app_paths.c", "settings_platform.c")
OK, FORMAT, VERSION, CHECKSUM, PATH, LIMIT, ENCRYPTED, BZIP2, IO, MEMORY, CANCELLED, SPACE, EXISTS = range(13)


class OfflineInstallerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.build.cleanup)
        source, archive = network_deps.build(host=True)
        cls.harness = Path(cls.build.name) / "offline"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-pthread",
                        "-I", "src", "-I", str(source / "include"), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        "tests/offline_install_harness.c", *(f"src/{name}" for name in SOURCES), str(archive),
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
