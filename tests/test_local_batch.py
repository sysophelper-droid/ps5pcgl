"""Bounded local Windows batch wrappers under ASan/UBSan."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class LocalBatchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.exe = Path(work.name) / "batch"
        sources = ("local_batch.c", "storage_targets.c", "memory_budget.c", "i18n.c", "i18n_plural.c")
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-pthread", "-I", "src",
                        "tests/local_batch_harness.c", *(f"src/{name}" for name in sources), "-o", cls.exe],
                       cwd=ROOT, check=True)

    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        (self.root / "bin").mkdir()
        (self.root / "bin/a game.exe").touch()
        (self.root / "bin/game.exe").touch()

    def parse(self, lines, script="start.bat"):
        (self.root / script).write_bytes(lines)
        result = subprocess.run([self.exe, self.root, script], text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        rc, exe, cwd, args, memory = result.stdout.splitlines()
        self.assertEqual(int(memory), 0)
        return int(rc), exe, cwd, args

    def test_cd_start_working_directory_and_quoted_args(self):
        self.assertEqual(self.parse(b'\xef\xbb\xbf@echo off\r\nREM stage\r\n::comment\r\ncd /d "%~dp0bin"\r\nstart "" "a game.exe" -a "x y"\r\n'),
                         (0, "bin/a game.exe", "bin", '-a "x y"'))
        self.assertEqual(self.parse(b'start "" /d "%~dp0bin" game.exe -test\n', "start.cmd"),
                         (0, "bin/game.exe", "bin", "-test"))
        self.assertEqual(self.parse(b'cd bin\n game.exe\n'), (0, "bin/game.exe", "bin", ""))

    def test_unsupported_grammar(self):
        for body in (b"if exist bin game.exe", b"call other.bat", b"bin/game.exe && whoami", b"bin/game.exe >out",
                     b"bin/game.exe\n bin/game.exe", b"bin/game.exe %PATH%", b"start /wait bin/game.exe", b"x" * 16400):
            with self.subTest(body=body[:40]):
                self.assertEqual(self.parse(body)[0], -1)

    def test_escape_and_links(self):
        (self.root / "link").symlink_to(self.root / "bin", target_is_directory=True)
        for body in (b"cd ..\n game.exe", b'cd /d "C:\\Games"\n game.exe', b"/bin/game.exe", b"link/game.exe",
                     b"bin/missing.exe", b"bin/CON.exe"):
            self.assertEqual(self.parse(body)[0], -2)
        (self.root / "bin/run.bat").write_bytes(b"cd /d %~dp0..\n bin/game.exe")
        self.assertEqual(self.parse(b"cd /d %~dp0..\n bin/game.exe", "bin/run.bat"), (0, "bin/game.exe", "", ""))
