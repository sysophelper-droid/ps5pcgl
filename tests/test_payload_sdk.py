"""The SDK of what elfldr and pldmgr start knows every supported kernel (issues #22, #23, #24, #26)."""
import json
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import ps5  # noqa: E402

LOCK = json.loads((ROOT / "toolchain.lock.json").read_text())["payload_sdk"]
PW = json.loads((ROOT / "third_party/prospero-win/UPSTREAM.json").read_text())
OLD_ROOTVNODE = 0x314B510   # 13.60, the last one of SDK v0.42-v0.44


class PayloadSdkTests(unittest.TestCase):
    def test_one_revision_for_the_host_and_the_container(self):
        self.assertEqual(PW["build"]["lapy"]["sdk"], {k: LOCK[k] for k in ("repository", "revision")})
        self.assertRegex(LOCK["revision"], r"^[0-9a-f]{40}$")
        for firmware in ("13.60", "14.00", "14.10", "14.20", "14.22", "14.23", "14.40", "14.42"):
            self.assertIn(firmware, LOCK["firmware"])

    def test_check_refuses_a_payload_with_the_old_crt(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "payload.elf"
            path.write_bytes(b"\x7fELF" + struct.pack("<I", OLD_ROOTVNODE))
            with self.assertRaisesRegex(RuntimeError, "14.42"):
                ps5.check_payload(path)
            path.write_bytes(path.read_bytes() + struct.pack("<I", int(LOCK["rootvnode_offset"], 16)))
            ps5.check_payload(path)

    def test_every_payload_build_uses_it_and_is_checked(self):
        source = (ROOT / "scripts/native_app.py").read_text()
        self.assertNotIn('ps5.run([ps5.SDK / "bin/prospero-clang"', source)
        self.assertEqual(source.count("ps5.payload_clang("), source.count("ps5.check_payload("))
        script = (ROOT / "docker/runtime/build-title.sh").read_text()
        self.assertIn('child_loader "$tree" "$dist"', script)
        self.assertIn("sdk=$(payload_sdk_ready)\n    fetch /work/prospero-win", script)

    def test_built_helper(self):
        path = ps5.TOOLS / "runtime/lapy/PPSA99587/lapy.elf"
        if not path.is_file():
            self.skipTest("no local Lapy build")
        self.assertEqual(ps5.sha256(path), PW["build"]["lapy"]["helper_sha256"])
        ps5.check_payload(path)

    def test_release_child_loader(self):
        version = PW["fork"]["runtime_version"]
        path = ROOT / f"dist/release/runtime-{version}/ps5pcgl-runtime-{version}.zip"
        if not path.is_file():
            self.skipTest("no local runtime release")
        with zipfile.ZipFile(path) as archive, tempfile.TemporaryDirectory() as directory:
            name = next(n for n in archive.namelist() if n.endswith("pw_child.elf"))
            loader = Path(archive.extract(name, directory))
            self.assertEqual(ps5.sha256(loader), PW["fork"]["child_loader_sha256"])
            ps5.check_payload(loader)


if __name__ == "__main__":
    unittest.main()
