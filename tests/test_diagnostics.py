import copy
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import io

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
from diagnostics import Capture, decode_packet, summarize
import ps5


class DiagnosticsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="ps5steam-tests-")
        cls.directory = Path(cls.temp.name)
        cls.harness = cls.directory / "logger"
        cls.app = cls.directory / "app"
        common = ["/usr/bin/clang", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "src")]
        subprocess.run(common + [str(ROOT / "tests/diagnostics_harness.c"),
                       str(ROOT / "src/diagnostics.c"), "-o", str(cls.harness)], check=True)
        (cls.directory / "build_info.h").write_text(
            '#define PS5PCGL_BUILD_ID "abcdef123456"\n'
            '#define PS5PCGL_SDK_VERSION "v0.44"\n'
            '#define PS5PCGL_LOG_HOST ""\n'
            '#define PS5PCGL_LOG_PORT 9022\n'
            '#define PS5PCGL_DIAG_SELFTEST 1\n')
        subprocess.run(common + ["-I", str(cls.directory), str(ROOT / "src/main.c"),
                       str(ROOT / "src/diagnostics.c"), str(ROOT / "tests/notification_stub.c"),
                       "-o", str(cls.app)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def invoke(self, *args):
        output = subprocess.run([str(self.harness), *args], check=True, capture_output=True, timeout=5)
        return [decode_packet(line) for line in output.stdout.splitlines()]

    def records(self, values):
        return {v["seq"]: v for v in values}

    def test_native_logger_json_sequence_and_errno(self):
        values = self.invoke()
        self.assertEqual([v["seq"] for v in values], [1, 2, 3, 4])
        self.assertEqual([v["level"] for v in values], ["INFO", "WARN", "ERROR", "INFO"])
        self.assertEqual(len({v["run"] for v in values}), 1)
        self.assertTrue(all(v["elapsed_ms"] >= 0 for v in values))
        self.assertTrue(all(v["build"] == "abcdef123456" for v in values))
        self.assertTrue(all(not v["udp_enabled"] for v in values))

    def test_long_login_capture_stays_bounded_beyond_1000_events(self):
        value=self.invoke()[0]
        for seq in [1001,16384]:
            value['seq']=seq;self.assertEqual(decode_packet(json.dumps(value).encode())['seq'],seq)
        value['seq']=16385
        with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_game_data_capture_accepts_purge_results_and_refuses_unknown_codes(self):
        value=self.invoke()[0];value.update(event='game.data',result=2,error=78)
        self.assertEqual(decode_packet(json.dumps(value).encode())['error'],78)
        for code,count in [(0,0),(24,0),(1,-1),(10,1000001)]:
            value.update(result=code,error=count)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_navigation_event_contains_only_bounded_view_and_focus(self):
        value=self.invoke()[0];value.update(event='navigation.focus',result=9,error=11)
        self.assertEqual(decode_packet(json.dumps(value).encode())['error'],11)
        value.update(result=33,error=2)   # 1.4.3: NAV_SETTINGS_GROUP (32), NAV_HELP_PAGE (33)
        self.assertEqual(decode_packet(json.dumps(value).encode())['result'],33)
        for view,focus in [(64,0),(0,4096),(-1,0),(0,-1)]:
            value.update(result=view,error=focus)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_cover_diagnostics_accept_only_bounded_states_without_appids(self):
        value=self.invoke()[0];value.update(event='cover.result',result=2,error=5)
        self.assertEqual(decode_packet(json.dumps(value).encode())['result'],2)
        value.update(result=3,error=8);self.assertEqual(decode_packet(json.dumps(value).encode())['error'],8)
        for result,error in [(440,5),(2,8),(3,5),(3,100),(0,0)]:
            value.update(result=result,error=error)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_search_diagnostics_include_only_bounded_counts(self):
        value=self.invoke()[0];value.update(event='search.applied',result=20000,error=64)
        self.assertEqual(decode_packet(json.dumps(value).encode())['result'],20000)
        for result,error in [(20001,0),(1,65),(-1,0),(0,-1)]:
            value.update(result=result,error=error)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_sort_diagnostics_only_mode_and_bounded_count(self):
        value=self.invoke()[0];value.update(event='sort.applied',result=4,error=20000)
        self.assertEqual(decode_packet(json.dumps(value).encode())['result'],4)
        for result,error in [(0,0),(5,0),(1,20001),(1,-1)]:
            value.update(result=result,error=error)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_metadata_diagnostics_only_counts_stages_and_errno(self):
        value=self.invoke()[0]
        for event,result,error in [('loaded',20000,0),('saved',0,0),('cleared',0,0),('miss',1,0),('miss',2,0),('failed',3,28)]:
            value.update(event='metadata.'+event,level='WARN' if event=='failed' else 'INFO',result=result,error=error)
            self.assertEqual(decode_packet(json.dumps(value).encode())['result'],result)
        for event,result,error in [('loaded',20001,0),('saved',1,1),('cleared',1,0),('miss',3,0),('failed',0,1),('failed',4,1),('failed',1,0),('failed',1,4096)]:
            value.update(event='metadata.'+event,level='WARN' if event=='failed' else 'INFO',result=result,error=error)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_catalog_breakdown_accepts_only_field_codes_with_bounded_counts(self):
        value=self.invoke()[0]
        for result,error in [(1,51),(10,3),(50,49),(60,2),(67,49),(68,3),(24,0)]:
            value.update(event='catalog.breakdown',level='INFO',result=result,error=error)
            self.assertEqual(decode_packet(json.dumps(value).encode())['error'],error)
        for result,error in [(0,1),(7,1),(69,1),(1,-1),(1,20001),(62,76561198)]:   # unknown codes, negative or id-sized values
            value.update(event='catalog.breakdown',level='INFO',result=result,error=error)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_ui_sound_accepts_only_codes_with_an_sce_result(self):
        value=self.invoke()[0]
        for result,error in [(1,0),(2,-2145255422),(3,-2145255421),(4,-1),(5,0)]:
            value.update(event='ui.sound',level='INFO',result=result,error=error)
            self.assertEqual(decode_packet(json.dumps(value).encode())['result'],result)
        for result,error in [(0,0),(6,0),(1,1),(3,4096)]:   # unknown codes or positive values
            value.update(event='ui.sound',level='INFO',result=result,error=error)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_ui_lightbar_accepts_only_codes_with_reasons_counts_or_sce_results(self):
        value=self.invoke()[0]
        for result,error in [(1,-2145255422),(2,1),(2,3),(3,0),(3,1),(4,-1),(5,0),(5,1000000)]:
            value.update(event='ui.lightbar',level='INFO',result=result,error=error)
            self.assertEqual(decode_packet(json.dumps(value).encode())['result'],result)
        for result,error in [(0,0),(6,0),(1,0),(1,5),(2,0),(2,4),(3,2),(4,1),(5,-1),(5,1000001),(5,0xFF8800)]:   # unknown codes, a colour-sized value
            value.update(event='ui.lightbar',level='INFO',result=result,error=error)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())

    def test_performance_aggregates_are_bounded_and_C_events_match_receiver(self):
        value=self.invoke()[0]
        valid=[('memory',67108864,67108864),('memory',300000000,536870912),('released',0,536870912),('covers',2332800,12),('covers',64*180*270*4,64),('decoder',25165824,250000),('probe_size',20000,6980224),('probe_done',1000,0)]
        for event,result,error in valid:
            value.update(event='perf.'+event,result=result,error=error)
            self.assertEqual(decode_packet(json.dumps(value).encode())['result'],result)
        for event,result,error in [('memory',2,1),('memory',0,536870913),('covers',2332801,12),('covers',1,0),('covers',0,65),('decoder',25165825,0),('probe_size',337,0),('probe_page',-1,0)]:
            value.update(event='perf.'+event,result=result,error=error)
            with self.assertRaises(ValueError):decode_packet(json.dumps(value).encode())
        # Verify enum/table order, including events added after existing metadata.
        import re
        header=(ROOT/'src/diagnostics.h').read_text();names=re.findall(r'\bDIAG_[A-Z_]+\b',header.split('typedef enum {',1)[1].split('}',1)[0])
        table=re.findall(r'\{"([^" ]+)", "(?:INFO|WARN|ERROR)", [01]\}',(ROOT/'src/diagnostics.c').read_text())
        self.assertEqual(len(names),len(table))
        for name,event in zip(names,table):
            if name.startswith('DIAG_PERF_'):self.assertEqual(event,'perf.'+name[10:].lower())
            if name.startswith('DIAG_METADATA_'):self.assertEqual(event,'metadata.'+name[14:].lower())

    def test_distinct_run_identifiers(self):
        self.assertNotEqual(self.invoke()[0]["run"], self.invoke()[0]["run"])

    def test_concurrent_tls_and_ui_logs_remain_contiguous(self):
        values=self.invoke('', '9022', 'threads')
        self.assertEqual([v['seq'] for v in values],list(range(1,405)))
        self.assertEqual(sum(v['event']=='network.tls_seed_start' for v in values),400)

    def test_invalid_udp_target_falls_back_to_stdout(self):
        values = self.invoke("invalid-host", "9022")
        self.assertEqual(values[1]["event"], "logging.udp_unavailable")
        self.assertNotEqual(values[1]["error"], 0)
        self.assertEqual(values[-1]["event"], "app.exit")

    def test_actual_c_application_success_and_failure(self):
        for result, code, event in [("0", 0, "notification.ok"), ("-5", 1, "notification.failed")]:
            with self.subTest(result=result):
                p = subprocess.run([str(self.app)], capture_output=True, timeout=5,
                                   env={**os.environ, "PS5PCGL_TEST_NOTIFICATION_RESULT": result})
                self.assertEqual(p.returncode, code)
                values = [decode_packet(line) for line in p.stdout.splitlines()]
                self.assertEqual(values[-2]["event"], event)
                self.assertEqual(values[-2]["result"], int(result))
                summary = summarize(self.records(values))
                self.assertEqual(summary["outcome"], "success" if code == 0 else "application_error")
                self.assertEqual(summary["simulated_errors"], 1)
                self.assertEqual(summary["real_errors"], code)

    def test_udp_matches_stdout_byte_for_byte(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as receiver:
            receiver.bind(("127.0.0.1", 0))
            receiver.settimeout(2)
            p = subprocess.run([str(self.harness), "127.0.0.1", str(receiver.getsockname()[1])],
                               capture_output=True, check=True, timeout=5)
            datagrams = [receiver.recv(2048) for _ in range(4)]
        self.assertEqual(b"".join(datagrams), p.stdout)

    def test_receiver_rejects_extra_secret_fields(self):
        value = self.invoke()[0]
        value["refresh_token"] = "super-secret"
        with self.assertRaises(ValueError):
            decode_packet(json.dumps(value).encode())

    def test_receiver_rejects_malformed_and_oversized_data(self):
        for data in [b"x" * 769, b"not-json", b"[]", b"null", b"{}"]:
            with self.subTest(data=data[:10]), self.assertRaises((ValueError, UnicodeError)):
                decode_packet(data)

    def test_receiver_rejects_wrong_types_and_unknown_events(self):
        original = self.invoke()[0]
        for key, wrong in [("seq", True), ("seq", 0), ("event", "access_token"),
                           ("run", "hello\nworld"), ("simulated", 1), ("level", "ERROR")]:
            value = copy.deepcopy(original)
            value[key] = wrong
            with self.subTest(key=key, wrong=wrong), self.assertRaises(ValueError):
                decode_packet(json.dumps(value).encode())

    def test_summary_never_claims_success_without_start_exit_and_notification(self):
        values = self.invoke()
        self.assertEqual(summarize({})["outcome"], "no_app_logs")
        self.assertEqual(summarize(self.records(values[1:]))["outcome"], "partial_app_logs")
        self.assertEqual(summarize(self.records(values[:-1]))["outcome"], "partial_app_logs")
        self.assertEqual(summarize(self.records(values))["outcome"], "application_error")
        partial = self.records(values)
        del partial[2]
        self.assertEqual(summarize(partial)["missing_sequences"], [2])

    def test_capture_reordering_filtering_and_safe_disk_output(self):
        values = self.invoke()
        # Add a real success event, move exit to sequence 5.
        notify = copy.deepcopy(values[-1])
        notify.update(event="notification.ok", seq=4)
        values[-1]["seq"] = 5
        values.insert(-1, notify)
        with tempfile.TemporaryDirectory() as directory:
            with Capture(directory, "127.0.0.1", 0, "127.0.0.1", "abcdef123456") as capture:
                target = capture.socket.getsockname()
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sender:
                    sender.sendto(b'{"refresh_token":"super-secret"}', target)
                    for value in [values[4], values[2], values[2], values[1], values[0], values[3]]:
                        sender.sendto(json.dumps(value).encode(), target)
                result = capture.collect(1)
                self.assertEqual(result["outcome"], "success")
                self.assertEqual(result["rejected_packets"], 1)
                self.assertEqual(result["duplicate_packets"], 1)
                self.assertNotIn("super-secret", capture.path.read_text())
                self.assertTrue(capture.path.with_suffix(".summary.json").is_file())

    def test_pldmgr_upload_and_launch_without_remote_checksum_claim(self):
        self.exercise_pldmgr()

    def test_pldmgr_rejects_mismatched_remote_checksum(self):
        self.exercise_pldmgr(wrong_checksum=True)

    def exercise_pldmgr(self, wrong_checksum=False):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            payload = directory / "test.elf"
            payload.write_bytes(b"test-payload")
            manifest = {"build_id": "abcdef123456", "sha256": ps5.sha256(payload),
                        "source_sha256": {"test.elf": ps5.sha256(payload)}}
            (directory / "build-info.json").write_text(json.dumps(manifest))
            state = {"uploaded": False, "launched": False}
            traces = []
            def request(req, timeout):
                self.assertEqual(req.headers["X-pldmgr-request"], "1")
                path = req.full_url.split(":8084", 1)[1]
                if path == "/version":
                    data = b"0.6.3"
                elif path == "/list_payloads":
                    item = {"filename": "ps5pcgldiagabcdef123456.elf", "slot": "local/test"}
                    if wrong_checksum:
                        item["checksum"] = "0" * 64
                    data = json.dumps({"items": [item] if state["uploaded"] else []}).encode()
                elif path.startswith("/manage:upload?"):
                    self.assertEqual(req.get_method(), "POST")
                    self.assertEqual(req.data, payload.read_bytes())
                    self.assertIn("mode=new", path)
                    state["uploaded"] = True
                    data = b"OK"
                elif path == "/loadpayload:local%2Ftest":
                    self.assertEqual(req.get_method(), "POST")
                    state["launched"] = True
                    data = b"OK"
                else:
                    self.fail(path)
                return io.BytesIO(data)
            with patch.object(ps5, "ROOT", directory), patch.object(ps5, "DIST", directory), \
                 patch.object(ps5, "ELF", payload), patch.object(ps5, "verify"), \
                 patch.object(ps5.urllib.request, "urlopen", side_effect=request):
                if wrong_checksum:
                    with self.assertRaises(RuntimeError):
                        ps5.send_pldmgr("127.0.0.1", 8084)
                    self.assertFalse(state["launched"])
                else:
                    ps5.send_pldmgr("127.0.0.1", 8084, lambda event, **fields: traces.append((event, fields)))
                    self.assertTrue(state["launched"])
                    accepted = [fields for event, fields in traces if event == "pldmgr.upload.accepted"][0]
                    self.assertFalse(accepted["remote_checksum_verified"])


if __name__ == "__main__":
    unittest.main()
