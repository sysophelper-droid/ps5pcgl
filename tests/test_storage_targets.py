"""Storage targets: exFAT/Windows naming rules, case folding, target detection,
hot-plug refresh, default target choice and real exFAT/FAT32 images (hdiutil)."""
import json
import errno
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1", "UBSAN_OPTIONS": "halt_on_error=1"}
READY, ABSENT, NOT_WRITABLE, READ_ONLY, UNSUPPORTED, IO_ERROR, FULL = range(7)
FS_UNKNOWN, FS_EXFAT, FS_FAT, FS_POSIX = range(4)
KIND_INTERNAL, KIND_USB, KIND_EXT = 1, 2, 3
EXT0, M2 = 32, 33  # STORAGE_ID_EXT(0) /mnt/ext0 extended storage, STORAGE_ID_EXT(1) /mnt/ext1 M.2
(N_OK, N_EMPTY, N_DOT, N_CHAR, N_CONTROL, N_TRAILING, N_RESERVED, N_TOO_LONG, N_UTF8,
 N_PATH_TOO_LONG, N_ABSOLUTE) = range(11)


def hx(value):
    return (value.encode() if isinstance(value, str) else value).hex()


class Harness:
    def __init__(self, exe):
        self.p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=ENV)

    def __call__(self, *args):
        self.p.stdin.write(" ".join(str(a) for a in args) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError("harness died")
        return json.loads(line)

    def close(self):
        self.p.stdin.close()
        rc = self.p.wait(timeout=10)
        self.p.stdout.close()
        if rc:
            raise RuntimeError(f"harness exit {rc}")


class Image:
    """Small disk image mounted below a directory (skips the test when hdiutil is unusable)."""

    def __init__(self, test, directory, mountpoint, fs, size="24m", readonly=False):
        self.test, self.mountpoint = test, Path(mountpoint)
        self.image = Path(directory) / f"img-{fs.replace(' ', '')}-{self.mountpoint.name}.dmg"
        self.fs, self.size, self.readonly = fs, size, readonly

    def __enter__(self):
        if not shutil.which("hdiutil"):
            self.test.skipTest("hdiutil niedostępny")
        try:
            subprocess.run(["hdiutil", "create", "-size", self.size, "-fs", self.fs, "-volname", "PS5T", "-o", str(self.image)],
                           check=True, capture_output=True, timeout=90)
            self.mountpoint.mkdir(parents=True, exist_ok=True)
            subprocess.run(["hdiutil", "attach", str(self.image), "-mountpoint", str(self.mountpoint), "-nobrowse",
                            *(["-readonly"] if self.readonly else [])], check=True, capture_output=True, timeout=90)
        except (subprocess.SubprocessError, OSError) as error:
            self.test.skipTest(f"hdiutil nie utworzył obrazu {self.fs}: {error}")
        return self

    def __exit__(self, *exc):
        subprocess.run(["hdiutil", "detach", str(self.mountpoint), "-force"], capture_output=True, timeout=90)


class StorageTargetsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / "storage_targets_harness"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-I", str(ROOT / "src"),
                        str(ROOT / "src/storage_targets.c"), str(ROOT / "src/i18n.c"), str(ROOT / "src/i18n_plural.c"), str(ROOT / "tests/storage_targets_harness.c"),
                        "-o", str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.h = Harness(self.exe)
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name).resolve()

    def tearDown(self):
        for path in self.root.rglob("*"):
            if path.is_dir() and not path.is_symlink():
                try:
                    path.chmod(0o755)
                except OSError:
                    pass
        self.h.close()
        self.dir.cleanup()

    def component(self, name):
        return self.h("component", hx(name))["rc"]

    def path(self, name):
        return self.h("path", hx(name))["rc"]

    # ---- naming rules ----
    def test_valid_names_including_polish_cjk_and_astral_characters(self):
        for name in ["game.exe", "Zażółć gęślą jaźń.txt", "データ.pak", "🎮save.dat", " leading space", ".hidden",
                     "a" * 255, "ą" * 255, "😀" * 127, "CONSOLE.txt", "COM0", "LPT10", "auxiliary", "nul_file"]:
            with self.subTest(name=name):
                self.assertEqual(self.component(name), N_OK)

    def test_forbidden_characters_controls_and_trailing(self):
        for ch in '<>:"/\\|?*':
            with self.subTest(ch=ch):
                self.assertEqual(self.component(f"a{ch}b"), N_CHAR)
        for code in [1, 9, 10, 13, 31, 127]:
            with self.subTest(code=code):
                self.assertEqual(self.component(b"a" + bytes([code]) + b"b"), N_CONTROL)
        self.assertEqual(self.component(b"a\x00b"), N_CONTROL)
        for name in ["file.", "file ", "dir..", "x. "]:
            with self.subTest(name=name):
                self.assertEqual(self.component(name), N_TRAILING)
        self.assertEqual(self.component("."), N_DOT)
        self.assertEqual(self.component(".."), N_DOT)
        self.assertEqual(self.component(""), N_EMPTY)

    def test_reserved_windows_names_case_insensitive_with_extension(self):
        for name in ["CON", "con", "Prn", "AUX.txt", "nul.tar.gz", "COM1", "com9.log", "LPT1", "lpt9.dll"]:
            with self.subTest(name=name):
                self.assertEqual(self.component(name), N_RESERVED)

    def test_component_length_counts_utf16_units(self):
        self.assertEqual(self.component("a" * 256), N_TOO_LONG)
        self.assertEqual(self.component("ą" * 256), N_TOO_LONG)
        self.assertEqual(self.component("😀" * 128), N_TOO_LONG)  # 256 UTF-16 units
        self.assertEqual(self.component("😀" * 127 + "a"), N_OK)  # 255 units

    def test_invalid_utf8_rejected(self):
        for raw in [b"\xc0\x80", b"\xed\xa0\x80", b"\xe2\x82", b"\xf5\x80\x80\x80", b"\x80", b"a\xffb", b"\xf4\x90\x80\x80",
                    b"\xe0\x80\xaf"]:
            with self.subTest(raw=raw):
                self.assertEqual(self.component(raw), N_UTF8)

    def test_relative_path_rules_and_total_length(self):
        self.assertEqual(self.path("bin/win64/game.exe"), N_OK)
        self.assertEqual(self.path("/etc/passwd"), N_ABSOLUTE)
        self.assertEqual(self.path("a//b"), N_EMPTY)
        self.assertEqual(self.path("a/b/"), N_EMPTY)
        self.assertEqual(self.path(""), N_EMPTY)
        self.assertEqual(self.path("a/../b"), N_DOT)
        self.assertEqual(self.path("../x"), N_DOT)
        self.assertEqual(self.path("a/./b"), N_DOT)
        self.assertEqual(self.path("a\\b"), N_CHAR)
        self.assertEqual(self.path("C:/x"), N_CHAR)
        self.assertEqual(self.path("data/CON/x"), N_RESERVED)
        deep = "/".join(["d" * 100] * 10) + "/" + "f" * 12  # 1022 bytes
        self.assertEqual(len(deep), 1022)
        self.assertEqual(self.path(deep), N_OK)
        self.assertEqual(self.path(deep + "x"), N_OK)  # 1023 bytes + NUL fits
        self.assertEqual(self.path(deep + "xy"), N_PATH_TOO_LONG)

    def test_case_folding_compare_and_hash(self):
        pairs = [("GAME.EXE", "game.exe"), ("ZAŻÓŁĆ GĘŚLĄ JAŹŃ", "zażółć gęślą jaźń"), ("ПРИВЕТ Ёж", "привет ёж"),
                 ("ΑΒΓΔ", "αβγδ"), ("ÀÉÎÕÜ", "àéîõü"), ("Ÿ", "ÿ"), ("Data/Bin", "data/bin")]
        for a, b in pairs:
            with self.subTest(a=a):
                self.assertEqual(self.h("cmp", hx(a), hx(b))["rc"], 0)
                self.assertEqual(self.h("hash", hx(a), hx(b))["rc"], 1)
        self.assertEqual(self.h("cmp", hx("a"), hx("b"))["rc"], -1)
        self.assertEqual(self.h("cmp", hx("B"), hx("a"))["rc"], 1)
        self.assertEqual(self.h("cmp", hx("ab"), hx("a"))["rc"], 1)
        self.assertEqual(self.h("cmp", hx("ß"), hx("ss"))["rc"] != 0, True)
        self.assertEqual(self.h("cmp", hx(b"a\xff"), hx(b"a\xfe"))["rc"], 1)
        self.assertEqual(self.h("hash", hx("abc"), hx("abd"))["rc"], 0)

    def test_texts_are_polish_and_bounded(self):
        texts = self.h("texts")
        self.assertEqual(texts["status"][READY], "Gotowy")
        self.assertIn("exFAT", texts["status"][UNSUPPORTED])
        self.assertEqual(texts["status"][FULL], "Brak miejsca na nośniku")
        self.assertEqual(texts["status"][7], "Nieznany stan nośnika")
        self.assertEqual(texts["names"][-1], "Nieznany błąd nazwy")
        self.assertIn("Windows", texts["names"][N_RESERVED])

    # ---- detection ----
    def refresh(self, internal, usb, require=0):
        self.h("roots", internal, usb, require)
        return self.h("refresh")

    def test_detection_states_probe_cleanup_and_labels(self):
        internal, usb = self.root / "data", self.root / "mnt"
        internal.mkdir()
        (usb / "usb0").mkdir(parents=True)
        (usb / "usb1").mkdir()
        (usb / "usb1").chmod(0o500)
        (usb / "usb3").write_text("not a directory")
        (usb / "usb4").mkdir()
        (usb / "usb4" / ".ps5steam-probe.tmp").write_text("stale")  # left by a crash
        (usb / "usb5").mkdir()
        (usb / "usb5" / ".ps5pcgl-probe").mkdir()  # foreign entry with our name
        (usb / "usb6").mkdir()
        (usb / "usb6" / ".ps5steam-probe").mkdir()  # foreign directory with the pre-item-67 name: kept, no obstacle
        (internal / "ps5steam").mkdir()
        out = self.refresh(internal, usb)
        t = out["targets"]
        self.assertEqual(out["count"], 11)
        self.assertEqual([x["id"] for x in t], [1] + [16 + i for i in range(8)] + [32, 33])
        self.assertEqual([x["kind"] for x in t[9:]], [KIND_EXT, KIND_EXT])
        self.assertEqual([x["status"] for x in t[9:]], [ABSENT, ABSENT])
        self.assertEqual(t[0]["status"], READY)
        self.assertEqual(t[0]["fs"], FS_POSIX)
        self.assertEqual(t[0]["label"], "Pamięć wewnętrzna")
        self.assertEqual(t[0]["games"], str(internal / "ps5steam/games"))
        self.assertGreater(t[0]["free"], 0)
        self.assertGreater(t[0]["total"], t[0]["free"] - 1)
        self.assertEqual(t[1]["status"], READY)
        self.assertEqual(t[1]["label"], "USB 1")
        self.assertEqual(t[2]["status"], NOT_WRITABLE)
        self.assertEqual(t[2]["error"], 13)  # EACCES
        self.assertEqual(t[3]["status"], ABSENT)
        self.assertEqual(t[4]["status"], ABSENT)
        self.assertEqual(t[4]["error"], 20)  # ENOTDIR
        self.assertEqual(t[5]["status"], READY)
        self.assertFalse((usb / "usb4" / ".ps5steam-probe.tmp").exists())
        # 1.4.2 review: the probe uses a name unique to the process (O_EXCL), so a foreign directory with the old fixed name
        # is no obstacle any more - and it is never deleted.
        self.assertEqual(t[6]["status"], READY)
        self.assertTrue((usb / "usb5" / ".ps5pcgl-probe").is_dir())
        self.assertEqual(sorted(p.name for p in (usb / "usb5").iterdir()), [".ps5pcgl-probe"])
        self.assertEqual(t[7]["status"], READY)
        self.assertTrue((usb / "usb6" / ".ps5steam-probe").is_dir())
        self.assertEqual(out["ready"], 5)
        # Probe files never stay behind (probe in <mount>/ps5steam while only the old folder exists).
        self.assertEqual(sorted(p.name for p in internal.rglob("*")), ["ps5steam"])
        self.assertEqual(list((usb / "usb0").iterdir()), [])
        # Diagnostics: one event per slot on the first refresh; codes only, no paths.
        self.assertEqual(out["events"], 11)
        self.assertEqual([x["games"] for x in t[1:3]], [str(usb / "usb0/ps5pcgamelauncher/games"),
                                                         str(usb / "usb1/ps5pcgamelauncher/games")])
        self.assertEqual(out["log"][0][0], 0 * 100 + READY * 10 + FS_POSIX)
        self.assertEqual(out["log"][2], [2 * 100 + NOT_WRITABLE * 10 + FS_POSIX, 13])
        self.assertEqual(out["log"][3], [3 * 100 + ABSENT * 10 + FS_UNKNOWN, 2])

    def test_usb_folder_rebranded_once_when_detected(self):
        """Item 67: a USB drive that just became READY gets <mount>/ps5steam renamed (hook =
        app_paths_rebrand_mount) before its games folder is chosen; /data is left to app_paths_init;
        a failed rename keeps the old folder in use; a later refresh does not call the hook again."""
        internal, usb = self.root / "data", self.root / "mnt"
        (internal / "ps5steam/games").mkdir(parents=True)
        (usb / "usb0/ps5steam/games/steam-20").mkdir(parents=True)
        (usb / "usb1/ps5steam/games/epic-3").mkdir(parents=True)
        self.h("roots", internal, usb, 0)
        self.h("hook", "on")
        out = self.h("refresh")
        calls = self.h("hook", "-")["calls"]
        self.assertEqual(sorted(calls), [str(usb / "usb0"), str(usb / "usb1")])  # USB only, never /data
        t = out["targets"]
        self.assertEqual(t[0]["games"], str(internal / "ps5steam/games"))
        self.assertEqual(t[1]["games"], str(usb / "usb0/ps5pcgamelauncher/games"))
        self.assertTrue((usb / "usb0/ps5pcgamelauncher/games/steam-20").is_dir())
        self.assertFalse((usb / "usb0/ps5steam").exists())
        self.h("refresh")
        self.assertEqual(self.h("hook", "-")["calls"], [])  # already READY: no second rename attempt
        # Unplugged and plugged in again with an old folder, rename failing: the old folder is used.
        (usb / "usb2/ps5steam/games").mkdir(parents=True)
        self.h("hook", "fail")
        out = self.h("refresh")
        self.assertEqual(self.h("hook", "-")["calls"], [str(usb / "usb2")])
        self.assertEqual(out["targets"][3]["games"], str(usb / "usb2/ps5steam/games"))
        self.assertTrue((usb / "usb2/ps5steam/games").is_dir())
        # Review of item 67: a drive already present that only becomes writable (NOT_WRITABLE -> READY) is
        # not renamed under a possible download into its old folder; that waits for re-plug / next start.
        self.h("hook", "on")
        (usb / "usb3/ps5steam/games").mkdir(parents=True)
        os.chmod(usb / "usb3/ps5steam", 0o555); os.chmod(usb / "usb3", 0o555)
        try:
            out = self.h("refresh")
            self.assertEqual(out["targets"][4]["status"], NOT_WRITABLE)
            self.assertEqual(self.h("hook", "-")["calls"], [])
        finally:
            os.chmod(usb / "usb3", 0o755); os.chmod(usb / "usb3/ps5steam", 0o755)
        out = self.h("refresh")
        self.assertEqual(out["targets"][4]["status"], READY)
        self.assertEqual(self.h("hook", "-")["calls"], [])
        self.assertEqual(out["targets"][4]["games"], str(usb / "usb3/ps5steam/games"))
        self.h("hook", "off")

    # ---- extended storage (docs/EXTENDED_STORAGE.md) ----
    def test_extended_storage_detected_with_labels_and_own_probe_folder(self):
        """/mnt/ext0 (USB extended storage) and /mnt/ext1 (M.2) are targets 32 and 33 at list indices 9 and 10, with
        their own labels; the write probe runs inside <mount>/ps5pcgamelauncher (created), never in the drive's root."""
        internal, mnt = self.root / "data", self.root / "mnt"
        internal.mkdir()
        (mnt / "ext0").mkdir(parents=True)
        (mnt / "ext1").mkdir()
        (mnt / "ext1" / "user").mkdir()  # the console's own data: untouched
        out = self.refresh(internal, mnt)
        t = out["targets"]
        self.assertEqual(out["ready"], 3)
        for index, ident, slot in ((9, EXT0, 0), (10, M2, 1)):
            with self.subTest(index=index):
                x = t[index]
                self.assertEqual((x["id"], x["kind"], x["slot"], x["status"]), (ident, KIND_EXT, slot, READY), x)
                self.assertEqual(x["mount"], str(mnt / f"ext{slot}"))
                self.assertEqual(x["games"], str(mnt / f"ext{slot}/ps5pcgamelauncher/games"))
                self.assertGreater(x["free"], 0)
        self.assertEqual(t[9]["label"], "Pamięć rozszerzona")
        self.assertEqual(t[10]["label"], "Dysk SSD M.2")
        self.assertEqual(self.h("label", 10, "pl")["label"], "Dysk SSD M.2")
        self.assertEqual(self.h("label", 10, "en")["label"], "M.2 SSD")
        self.assertEqual(self.h("label", 9, "en")["label"], "Extended storage")
        self.assertEqual(self.h("label", 1, "en")["label"], "USB 1")
        # Only our folder in the root (empty: the probe file is gone again); the console's folder untouched.
        self.assertEqual(sorted(p.name for p in (mnt / "ext1").iterdir()), ["ps5pcgamelauncher", "user"])
        self.assertEqual(list((mnt / "ext1/ps5pcgamelauncher").iterdir()), [])
        self.assertEqual(list((mnt / "ext1/user").iterdir()), [])
        # Diagnostics: slot index 9 and 10 in the result code, free GiB as the error.
        self.assertEqual(out["log"][9][0], 9 * 100 + READY * 10 + FS_POSIX)
        self.assertEqual(out["log"][10][0], 10 * 100 + READY * 10 + FS_POSIX)
        # Another refresh: no change, no event, no generation.
        again = self.h("refresh")
        self.assertEqual((again["events"], again["generation"]), (0, out["generation"]))

    def test_extended_storage_not_writable_read_only_and_stale_mount(self):
        internal, mnt = self.root / "data", self.root / "mnt"
        internal.mkdir()
        (mnt / "ext1").mkdir(parents=True)
        (mnt / "ext1").chmod(0o500)  # our folder cannot be created
        (mnt / "ext0").mkdir()
        (mnt / "ext0" / "ps5pcgamelauncher").write_text("a file, not our folder")
        try:
            t = self.refresh(internal, mnt)["targets"]
            self.assertEqual((t[10]["status"], t[10]["error"]), (NOT_WRITABLE, 13))  # EACCES
            self.assertEqual((t[9]["status"], t[9]["error"]), (NOT_WRITABLE, 20))   # ENOTDIR: never probes in the root
            self.assertEqual(sorted(p.name for p in (mnt / "ext0").iterdir()), ["ps5pcgamelauncher"])
            # presence (local games reader) still lists them: no write probe.
            p = self.h("presence")["targets"]
            self.assertEqual((p[9]["status"], p[10]["status"]), (READY, READY))
        finally:
            (mnt / "ext1").chmod(0o755)
        # Strict mode: /mnt/extN left as a plain directory (no drive) is ABSENT, like /mnt/usbN.
        strict = self.refresh(internal, mnt, 1)["targets"]
        self.assertEqual((strict[9]["status"], strict[9]["error"]), (ABSENT, 6))  # ENXIO
        self.assertEqual((strict[10]["status"], strict[10]["error"]), (ABSENT, 6))

    def test_extended_storage_link_as_app_folder_is_refused(self):
        internal, mnt = self.root / "data", self.root / "mnt"
        internal.mkdir()
        (mnt / "ext1").mkdir(parents=True)
        (self.root / "elsewhere").mkdir()
        os.symlink(self.root / "elsewhere", mnt / "ext1" / "ps5pcgamelauncher")
        t = self.refresh(internal, mnt)["targets"]
        self.assertEqual((t[10]["status"], t[10]["error"]), (NOT_WRITABLE, 20))  # never through a link
        self.assertEqual(list((self.root / "elsewhere").iterdir()), [])

    def test_links_below_a_drive_are_refused(self):
        """1.4.2 review: drives are prepared on a PC. A link as the slot itself, or as games/presets below the launcher
        folder (USB and extended storage), would send installs, removals and preset exports off the drive: such a drive is
        not a target (NOT_WRITABLE / ABSENT) and nothing is written through the link. Local-game readers (presence) do not
        look at the launcher folder."""
        internal, mnt = self.root / "data", self.root / "mnt"
        internal.mkdir()
        elsewhere = self.root / "elsewhere"
        elsewhere.mkdir()
        (mnt / "ext1" / "ps5pcgamelauncher").mkdir(parents=True)
        os.symlink(elsewhere, mnt / "ext1" / "ps5pcgamelauncher" / "games")
        (mnt / "usb0" / "ps5pcgamelauncher").mkdir(parents=True)
        os.symlink(elsewhere, mnt / "usb0" / "ps5pcgamelauncher" / "presets")
        (mnt / "usb1" / "ps5steam").mkdir(parents=True)          # legacy folder of a USB drive: checked the same way
        os.symlink(elsewhere, mnt / "usb1" / "ps5steam" / "games")
        os.symlink(elsewhere, mnt / "ext0")                       # the slot itself is a link
        (mnt / "usb2" / "ps5pcgamelauncher" / "games").mkdir(parents=True)   # real folders: fine
        t = self.refresh(internal, mnt)["targets"]
        link = (errno.ELOOP, errno.ENOTDIR)   # O_NOFOLLOW|O_DIRECTORY on a link: ELOOP or ENOTDIR depending on the system
        for i, status in ((10, NOT_WRITABLE), (1, NOT_WRITABLE), (2, NOT_WRITABLE), (9, ABSENT)):
            self.assertEqual(t[i]["status"], status, t[i])
            self.assertIn(t[i]["error"], link, t[i])
        self.assertEqual(t[3]["status"], READY)
        self.assertEqual(list(elsewhere.iterdir()), [])
        p = self.h("presence")["targets"]
        self.assertEqual((p[1]["status"], p[2]["status"], p[10]["status"]), (READY, READY, READY))

    def test_openat_refused_falls_back_to_path_probe(self):
        """1.4.3 console: the title's _openat failed with EINVAL (storage.target 23/121, error 22) - /data and the exFAT USB
        drive turned NOT_WRITABLE and every installed Steam/Epic/GOG game vanished. A refused openat (and a refused
        O_DIRECTORY open of the mount) falls back to the 1.4.2 path probe: targets READY, one diag event 9900, the link
        checks below a drive still hold, nothing is left behind, and /data never gets the drive-only checks."""
        internal, mnt = self.root / "data", self.root / "mnt"
        (internal / "ps5pcgamelauncher" / "games").mkdir(parents=True)
        os.symlink(self.root, internal / "ps5pcgamelauncher" / "presets")   # /data: no drive-only folder checks
        (mnt / "usb0" / "ps5pcgamelauncher" / "games" / "steam-20").mkdir(parents=True)
        (mnt / "usb0" / "ps5pcgamelauncher" / ".ps5pcgl-probe").write_text("stale")   # crash leftover: removed
        elsewhere = self.root / "elsewhere"
        elsewhere.mkdir()
        (mnt / "usb1" / "ps5pcgamelauncher").mkdir(parents=True)
        os.symlink(elsewhere, mnt / "usb1" / "ps5pcgamelauncher" / "games")
        (mnt / "usb2").mkdir()
        os.symlink(elsewhere, mnt / "usb2" / "ps5pcgamelauncher")
        os.symlink(elsewhere, mnt / "usb3")                                  # the slot itself is a link
        (mnt / "ext1").mkdir()
        link = (errno.ELOOP, errno.ENOTDIR, errno.EMLINK)
        for openat_errno, opendir_errno in ((errno.EINVAL, 0), (errno.ENOSYS, 0), (errno.EINVAL, errno.EINVAL)):
            with self.subTest(openat=openat_errno, opendir=opendir_errno):
                self.h("fault", openat_errno, opendir_errno)
                self.h("roots", internal, mnt, 0)
                out = self.h("refresh")
                t = out["targets"]
                self.assertEqual([t[i]["status"] for i in (0, 1, 10)], [READY, READY, READY], t[:2])
                self.assertEqual([t[i]["listable"] for i in (0, 1, 10)], [1, 1, 1])
                self.assertIn([9900, openat_errno], out["log"])
                self.assertEqual(sum(1 for x in out["log"] if x[0] == 9900), 1)
                for i in (2, 3):   # a link below the drive: never written through, never listed through
                    self.assertEqual((t[i]["status"], t[i]["listable"]), (NOT_WRITABLE, 0), t[i])
                    self.assertIn(t[i]["error"], link, t[i])
                self.assertEqual(t[4]["status"], ABSENT, t[4])
                self.assertIn(t[4]["error"], link, t[4])
                self.assertEqual(list(elsewhere.iterdir()), [])
                self.assertEqual(sorted(p.name for p in (mnt / "usb0" / "ps5pcgamelauncher").iterdir()), ["games"])
                self.assertEqual(sorted(p.name for p in (internal / "ps5pcgamelauncher").iterdir()), ["games", "presets"])
                self.assertEqual(sorted(p.name for p in (mnt / "ext1" / "ps5pcgamelauncher").iterdir()), [])
                self.assertEqual(out["ready"], 3)
                p = self.h("presence")["targets"]
                self.assertEqual((p[0]["status"], p[1]["status"]), (READY, READY))
                (mnt / "usb0" / "ps5pcgamelauncher" / ".ps5pcgl-probe").write_text("stale")
                self.h("roots", self.root / "none", mnt, 0)   # reset the list: the next round's refresh reports again
                self.h("refresh")
        self.h("fault", 0, 0)
        self.h("roots", internal, mnt, 0)
        out = self.h("refresh")
        self.assertEqual([out["targets"][i]["status"] for i in (0, 1)], [READY, READY])
        self.assertFalse(any(x[0] == 9900 for x in out["log"]))   # openat works: no fallback

    def test_path_fallback_never_opens_a_fifo(self):
        """Codex review of 1.4.3: when the path fallback has to drop O_DIRECTORY (console: O_DIRECTORY refused), a FIFO where
        the launcher folder (or its games folder) is expected would block the open while the probe lock is held. The entry
        is looked at first: anything not a directory is refused before any open, a FIFO under a probe file name is kept."""
        internal, mnt = self.root / "data", self.root / "mnt"
        (internal / "ps5pcgamelauncher" / "games").mkdir(parents=True)
        (mnt / "usb0").mkdir(parents=True)
        os.mkfifo(mnt / "usb0" / "ps5pcgamelauncher")
        (mnt / "usb1" / "ps5pcgamelauncher").mkdir(parents=True)
        os.mkfifo(mnt / "usb1" / "ps5pcgamelauncher" / "games")
        (mnt / "usb2" / "ps5pcgamelauncher" / "games").mkdir(parents=True)
        os.mkfifo(mnt / "usb2" / "ps5pcgamelauncher" / ".ps5pcgl-probe")   # old fixed probe name: kept, never opened blocking
        watchdog = threading.Timer(30, self.h.p.kill)   # a blocking open would hang the harness: fail instead
        watchdog.start()
        try:
            for openat_errno, opendir_errno in ((errno.EINVAL, errno.EINVAL), (errno.EINVAL, 0), (0, 0)):
                with self.subTest(openat=openat_errno, opendir=opendir_errno):
                    self.h("fault", openat_errno, opendir_errno)
                    t = self.refresh(internal, mnt)["targets"]
                    self.assertEqual(t[0]["status"], READY, t[0])
                    for i in (1, 2):
                        self.assertEqual((t[i]["status"], t[i]["error"], t[i]["listable"]), (NOT_WRITABLE, errno.ENOTDIR, 0), t[i])
                    self.assertEqual(t[3]["status"], READY, t[3])
                    self.assertTrue(stat.S_ISFIFO(os.lstat(mnt / "usb2" / "ps5pcgamelauncher" / ".ps5pcgl-probe").st_mode))
        finally:
            watchdog.cancel()
            self.h("fault", 0, 0)

    def test_folder_replaced_during_the_probe_writes_nothing_outside(self):
        """Codex review of 1.4.3 (TOCTOU): the console's path fallback cannot anchor the probe file to the verified folder
        descriptor. A folder replaced between the checks and the creation (a same-device link, or another directory) must
        not get the probe's data, nothing may stay outside, and the drive's writability stays unverified: NOT_WRITABLE
        (ESTALE), listable only while its folders still pass the read checks, never READY."""
        for mode in ("link", "dir"):
            for openat_errno in (0, errno.EINVAL):
                with self.subTest(mode=mode, openat=openat_errno):
                    base = self.root / f"{mode}-{openat_errno}"
                    internal, mnt = base / "data", base / "mnt"
                    internal.mkdir(parents=True)
                    folder = mnt / "usb0" / "ps5pcgamelauncher"
                    (folder / "games" / "steam-20").mkdir(parents=True)
                    outside = Path(str(folder) + ".out")
                    outside.mkdir()
                    self.h("fault", openat_errno, 0)
                    self.h("swap", mode, folder)
                    t = self.refresh(internal, mnt)["targets"]
                    self.assertEqual(t[0]["status"], READY, t[0])
                    self.assertEqual((t[1]["status"], t[1]["error"]), (NOT_WRITABLE, errno.ESTALE), t[1])
                    self.assertEqual(t[1]["listable"], 0 if mode == "link" else 1, t[1])
                    self.assertEqual(list(outside.iterdir()), [])
                    if mode == "dir":
                        self.assertEqual(list(folder.iterdir()), [])
                    # nothing written anywhere: at most an empty file left in the original folder (now <folder>.old)
                    probes = [p for p in base.rglob(".ps5pcgl-probe*")]
                    self.assertTrue(all(p.stat().st_size == 0 and p.parent.name == "ps5pcgamelauncher.old" for p in probes), probes)
                    self.h("swap", "-", folder)
        self.h("fault", 0, 0)

    def test_not_writable_drive_keeps_its_games_listed(self):
        """Installed-game visibility never depends on the write probe: a drive the probe cannot write (EACCES) stays
        listable when its folders pass the read-only checks; a link below it does not."""
        internal, mnt = self.root / "data", self.root / "mnt"
        internal.mkdir()
        (mnt / "usb0" / "ps5pcgamelauncher" / "games" / "steam-20").mkdir(parents=True)
        (mnt / "usb0" / "ps5pcgamelauncher").chmod(0o555)
        try:
            t = self.refresh(internal, mnt)["targets"]
            self.assertEqual((t[1]["status"], t[1]["error"], t[1]["readable"], t[1]["listable"]), (NOT_WRITABLE, 13, 1, 1))
            self.assertEqual(t[0]["listable"], 1)
            self.assertEqual(t[2]["listable"], 0)   # absent
        finally:
            (mnt / "usb0" / "ps5pcgamelauncher").chmod(0o755)

    def test_extended_storage_never_uses_the_legacy_folder(self):
        """1.4.2 review: only USB drives had a ps5steam folder before item 67. On extended storage a ps5steam folder is not
        ours: the games root and the probe use ps5pcgamelauncher (created), the other folder stays untouched."""
        internal, mnt = self.root / "data", self.root / "mnt"
        internal.mkdir()
        (mnt / "ext1" / "ps5steam" / "games").mkdir(parents=True)
        t = self.refresh(internal, mnt)["targets"]
        self.assertEqual(t[10]["status"], READY, t[10])
        self.assertEqual(t[10]["games"], str(mnt / "ext1/ps5pcgamelauncher/games"))
        self.assertEqual(sorted(p.name for p in (mnt / "ext1").iterdir()), ["ps5pcgamelauncher", "ps5steam"])
        self.assertEqual(list((mnt / "ext1/ps5steam/games").iterdir()), [])
        self.assertEqual(list((mnt / "ext1/ps5pcgamelauncher").iterdir()), [])

    def test_extended_storage_reserve_and_default_choice(self):
        GiB = 1 << 30
        self.h("roots", self.root / "none", self.root / "none", 0)
        self.h("refresh")
        self.h("set", 10, READY, 100 * GiB)   # M.2
        self.h("set", 1, READY, 60 * GiB)     # USB 1
        self.assertEqual(self.h("usable", 10), {"usable": 100 * GiB, "reserve": 0})  # host build: no reserve by default
        self.assertEqual(self.h("default", M2, 0)["rc"], 10)        # preferred M.2
        self.assertEqual(self.h("default", 0, 0)["rc"], 10)         # internal absent -> most free space
        self.assertEqual(self.h("find", M2)["index"], 10)
        self.assertEqual(self.h("find", EXT0)["index"], 9)
        self.h("ext-reserve", 50 * GiB)
        self.assertEqual(self.h("usable", 10), {"usable": 50 * GiB, "reserve": 50 * GiB})
        self.assertEqual(self.h("usable", 1), {"usable": 60 * GiB, "reserve": 0})       # USB: never a reserve
        self.assertEqual(self.h("default", 0, 0)["rc"], 1)          # USB now has more usable space
        self.assertEqual(self.h("default", M2, 55 * GiB)["rc"], 1)  # preferred M.2 too small with its reserve
        self.assertEqual(self.h("default", M2, 61 * GiB), {"rc": -1, "errno": 28})
        self.h("set", 10, READY, 10 * GiB)
        self.assertEqual(self.h("usable", 10)["usable"], 0)         # never below zero
        self.h("ext-reserve", 0)

    def test_concurrent_probes_do_not_report_false_errors(self):
        # Verifier regression: refresh (hot-plug thread) and storage_target_probe
        # (download manager) share the probe file name; unserialized they deleted
        # each other's probe and reported ~50% NOT_WRITABLE on a writable drive.
        internal, usb = self.root / "data", self.root / "mnt"
        internal.mkdir()
        usb.mkdir()
        self.assertEqual(self.refresh(internal, usb)["targets"][0]["status"], READY)
        out = self.h("probe-race", 0, 400)
        self.assertEqual(out, {"started": 2, "failures": 0})
        self.assertEqual(list(internal.iterdir()), [])

    def test_refresh_generation_changes_only_on_hotplug(self):
        internal, usb = self.root / "data", self.root / "mnt"
        internal.mkdir()
        usb.mkdir()
        first = self.refresh(internal, usb)
        self.assertEqual(first["generation"], 1)
        self.assertEqual(first["ready"], 1)
        same = self.h("refresh")
        self.assertEqual(same["generation"], 1)
        self.assertEqual(same["events"], 0)
        (usb / "usb2").mkdir()  # plugged in
        plugged = self.h("refresh")
        self.assertEqual(plugged["generation"], 2)
        self.assertEqual(plugged["events"], 1)
        self.assertEqual(plugged["targets"][3]["status"], READY)
        os.rmdir(usb / "usb2")  # unplugged
        gone = self.h("refresh")
        self.assertEqual(gone["generation"], 3)
        self.assertEqual(gone["targets"][3]["status"], ABSENT)
        shutil.rmtree(internal)  # /data not granted / missing
        missing = self.h("refresh")
        self.assertEqual(missing["targets"][0]["status"], ABSENT)
        self.assertEqual(missing["ready"], 0)

    def test_presence_never_writes_and_ignores_writability(self):
        """Review (local games): the "Lokalne" worker polls every 5 s with storage_targets_presence - no write probe
        (flash wear, I/O next to downloads), so a drive the write probe rejects is still listed for reading."""
        internal, usb = self.root / "data", self.root / "mnt"
        internal.mkdir()
        (usb / "usb0").mkdir(parents=True)
        (usb / "usb1").mkdir()
        self.h("roots", internal, usb, 0)
        before = [os.stat(p).st_mtime_ns for p in (internal, usb / "usb0")]
        first = self.h("presence")
        self.assertEqual([first["targets"][i]["status"] for i in (0, 1, 2)], [READY, READY, READY])
        self.assertEqual(first["events"], 0)
        again = self.h("presence")
        self.assertEqual(again["generation"], first["generation"])
        self.assertEqual([os.stat(p).st_mtime_ns for p in (internal, usb / "usb0")], before)
        self.assertEqual(sorted(p.name for p in (usb / "usb0").iterdir()), [])
        (usb / "usb1").chmod(0o555)  # the write probe fails (NOT_WRITABLE), presence still READY with no new generation
        self.assertEqual(self.h("refresh")["targets"][2]["status"], NOT_WRITABLE)
        self.assertEqual(self.h("presence")["targets"][2]["status"], READY)
        (usb / "usb1").chmod(0o755)

    def test_presence_sees_a_drive_swapped_in_the_same_slot(self):
        """Review: another drive in usb0 between two calls (READY -> READY) still changes the generation."""
        internal, usb = self.root / "data", self.root / "mnt"
        internal.mkdir()
        usb.mkdir()
        (self.root / "a").mkdir()
        (self.root / "b").mkdir()
        self.h("roots", internal, usb, 1)
        with Image(self, self.root / "a", usb / "usb0", "ExFAT", "16m"):
            first = self.h("presence")
            self.assertEqual(first["targets"][1]["status"], READY)
            self.assertEqual(self.h("presence")["generation"], first["generation"])
        with Image(self, self.root / "b", usb / "usb0", "ExFAT", "24m"):
            swapped = self.h("presence")
            self.assertEqual(swapped["targets"][1]["status"], READY)
            self.assertEqual(swapped["generation"], first["generation"] + 1)

    def test_usb_slot_must_be_a_mount_point_in_strict_mode(self):
        internal, usb = self.root / "data", self.root / "mnt"
        internal.mkdir()
        (usb / "usb0").mkdir(parents=True)
        out = self.refresh(internal, usb, 1)
        self.assertEqual(out["targets"][1]["status"], ABSENT)
        self.assertEqual(out["targets"][1]["error"], 6)  # ENXIO: stale empty directory

    def test_too_long_test_root_disables_slots(self):
        out = self.refresh("/" + "x" * 300, "/" + "y" * 300)
        self.assertTrue(all(t["status"] == ABSENT for t in out["targets"]))
        self.assertTrue(all(t["mount"] == "" for t in out["targets"]))

    def test_visible_internal_mount_can_refuse_open_and_check_never_writes(self):
        data = self.root / "data"
        data.mkdir()
        self.h("roots", data, self.root, 0)
        for error in (errno.EPERM, errno.EACCES, 0):
            self.h("fault", 0, error)
            self.assertTrue(data.is_dir())
            self.assertEqual(self.h("data-access"), {"rc": -1 if error else 0, "errno": error})
            self.assertEqual(list(data.iterdir()), [])

    def test_default_target_selection(self):
        GiB = 1 << 30
        self.h("roots", self.root / "none", self.root / "none", 0)
        self.h("refresh")
        self.assertEqual(self.h("default", 0, 0), {"rc": -1, "errno": 2})  # ENOENT nothing ready
        self.h("set", 0, READY, 10 * GiB)
        self.h("set", 1, READY, 50 * GiB)
        self.h("set", 3, READY, 80 * GiB)
        self.h("set", 4, READ_ONLY, 500 * GiB)
        self.assertEqual(self.h("default", 0, 0)["rc"], 0)  # internal first
        self.assertEqual(self.h("default", 16, 0)["rc"], 1)  # preferred usb0
        self.assertEqual(self.h("default", 19, 0)["rc"], 0)  # preferred not ready -> internal
        self.assertEqual(self.h("default", 1, 20 * GiB)["rc"], 3)  # internal too small -> largest USB
        self.assertEqual(self.h("default", 16, 60 * GiB)["rc"], 3)  # preferred too small
        self.assertEqual(self.h("default", 0, 100 * GiB), {"rc": -1, "errno": 28})  # ENOSPC
        # Review: the console keeps 60 GiB of /data; internal with 80 GiB free cannot take a 30 GiB game.
        self.h("set", 0, READY, 80 * GiB)
        self.assertEqual(self.h("default", 0, 30 * GiB)["rc"], 0)
        self.h("reserve", 60 * GiB)
        self.assertEqual(self.h("default", 0, 30 * GiB)["rc"], 3)  # largest USB instead
        self.assertEqual(self.h("default", 0, 20 * GiB)["rc"], 0)
        self.h("reserve", 0)
        self.assertEqual(self.h("find", 18)["index"], 3)
        self.assertEqual(self.h("find", 0)["index"], -1)
        self.assertEqual(self.h("find", 99)["index"], -1)

    def test_space_reports_and_rejects_missing_path(self):
        ok = self.h("space", self.root)
        self.assertEqual(ok["rc"], 0)
        self.assertGreater(ok["free"], 0)
        self.assertGreater(ok["block"], 0)
        bad = self.h("space", self.root / "missing")
        self.assertEqual((bad["rc"], bad["errno"]), (-1, 2))

    # ---- real images ----
    def test_exfat_image_detected_ready_with_free_space(self):
        internal, usb = self.root / "data", self.root / "mnt"
        internal.mkdir()
        usb.mkdir()
        with Image(self, self.root, usb / "usb0", "ExFAT", "24m"):
            out = self.refresh(internal, usb, 1)
            t = out["targets"][1]
            self.assertEqual(t["status"], READY, t)
            self.assertEqual(t["fs"], FS_EXFAT)
            self.assertEqual(t["fs_name"], "exfat")
            self.assertLess(t["total"], 25 * 1024 * 1024)
            self.assertGreater(t["free"], 16 * 1024 * 1024)
            self.assertEqual([p.name for p in (usb / "usb0").iterdir() if not p.name.startswith(".fseventsd")], [])

    def test_mounted_image_as_m2_is_ready_in_strict_mode(self):
        """A real mount at <parent>/ext1 (strict mode, as on the console): READY; our folder is the only thing left."""
        internal, mnt = self.root / "data", self.root / "mnt"
        internal.mkdir()
        mnt.mkdir()
        with Image(self, self.root, mnt / "ext1", "ExFAT", "24m"):
            t = self.refresh(internal, mnt, 1)["targets"][10]
            self.assertEqual((t["status"], t["id"], t["fs"]), (READY, M2, FS_EXFAT), t)
            self.assertEqual([p.name for p in (mnt / "ext1").iterdir() if not p.name.startswith((".fseventsd", "._"))], ["ps5pcgamelauncher"])  # ._: macOS metadata

    def test_read_only_exfat_and_fat32_images_are_rejected(self):
        internal, usb = self.root / "data", self.root / "mnt"
        internal.mkdir()
        usb.mkdir()
        with Image(self, self.root, usb / "usb0", "ExFAT", "16m", readonly=True), \
                Image(self, self.root, usb / "usb1", "MS-DOS FAT32", "40m"):
            out = self.refresh(internal, usb, 1)
            self.assertEqual(out["targets"][1]["status"], READ_ONLY)
            self.assertEqual(out["targets"][1]["error"], 30)  # EROFS
            self.assertEqual(out["targets"][2]["status"], UNSUPPORTED)
            self.assertEqual(out["targets"][2]["fs"], FS_FAT)

    def test_full_drive_is_full_not_unwritable(self):
        """Console: DiRT Rally filled /data, the write probe failed with ENOSPC and the drive turned
        NOT_WRITABLE - every game installed on it disappeared from the library. A full drive is FULL."""
        internal, usb = self.root / "data", self.root / "mnt"
        internal.mkdir()
        usb.mkdir()
        with Image(self, self.root, usb / "usb0", "ExFAT", "16m"):
            (usb / "usb0" / "ps5steam/games/steam-20").mkdir(parents=True)
            fd = os.open(usb / "usb0" / "filler", os.O_WRONLY | os.O_CREAT, 0o644)
            try:
                for size in (65536, 4096, 512, 1):
                    try:
                        while True:
                            os.write(fd, b"\0" * size)
                    except OSError:
                        pass
            finally:
                try:
                    os.close(fd)
                except OSError:
                    pass
            for i in range(64):  # the last free clusters (exFAT keeps a few for new files)
                try:
                    (usb / "usb0" / f"filler-{i}").write_bytes(b"\0" * 4096)
                except OSError:
                    break
            out = self.refresh(internal, usb, 1)
            t = out["targets"][1]
            self.assertEqual(t["status"], FULL, t)
            self.assertEqual(t["error"], 28)  # ENOSPC
            self.assertEqual(out["ready"], 1)  # a full drive is not offered for new installs


if __name__ == "__main__":
    unittest.main()
