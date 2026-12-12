"""Exercise console retention against an isolated pldmgr API, never real hardware."""
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
from urllib.parse import parse_qs, urlparse

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import ps5


class PayloadRetentionTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.items = [{"filename": "other-project.elf", "slot": "local/unrelated"}]
        self.deleted = []
        self.maximum = 0
        self.version = b"0.6.3"
        self.delete_works = True
        for item in (patch.object(ps5, "ROOT", self.root), patch.object(ps5, "verify"),
                     patch.object(ps5.urllib.request, "urlopen", side_effect=self.request)):
            item.start()
            self.addCleanup(item.stop)

    def request(self, req, timeout):
        parsed = urlparse(req.full_url)
        query = parse_qs(parsed.query)
        if parsed.path == "/version":
            body = self.version
        elif parsed.path == "/list_payloads":
            body = json.dumps({"items": self.items}).encode()
        elif parsed.path == "/manage:upload":
            self.assertEqual(req.get_method(), "POST")
            filename = query["filename"][0]
            self.items.append({"filename": filename, "slot": "local/" + filename,
                               "checksum": ps5.hashlib.sha256(req.data).hexdigest()})
            self.maximum = max(self.maximum, len(self.ours()))
            body = b"OK"
        elif parsed.path.startswith("/loadpayload:"):
            self.assertEqual(req.get_method(), "POST")
            body = b"OK"
        elif parsed.path == "/manage:delete":
            self.assertEqual(req.get_method(), "POST")
            slot = query["slot"][0]
            item = next(x for x in self.items if x["slot"] == slot)
            # The immutable recovery copy must exist before any remote deletion.
            backup = self.root / ".toolchain/pldmgr-uploads" / item["filename"]
            self.assertEqual(ps5.sha256(backup), item["checksum"])
            self.deleted.append(slot)
            if self.delete_works:
                self.items.remove(item)
            body = b""  # Deletion is verified by listing, not an assumed response body.
        else:
            self.fail(parsed.path)
        return io.BytesIO(body)

    def ours(self):
        return [x for x in self.items if ps5.PLDMGR_OURS.fullmatch(x["filename"])]

    def send(self, number, prefix="ps5pcglupdate"):
        build = f"{number:012x}"
        artifact = self.root / "current.elf"
        artifact.write_bytes(f"payload {number}".encode())
        manifest = self.root / "manifest.json"
        manifest.write_text(json.dumps({"build_id": build, "sha256": ps5.sha256(artifact),
                                        "source_sha256": {"current.elf": ps5.sha256(artifact)}}))
        return ps5.send_pldmgr("console.test", 8084, artifact=artifact,
                               manifest_path=manifest, prefix=prefix)

    def finish(self, receipt):
        ps5.finish_pldmgr_upload("console.test", 8084, receipt, {
            "outcome": "success", "complete": True, "exit_code": 0,
            "build": receipt["build"]})

    def test_repeated_updates_keep_only_latest_two_without_transient_third(self):
        receipts = []
        for number in range(1, 7):
            receipt = self.send(number)
            self.finish(receipt)
            receipts.append(receipt)
        self.assertEqual(self.maximum, 2)
        self.assertEqual([x["filename"] for x in self.ours()],
                         [x["filename"] for x in receipts[-2:]])
        self.assertEqual(self.deleted, [x["slot"] for x in receipts[:-2]])
        self.assertTrue(all(Path(x["artifact"]).is_file() for x in receipts))
        self.assertIn({"filename": "other-project.elf", "slot": "local/unrelated"}, self.items)

    def test_diagnostic_installer_and_update_share_the_same_limit(self):
        for number, prefix in enumerate(("ps5pcgldiag", "ps5pcglinstall", "ps5pcglupdate"), 1):
            self.finish(self.send(number, prefix))
        self.assertEqual(self.maximum, 2)
        self.assertEqual(len(self.deleted), 1)

    def test_unverified_runs_block_third_upload(self):
        self.send(1)
        self.send(2)
        with self.assertRaisesRegex(RuntimeError, "limit reached"):
            self.send(3)
        self.assertEqual(len(self.ours()), 2)
        self.assertFalse(self.deleted)

    def test_wrong_build_or_failed_exit_cannot_confirm_completion(self):
        receipt = self.send(1)
        success = {"outcome": "success", "complete": True, "exit_code": 0, "build": receipt["build"]}
        for field, value in (("outcome", "timeout"), ("complete", False),
                             ("exit_code", 1), ("build", "ffffffffffff")):
            with self.subTest(field=field), self.assertRaises(RuntimeError):
                ps5.finish_pldmgr_upload("console.test", 8084, receipt, {**success, field: value})
        self.assertFalse(self.deleted)

    def test_unfinished_oldest_does_not_evict_a_newer_completed_version(self):
        self.send(1)
        self.finish(self.send(2))
        with self.assertRaisesRegex(RuntimeError, "oldest run"):
            self.send(3)
        self.assertFalse(self.deleted)
        self.assertEqual(len(self.ours()), 2)

    def test_missing_or_corrupted_recovery_copy_blocks_deletion(self):
        receipt = self.send(1)
        self.finish(receipt)
        self.finish(self.send(2))
        Path(receipt["artifact"]).write_bytes(b"corrupted")
        with self.assertRaisesRegex(RuntimeError, "recovery artifact"):
            self.send(3)
        self.assertEqual(len(self.ours()), 2)
        self.assertFalse(self.deleted)

    def test_changed_remote_identity_blocks_deletion(self):
        self.finish(self.send(1))
        self.finish(self.send(2))
        self.ours()[0]["checksum"] = "0" * 64
        with self.assertRaisesRegex(RuntimeError, "identity changed"):
            self.send(3)
        self.assertFalse(self.deleted)

    def test_untracked_versions_are_not_silently_deleted(self):
        for number in (1, 2):
            filename = f"ps5steamupdate{number:012x}.elf"
            self.items.append({"filename": filename, "slot": "local/" + filename})
        with self.assertRaisesRegex(RuntimeError, "untracked"):
            self.send(3)
        self.assertFalse(self.deleted)

    def test_runs_uploaded_before_the_rename_count_and_are_pruned(self):
        """Item 67: "ps5steam..." uploads of earlier builds stay ours (same two-version limit, same ledger)."""
        self.finish(self.send(1, "ps5steamupdate"))
        self.finish(self.send(2, "ps5steamdiag"))
        self.finish(self.send(3))
        self.assertEqual(self.maximum, 2)
        self.assertEqual(self.deleted, ["local/ps5steamupdate000000000001.elf"])
        self.assertEqual(sorted(x["filename"] for x in self.ours()),
                         ["ps5pcglupdate000000000003.elf", "ps5steamdiag000000000002.elf"])

    def test_unsuccessful_delete_does_not_allow_third_upload(self):
        self.finish(self.send(1))
        self.finish(self.send(2))
        self.delete_works = False
        with self.assertRaisesRegex(RuntimeError, "still listed"):
            self.send(3)
        self.assertEqual(len(self.ours()), 2)

    def test_user_removed_versions_do_not_block_new_upload(self):
        self.finish(self.send(1))
        self.finish(self.send(2))
        self.items = [x for x in self.items if x not in self.ours()]
        self.finish(self.send(3))
        self.assertEqual(len(self.ours()), 1)
        self.assertFalse(self.deleted)

    def test_unrecognized_prefix_cannot_bypass_retention(self):
        with self.assertRaisesRegex(RuntimeError, "tracked PS5 PC Game Launcher prefix"):
            self.send(1, "untracked")
        self.assertFalse(self.ours())

    def test_bigger_than_confirmed_upload_is_reported_and_keeps_the_limit(self):
        # The eight-file updater (lapy.elf, psfwd/) outgrows the largest upload
        # confirmed on the console; it is still sent, under the same retention.
        events = []
        trace = lambda name, **fields: events.append((name, fields))
        with patch.object(ps5, "PLDMGR_CONFIRMED_BYTES", len(b"payload 1")), \
             patch("builtins.print") as printed:
            for number in (1, 22, 333):
                build = f"{number:012x}"
                artifact = self.root / "current.elf"
                artifact.write_bytes(f"payload {number}".encode())
                manifest = self.root / "manifest.json"
                manifest.write_text(json.dumps({"build_id": build, "sha256": ps5.sha256(artifact),
                                                "source_sha256": {"current.elf": ps5.sha256(artifact)}}))
                self.finish(ps5.send_pldmgr("console.test", 8084, trace=trace, artifact=artifact,
                                            manifest_path=manifest, prefix="ps5pcglupdate"))
        sizes = [fields for name, fields in events if name == "pldmgr.upload.size"]
        self.assertEqual([x["within_confirmed"] for x in sizes], [True, False, False])
        self.assertEqual([x["bytes"] for x in sizes], [9, 10, 11])
        self.assertEqual(sum("FTP" in str(call) for call in printed.call_args_list), 2)
        self.assertEqual(self.maximum, 2)
        self.assertEqual(len(self.deleted), 1)
        self.assertLess([n for n, _ in events].index("pldmgr.upload.size"), [n for n, _ in events].index("pldmgr.upload.start"))

    def test_interrupted_upload_is_not_launched(self):
        original = self.request
        def drop(req, timeout):
            if urlparse(req.full_url).path == "/manage:upload":
                raise ConnectionResetError("closed")
            return original(req, timeout)
        with patch.object(ps5.urllib.request, "urlopen", side_effect=drop):
            with self.assertRaisesRegex(RuntimeError, "DEPLOYMENT.md"):
                self.send(1)
        self.assertFalse(self.ours())
        ledger = self.root / ".toolchain/pldmgr-uploads/ledger.json"
        self.assertFalse(ledger.exists())

    def test_unsupported_manager_version_blocks_mutations(self):
        self.version = b"0.7.0"
        with self.assertRaises(RuntimeError):
            self.send(1)
        self.assertFalse(self.ours())
        self.assertFalse(self.deleted)


if __name__ == "__main__":
    unittest.main()
