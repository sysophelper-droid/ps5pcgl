"""compile_commands.json generator for clangd / LSP (scripts/compile_db.py, docs/CODE_NAVIGATION.md)."""
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
SPEC = importlib.util.spec_from_file_location("compile_db", ROOT / "scripts/compile_db.py")
compile_db = importlib.util.module_from_spec(SPEC); SPEC.loader.exec_module(compile_db)
CLANGD = shutil.which("clangd") or ("/usr/bin/clangd" if Path("/usr/bin/clangd").is_file() else None)


class CompileDbTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.entries = compile_db.commands()
        cls.by_file = {e["file"]: e for e in cls.entries}

    def test_covers_every_source(self):
        for folder in ("src", "console", "tests"):
            for source in sorted((ROOT / folder).glob("*.c")):
                self.assertIn(str(source), self.by_file, source)
        self.assertEqual(len(self.by_file), len(self.entries), "duplicate entries")

    def test_entries_are_valid(self):
        for e in self.entries:
            self.assertEqual(set(e), {"directory", "file", "arguments"})
            self.assertEqual(e["directory"], str(ROOT))
            self.assertTrue(Path(e["file"]).is_absolute() and Path(e["file"]).is_file(), e["file"])
            args = e["arguments"]
            self.assertTrue(all(isinstance(a, str) and a for a in args), e["file"])
            self.assertIn("-std=c11", args)
            self.assertEqual(args[args.index("-c") + 1], Path(e["file"]).relative_to(ROOT).as_posix())
            self.assertNotIn("-Werror", args)

    def test_native_flags_match_build(self):
        args = self.by_file[str(ROOT / "src/game_launch.c")]["arguments"]
        for flag in ("x86_64-sie-ps5", "-DPS5PCGL_NATIVE_APP=1", '-DMBEDTLS_CONFIG_FILE="tls_config.h"', "-femulated-tls"):
            self.assertIn(flag, args)
        self.assertEqual(args[args.index("-isysroot") + 1], str(compile_db.paths()[0]))
        self.assertIn(str(ROOT / "src"), args)
        host = self.by_file[str(ROOT / "tests/app_paths_harness.c")]["arguments"]
        self.assertEqual(host[0], "/usr/bin/clang"); self.assertNotIn("-target", host); self.assertIn("-DAPP_PATHS_TEST", host)

    def test_deterministic_and_check(self):
        first = compile_db.render(compile_db.commands()); second = compile_db.render(compile_db.commands())
        self.assertEqual(first, second)
        json.loads(first)
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "compile_commands.json"
            self.assertEqual(compile_db.main(["--check", "-o", str(out)]), 1)
            self.assertEqual(compile_db.main(["-o", str(out)]), 0)
            self.assertEqual(out.read_text(), first)
            self.assertEqual(compile_db.main(["--check", "-o", str(out)]), 0)

    @unittest.skipUnless(CLANGD, "clangd not installed")
    def test_clangd_parses_small_file(self):
        sdk = compile_db.paths()[0]
        if not (sdk / "target/include").is_dir(): self.skipTest("PS5 payload SDK not installed (make setup)")
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "compile_commands.json").write_text(compile_db.render(compile_db.commands()))
            result = subprocess.run([CLANGD, f"--compile-commands-dir={tmp}", "--check=src/playtime_display.c",
                                     "--check-locations=false"], cwd=ROOT, capture_output=True, text=True, timeout=300)
        self.assertIn("All checks completed, 0 errors", result.stderr, result.stderr[-3000:])


if __name__ == "__main__":
    unittest.main()
