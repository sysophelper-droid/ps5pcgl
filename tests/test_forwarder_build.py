"""Offline tests for the pinned Home tile forwarder build."""

import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import native_app


class ForwarderBuildTests(unittest.TestCase):
    def test_patched_launcher_replies(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            native_app.prepare_forwarder(work)
            harness = work / "launcher-test"
            subprocess.run(["/usr/bin/clang", "-std=gnu11", "-Wall", "-Wextra",
                            "-Werror", "-I", work, ROOT / "tests/forwarder_launcher_harness.c",
                            "-o", harness], check=True)
            subprocess.run([harness], check=True, timeout=10)

    def test_tile_never_ends_its_process(self):
        # A title process that returns or calls exit() shows CE-108255-1; the tile leaves through LoadExec("exit").
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            native_app.prepare_forwarder(work)
            source = (work / "forwarder/src/main.c").read_text()
            main = source[source.index("int main(void)"):]
            self.assertNotIn("return 0;", main)
            self.assertNotIn("exit(1)", source)
            self.assertIn('sceSystemServiceLoadExec("exit", NULL);', source)
            self.assertIn("        leave();\n", main)

    def test_patched_inputs_are_reproducible(self):
        upstream = json.loads((native_app.PSFWD / "UPSTREAM.json").read_text())
        with tempfile.TemporaryDirectory() as tmp:
            first, second = Path(tmp) / "first", Path(tmp) / "second"
            result = native_app.prepare_forwarder(first)
            self.assertEqual(native_app.prepare_forwarder(second), result)
            revision, inputs = result
            self.assertEqual(revision, upstream["revision"])
            self.assertEqual(set(inputs), {
                *[name for name in upstream["files_sha256"] if name.startswith("src-upstream/")],
                *upstream["patches_sha256"],
            })
            first_files = {p.relative_to(first): hashlib.sha256(p.read_bytes()).hexdigest()
                           for p in first.rglob("*") if p.is_file()}
            second_files = {p.relative_to(second): hashlib.sha256(p.read_bytes()).hexdigest()
                            for p in second.rglob("*") if p.is_file()}
            self.assertEqual(first_files, second_files)
            self.assertNotEqual(first_files[Path("launcher/launcher.c")], inputs["src-upstream/launcher/launcher.c"])
            for name, digest in upstream["files_sha256"].items():
                self.assertEqual(native_app.ps5.sha256(native_app.PSFWD / name), digest, name)

    def test_changed_source_or_patch_is_rejected_before_application(self):
        with tempfile.TemporaryDirectory() as tmp:
            vendor = Path(tmp) / "vendor"
            shutil.copytree(native_app.PSFWD, vendor)
            launcher = vendor / "src-upstream/launcher/launcher.c"
            first_patch = sorted((vendor / "patches").glob("*.patch"))[0]
            with patch.object(native_app, "PSFWD", vendor):
                for source in (launcher, first_patch):
                    with self.subTest(source=source.name):
                        original = source.read_bytes()
                        source.write_bytes(original + b"\n")
                        output = Path(tmp) / "out"
                        with self.assertRaisesRegex(RuntimeError, r"Forwarder SHA-256:"):
                            native_app.prepare_forwarder(output)
                        self.assertFalse(output.exists())
                        source.write_bytes(original)


if __name__ == "__main__":
    unittest.main()
