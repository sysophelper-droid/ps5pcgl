"""Host coverage of the GitHub issue URL and the settings it may disclose."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from urllib.parse import parse_qs, quote, urlsplit

ROOT = Path(__file__).resolve().parent.parent


class IssueReportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.work.cleanup)
        cls.program = Path(cls.work.name) / "issue-report"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-I", ROOT / "src",
                        ROOT / "tests/issue_report_harness.c", ROOT / "src/issue_report.c", "-o", cls.program], check=True)

    def report(self, mode=1, consent=0, cap=1201, store=0, target=1, name="Synthetic game"):
        result = subprocess.run([self.program, *map(str, (mode, consent, cap, store, target)), name],
                                capture_output=True, text=True, check=True, timeout=15)
        flag, url = result.stdout.splitlines()
        self.assertLess(len(url), cap)
        if int(flag) == -1:
            self.assertEqual(url, "")
            return int(flag), url, {}
        u = urlsplit(url)
        self.assertEqual((u.scheme, u.netloc, u.path, u.fragment),
                         ("https", "github.com", "/sysophelper-droid/ps5pcgl/issues/new", ""))
        query = parse_qs(u.query, keep_blank_values=True, strict_parsing=True, errors="strict")
        self.assertTrue(all(len(v) == 1 for v in query.values()))
        return int(flag), url, {k: v[0] for k, v in query.items()}

    def test_false_by_default_and_explicit_consent_encodes_utf8(self):
        title = 'Żółć &?+#=% ~_-. 世界'
        off, url, fields = self.report(name=title)
        self.assertEqual(off, 0)
        self.assertEqual(fields["game"], "")
        self.assertEqual(fields["title"], "[Game] Game problem")
        self.assertNotIn(quote(title, safe=""), url)
        on, url, fields = self.report(consent=1, name=title)
        self.assertEqual(on, 2)
        self.assertEqual(fields["game"], title)
        self.assertEqual(fields["title"], "[Game] Game problem - " + title)
        self.assertIn("game=" + quote(title, safe=""), url)
        self.assertEqual(fields["result"], "Works with problems")
        self.assertEqual(self.report(mode=2)[2]["result"], "Works")

    def test_generic_title_is_tried_before_profile_is_omitted(self):
        _, url, full = self.report(consent=1)
        flags, _, fields = self.report(consent=1, cap=len(url))
        self.assertEqual(flags, 2)
        self.assertEqual(fields, {**full, "title": "[Game] Game problem"})

    def test_maximum_encoded_game_name_preserves_location_and_codes(self):
        title = "界" * 85 + "!"  # 256 UTF-8 bytes, each of which requires percent encoding.
        for consent in (0, 1):
            with self.subTest(consent=consent):
                flags, url, fields = self.report(mode=7, consent=consent, store=1, name=title)
                self.assertEqual(flags, 3 if consent else 0)
                self.assertLessEqual(len(url), 1200)
                self.assertEqual(fields["game"], title if consent else "")
                self.assertEqual(fields["title"], "[Game] Game problem")
                self.assertEqual(fields["store"], "Epic Games Store")
                self.assertEqual(fields["location"], "Internal storage")
                self.assertEqual(fields["codes"], "stage=8 error=10 outcome=4 session=8")
                self.assertEqual(fields["console"], "PS5 Pro")
                if consent:
                    self.assertEqual(fields["profile"], "profile omitted — add it by hand")
                else:
                    self.assertIn("WineD3D env renderer: Vulkan", fields["profile"])
                    self.assertNotIn(quote(title, safe=""), url)

    def test_bounded_profile_fallback_with_no_name_and_impossible_capacity(self):
        flags, url, fields = self.report(cap=400)
        self.assertEqual(flags, 1)
        self.assertEqual(fields["profile"], "profile omitted — add it by hand")
        self.assertEqual(fields["game"], "")
        self.assertEqual(fields.pop("console"), "PS5 Pro")
        flags, shorter, without_console = self.report(cap=len(url))
        self.assertEqual(flags, 1)
        self.assertEqual(without_console, fields)
        self.assertEqual(self.report(cap=len(shorter)), (-1, "", {}))

    def test_actual_profile_projection_survives_fuzzed_private_strings(self):
        _, _, fields = self.report(mode=9, store=2, target=33)
        expected = {"Graphics: WineD3D Vulkan", "FPS cap: 40", "Overlay: On", "Input: DualSense",
                    "Resolution: 3840x2160", "Refresh: 120 Hz", "Environment overrides: 3", "Wine log: Custom channels",
                    "DXVK: 3.1.1", "Native D3DX: On", "Game fixes: Off"}
        self.assertTrue(expected.issubset(fields["profile"].splitlines()))
        self.assertEqual(fields["location"], "M.2")
        self.assertEqual(fields["console"], "PS5 Pro")
        self.assertRegex(fields["codes"], r"^stage=\d+ error=\d+ outcome=\d+ session=\d+$")
        shared = "\n".join(fields.values())
        for forbidden in ("SyntheticCredential", "SecretFolder", "192.0.2.123", "private-user", "76561198012345678",
                          "game-name-from-a-path.exe", "+reg", "DXVK_SECRET", "VK_LAYER_PATH"):
            self.assertNotIn(forbidden, shared)

    def test_unsafe_title_and_unrecognized_values_are_left_for_manual_entry(self):
        for name in ("/mnt/usb0/test", "C:\\Games\\Test", "x@example.invalid", "host 192.0.2.123",
                     "2001:db8::1", "76561198012345678", "game-setup.EXE", "newline\nvalue", "X" * 257):
            with self.subTest(name=name):
                self.assertEqual(self.report(consent=1, name=name)[2]["game"], "")
        _, _, fields = self.report(mode=8, store=255, target=255)
        self.assertEqual(fields["runtime-version"], "—")
        self.assertTrue({"store", "location", "console", "codes"}.isdisjoint(fields))
        for target, label in ((16, "USB"), (23, "USB"), (32, "USB"), (1, "Internal storage"), (33, "M.2")):
            self.assertEqual(self.report(target=target)[2]["location"], label)

    def test_prefill_ids_and_dropdowns_match_the_github_yaml(self):
        # Ruby's standard library parses YAML on the same macOS host as the C test toolchain.
        def elements(template):
            path = ROOT / ".github/ISSUE_TEMPLATE" / template
            parsed = subprocess.check_output(["/usr/bin/ruby", "-ryaml", "-rjson", "-e",
                                              "puts JSON.generate(YAML.safe_load(File.read(ARGV[0])))", path], text=True)
            return {f["id"]: f for f in json.loads(parsed)["body"] if "id" in f}

        for mode, template in ((1, "game_report.yml"), (2, "game_report.yml"), (3, "bug_report.yml")):
            form = elements(template)
            game_only = {"game", "profile", "location", "store", "result"}
            for provider in range(4):
                _, _, fields = self.report(mode=mode, store=provider, consent=1, target=16 + provider)
                self.assertEqual(fields["template"], template)
                self.assertEqual(game_only & fields.keys(), set() if mode == 3 else game_only)
                for key in fields.keys() - {"template", "title"}:
                    self.assertIn(key, form)
                    if form[key]["type"] == "dropdown":
                        self.assertIn(fields[key], form[key]["attributes"]["options"])
            self.assertIn("app-version", form)
            self.assertIn("runtime-version", form)
            self.assertIn("console", form)
            self.assertIn("codes", form)
