"""Epic launch arguments for prospero-win and EOS detection (src/epic_launch.c)."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
PARSERS = ROOT / "third_party/prospero-win-parsers/src"  # pinned runtime parser: pw_wine_launch_split
(OK, INVALID, APP_NAME, ACCOUNT, SANDBOX, LOCALE, EXCHANGE, CANCELLED, COMMAND, OVT_PATH, DEPLOYMENT, TOO_LONG,
 TOO_MANY_WORDS) = range(13)
WORDS_MAX = 31
F_DROPPED, F_UNSAFE, F_OVT, F_DEPLOY = 1, 2, 4, 8
SDK64, SDK32, BOOT, PAIR, EAC, TRUNC = 1, 2, 4, 8, 16, 32
ACCOUNT_ID = "0123456789abcdef0123456789ABCDEF"
CODE = "a1b2c3d4e5f60718293a4b5c6d7e8f90"
BASE = {"app": "Sugar", "account": ACCOUNT_ID, "name": "Gracz Testowy", "locale": "pl", "sandbox": "d5241c76f178492ea1540fce45616757"}


def kv(params):
    return [f"{k}={v}" for k, v in params.items() if v is not None]


class EpicLaunchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.work = Path(cls.tmp.name)
        cls.harness = cls.work / "epic_launch_harness"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=undefined", "-DEPIC_LAUNCH_TEST_WIPE_HOOK=epic_test_wipe_hook", "-I", str(ROOT / "src"),
                        "-I", str(PARSERS), str(ROOT / "tests/epic_launch_harness.c"), str(ROOT / "src/epic_launch.c"), str(ROOT / "src/i18n.c"), str(ROOT / "src/i18n_plural.c"), str(ROOT / "src/app_paths.c"), str(ROOT / "src/memory_budget.c"),
                        str(PARSERS / "pw_wine_launch.c"), "-o", str(cls.harness)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_harness(self, *args):
        result = subprocess.run([str(self.harness), *map(str, args)], capture_output=True, text=True, timeout=60,
                                env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0:detect_stack_use_after_return=1"})
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def build(self, code=CODE, **over):
        params = {**BASE, **over}
        return self.run_harness("build", *kv(params), *([f"code={code}"] if code is not None else []))

    def prepare(self, fake="ok", fcode=None, **over):
        params = {**BASE, **over}
        return self.run_harness("prepare", *kv(params), f"fake={fake}", *([f"fcode={fcode}"] if fcode else []))

    def assert_failed(self, r, rc):
        self.assertEqual(r["rc"], rc)
        self.assertEqual((r["zero"], r["arguments"], r["length"], r["flags"], r["words"]), (1, "", 0, 0, 0))
        self.assertNotEqual(r["text"], "")

    def assert_runtime_argv(self, r):
        """The runtime splitter accepts the line and sees exactly r["words"] words."""
        self.assertIsNotNone(r["split"])
        self.assertEqual(len(r["split"]), r["words"])
        self.assertLessEqual(r["words"], WORDS_MAX)

    # Argument building --------------------------------------------------------------------------------------
    def test_full_line_order_matches_legendary(self):
        r = self.build(cmd="  -nosplash ", extra="-dx11", ovt="C:\\users\\prospero\\AppData\\Local\\Temp\\ps5pcgl-1.ovt",
                       deploy="abc123", profile=" -windowed ")
        self.assertEqual(r["rc"], OK)
        self.assertEqual(r["arguments"],
                         "-nosplash -dx11 -AUTH_LOGIN=unused -AUTH_PASSWORD=" + CODE + " -AUTH_TYPE=exchangecode -epicapp=Sugar "
                         "-epicenv=Prod -epicovt=\"C:\\users\\prospero\\AppData\\Local\\Temp\\ps5pcgl-1.ovt\" -EpicPortal "
                         "-epicusername=\"Gracz Testowy\" -epicuserid=" + ACCOUNT_ID + " -epiclocale=pl "
                         "-epicsandboxid=d5241c76f178492ea1540fce45616757 -epicdeploymentid=abc123 -windowed")
        self.assertEqual((r["flags"], r["length"], r["strlen"], r["check"]), (F_OVT | F_DEPLOY, len(r["arguments"].encode()), r["length"], 0))
        # What the game receives after pw_wine_launch_split: quotes removed, one word per option.
        self.assert_runtime_argv(r)
        self.assertEqual(r["split"], ["-nosplash", "-dx11", "-AUTH_LOGIN=unused", "-AUTH_PASSWORD=" + CODE, "-AUTH_TYPE=exchangecode",
                                      "-epicapp=Sugar", "-epicenv=Prod", "-epicovt=C:\\users\\prospero\\AppData\\Local\\Temp\\ps5pcgl-1.ovt",
                                      "-EpicPortal", "-epicusername=Gracz Testowy", "-epicuserid=" + ACCOUNT_ID, "-epiclocale=pl",
                                      "-epicsandboxid=d5241c76f178492ea1540fce45616757", "-epicdeploymentid=abc123", "-windowed"])

    def test_minimal_line_without_optional_parts(self):
        r = self.build(name=None, locale=None)
        self.assertEqual(r["rc"], OK)
        self.assertEqual(r["arguments"],
                         "-AUTH_LOGIN=unused -AUTH_PASSWORD=" + CODE + " -AUTH_TYPE=exchangecode -epicapp=Sugar -epicenv=Prod "
                         "-EpicPortal -epicuserid=" + ACCOUNT_ID + " -epiclocale=en -epicsandboxid=d5241c76f178492ea1540fce45616757")
        self.assertEqual(r["flags"], 0)
        self.assertEqual(self.build(name="", locale="", cmd="", extra="   ", ovt="", deploy="", profile="")["arguments"], r["arguments"])

    def test_display_name_quoted_utf8_and_unsafe_names_dropped(self):
        r = self.build(name="Zażółć Gęślą")
        self.assertEqual(r["rc"], OK)
        self.assertIn(" -epicusername=\"Zażółć Gęślą\" ", r["arguments"])
        self.assertEqual(r["check"], 0)
        for bad in ["Ev\"il", "x" * 97, "tab\there", "\x7fdel"]:
            r = self.build(name=bad)
            self.assertEqual((r["rc"], r["flags"]), (OK, F_UNSAFE), bad)
            self.assertNotIn("-epicusername", r["arguments"])
            self.assertEqual(r["check"], 0)
        self.assertEqual(self.build(name="x" * 96)["flags"], 0)

    def test_manifest_command_with_quotes_kept_verbatim(self):
        r = self.build(cmd='-map "Level One" -log')
        self.assertEqual(r["rc"], OK)
        self.assertTrue(r["arguments"].startswith('-map "Level One" -log -AUTH_LOGIN=unused '))

    def test_invalid_free_text_rejected(self):
        for key in ["cmd", "extra", "profile"]:
            self.assert_failed(self.build(**{key: 'odd "quote'}), COMMAND)
            self.assert_failed(self.build(**{key: "new\nline"}), COMMAND)
        self.assert_failed(self.build(cmd="a\udcffb"), COMMAND)  # raw 0xFF byte via surrogateescape

    def test_field_validation(self):
        cases = [({"app": None}, INVALID), ({"account": None}, INVALID), ({"sandbox": None}, INVALID),
                 ({"app": ""}, APP_NAME), ({"app": "bad name"}, APP_NAME), ({"app": "a=b"}, APP_NAME), ({"app": "x" * 129}, APP_NAME),
                 ({"account": ACCOUNT_ID[:31]}, ACCOUNT), ({"account": ACCOUNT_ID + "0"}, ACCOUNT), ({"account": "g" * 32}, ACCOUNT),
                 ({"sandbox": "ns ns"}, SANDBOX), ({"locale": "pl PL"}, LOCALE), ({"locale": "x" * 16}, LOCALE),
                 ({"deploy": "a\"b"}, DEPLOYMENT), ({"ovt": "C:\\a\"b.ovt"}, OVT_PATH), ({"ovt": "C:\\" + "a" * 258}, OVT_PATH)]
        for over, rc in cases:
            self.assert_failed(self.build(**over), rc)
        self.assertEqual(self.build(app="x" * 128, locale="en-US")["rc"], OK)
        self.assertEqual(self.build(name=None, ovt="C:\\" + "a" * 257)["rc"], OK)
        self.assertEqual(self.build(app="Fortnite.Test_1-2")["rc"], OK)

    def test_exchange_code_validation(self):
        self.assert_failed(self.build(code=None), EXCHANGE)
        self.assert_failed(self.build(code=""), EXCHANGE)
        self.assert_failed(self.build(code="abc def"), EXCHANGE)
        self.assert_failed(self.build(code="abc\"def"), EXCHANGE)
        self.assert_failed(self.build(code="a" * 128), EXCHANGE)
        self.assertEqual(self.build(code="a" * 127)["rc"], OK)

    def test_null_params(self):
        self.assert_failed(self.run_harness("build", "nullparams=1", f"code={CODE}"), INVALID)

    # 512-byte limit ------------------------------------------------------------------------------------------
    def fixed_length(self, **over):
        r = self.build(name=None, **over)
        self.assertEqual(r["rc"], OK)
        return r["length"]

    def test_limit_exact_and_username_dropped(self):
        base = self.fixed_length()
        pad = 512 - base - 1  # " " + cmd
        r = self.build(name=None, cmd="x" * pad)
        self.assertEqual((r["rc"], r["length"], r["check"]), (OK, 512, 0))
        self.assert_failed(self.build(name=None, cmd="x" * (pad + 1)), TOO_LONG)
        # With a display name that no longer fits: the name is dropped, not the game.
        r = self.build(cmd="x" * pad)
        self.assertEqual((r["rc"], r["flags"], r["length"]), (OK, F_DROPPED, 512))
        self.assertNotIn("epicusername", r["arguments"])
        self.assertNotIn("Gracz", r["arguments"])
        # Name fits exactly.
        name_part = len(' -epicusername="Gracz Testowy"')
        r = self.build(cmd="x" * (pad - name_part))
        self.assertEqual((r["rc"], r["flags"], r["length"]), (OK, 0, 512))
        self.assert_failed(self.build(cmd="x" * (pad + 1)), TOO_LONG)

    def test_limit_counts_utf8_bytes_and_profile(self):
        base = self.fixed_length()
        room = 512 - base - 1
        r = self.build(name=None, profile="ż" * (room // 2))
        self.assertEqual(r["rc"], OK)
        self.assertLessEqual(r["length"], 512)
        self.assert_failed(self.build(name=None, profile="ż" * (room // 2 + 1)), TOO_LONG)
        self.assert_failed(self.build(name=None, cmd="y" * 600), TOO_LONG)

    # Exchange acquisition and secret wiping -------------------------------------------------------------------
    def test_prepare_ok_wipes_code_buffer(self):
        r = self.prepare()
        self.assertEqual(r["rc"], OK)
        self.assertIn("-AUTH_PASSWORD=0123456789abcdef0123456789abcdef ", r["arguments"])
        self.assertEqual((r["fake_calls"], r["hook_calls"], r["hook_zero"], r["hook_same"]), (1, 1, 1, 1))

    def test_prepare_failures_wipe_everything(self):
        r = self.prepare("fail")
        self.assert_failed(r, EXCHANGE)
        self.assertEqual((r["fake_calls"], r["hook_zero"], r["hook_same"]), (1, 1, 1))
        r = self.prepare("nonul")
        self.assert_failed(r, EXCHANGE)
        self.assertEqual((r["hook_zero"], r["hook_same"]), (1, 1))
        r = self.prepare("cancel_during")
        self.assert_failed(r, CANCELLED)
        self.assertEqual((r["fake_calls"], r["hook_zero"]), (1, 1))

    def test_prepare_does_not_burn_code_on_bad_input(self):
        for over, rc in [({"account": "nothex"}, ACCOUNT), ({"cmd": 'a "b'}, COMMAND), ({"app": None}, INVALID)]:
            r = self.prepare(**over)
            self.assert_failed(r, rc)
            self.assertEqual((r["fake_calls"], r["hook_calls"]), (0, 0))
        r = self.prepare("cancel_before")
        self.assert_failed(r, CANCELLED)
        self.assertEqual(r["fake_calls"], 0)
        self.assert_failed(self.run_harness("prepare", *kv(BASE), "nofn=1"), INVALID)
        self.assert_failed(self.run_harness("prepare", *kv(BASE), "token="), INVALID)

    def test_prepare_rejects_bad_code_from_callback(self):
        r = self.run_harness("prepare", *kv(BASE), "fake=ok", "fcode=bad code")
        self.assert_failed(r, EXCHANGE)
        self.assertEqual(r["hook_zero"], 1)

    def test_too_long_line_does_not_burn_code(self):
        # Pre-flight with a 32-byte placeholder: the single-use code is never requested.
        r = self.prepare(name=None, cmd="z" * 480)
        self.assert_failed(r, TOO_LONG)
        self.assertEqual((r["fake_calls"], r["hook_calls"]), (0, 0))
        r = self.prepare(name=None, cmd=" ".join(["-w"] * 30))
        self.assert_failed(r, TOO_MANY_WORDS)
        self.assertEqual(r["fake_calls"], 0)

    def test_too_long_after_exchange_is_wiped(self):
        # Fits with a 32-byte code, not with the (unusually long) code the callback returns.
        base = self.fixed_length()
        cmd = "z" * (512 - base - 1)
        self.assertEqual(self.prepare(name=None, cmd=cmd)["rc"], OK)
        r = self.prepare(name=None, cmd=cmd, fcode="b" * 33)
        self.assert_failed(r, TOO_LONG)
        self.assertEqual((r["fake_calls"], r["hook_zero"], r["hook_same"]), (1, 1, 1))

    # Runtime word limit (PW_WINE_LAUNCH_WORDS) ---------------------------------------------------------------
    def test_word_limit_drops_name_then_fails(self):
        fixed = self.build(name=None)["words"]
        room = WORDS_MAX - fixed
        r = self.build(name=None, cmd=" ".join(["-w"] * room))
        self.assertEqual((r["rc"], r["words"]), (OK, WORDS_MAX))
        self.assert_runtime_argv(r)
        self.assert_failed(self.build(name=None, cmd=" ".join(["-w"] * (room + 1))), TOO_MANY_WORDS)
        # The quoted name is one word: it fits with room - 1 extra words, is dropped with room.
        r = self.build(cmd=" ".join(["-w"] * (room - 1)))
        self.assertEqual((r["rc"], r["flags"], r["words"]), (OK, 0, WORDS_MAX))
        self.assertIn("-epicusername=Gracz Testowy", r["split"])
        r = self.build(cmd=" ".join(["-w"] * room))
        self.assertEqual((r["rc"], r["flags"], r["words"]), (OK, F_DROPPED, WORDS_MAX))
        self.assertNotIn("Gracz", r["arguments"])
        self.assert_failed(self.build(profile=" ".join(["-p"] * (room + 1))), TOO_MANY_WORDS)
        # Quoted groups in free text count as one word each.
        r = self.build(name=None, cmd=" ".join(['"a b"'] * room))
        self.assertEqual((r["rc"], r["words"]), (OK, WORDS_MAX))
        self.assert_runtime_argv(r)

    def test_count_words_matches_runtime_splitter(self):
        for line in ["", "   ", "a", " a  b ", '"a b" c', 'x"a b"y z', '""', '"" ""', 'a""b', '-k="v w" -j', "ż ó", 'a\\" b"']:
            r = self.run_harness("words", line)
            self.assertIsNotNone(r["split"], line)
            self.assertEqual(r["count"], len(r["split"]), line)

    def test_backslash_name_and_path_reach_game_verbatim(self):
        # The runtime splitter has no escapes: a trailing backslash stays inside the word (Wine re-quotes argv).
        r = self.build(name="Ann\\", ovt="C:\\Temp dir\\x.ovt")
        self.assertEqual(r["rc"], OK)
        self.assert_runtime_argv(r)
        self.assertIn("-epicusername=Ann\\", r["split"])
        self.assertIn("-epicovt=C:\\Temp dir\\x.ovt", r["split"])

    def test_args_wipe(self):
        self.assertEqual(self.run_harness("wipe"), {"zero": 1})

    # EOS detection -------------------------------------------------------------------------------------------
    def test_eos_name_flags(self):
        r = self.run_harness("names", "Engine/Binaries/ThirdParty/EOSSDK/EOSSDK-Win64-Shipping.dll", "eossdk-win32-shipping.DLL",
                             "EOSBootstrapper.exe", "Bin\\EOSBootstrapperTool.EXE", "EasyAntiCheat/EasyAntiCheat_EOS_Setup.exe",
                             "EOSSDK-Win64-Shipping.dll.bak", "game.exe", "eosbootstrapper.ini", "")
        self.assertEqual(r, [SDK64, SDK32, BOOT, BOOT, EAC, 0, 0, 0, 0])

    def test_eos_paths_and_bootstrap_pair(self):
        files = ["Trine4/trine4.exe", "Trine4/trine4_game.exe", "Trine4/data.fbq"]
        self.assertEqual(self.run_harness("paths", "Trine4\\Trine4.exe", *files), {"flags": PAIR, "required": 1})
        self.assertEqual(self.run_harness("paths", "./Trine4/Trine4.exe", *files), {"flags": PAIR, "required": 1})
        self.assertEqual(self.run_harness("paths", "Other/Trine4.exe", *files), {"flags": 0, "required": 0})
        self.assertEqual(self.run_harness("paths", "Trine4/trine4_game.exe", *files), {"flags": 0, "required": 0})
        self.assertEqual(self.run_harness("paths", "-", "a/EOSSDK-Win64-Shipping.dll", "b.exe"), {"flags": SDK64, "required": 1})
        self.assertEqual(self.run_harness("paths", "-"), {"flags": 0, "required": 0})

    def test_eos_scan_dir(self):
        root = Path(tempfile.mkdtemp(dir=self.work))
        (root / "Game/Binaries/Win64").mkdir(parents=True)
        (root / "Game/Binaries/Win64/Game-Win64-Shipping.exe").write_bytes(b"MZ")
        (root / "Engine/Binaries/ThirdParty/EOSSDK").mkdir(parents=True)
        self.assertEqual(self.run_harness("scan", root), {"flags": 0, "required": 0})
        (root / "Engine/Binaries/ThirdParty/EOSSDK/EOSSDK-Win64-Shipping.dll").write_bytes(b"MZ")
        (root / "Bin").mkdir()
        (root / "Bin/Game.exe").write_bytes(b"MZ")
        (root / "Bin/GAME_game.EXE").write_bytes(b"MZ")
        self.assertEqual(self.run_harness("scan", root, "Bin\\Game.exe"), {"flags": SDK64 | PAIR, "required": 1})
        self.assertEqual(self.run_harness("scan", str(root) + "/", "Bin/Game.exe")["flags"], SDK64 | PAIR)
        # Directories with EOS names and symlinks do not count; symlinked dirs are not followed.
        (root / "EOSBootstrapper.exe").mkdir()
        outside = Path(tempfile.mkdtemp(dir=self.work))
        (outside / "EOSSDK-Win32-Shipping.dll").write_bytes(b"MZ")
        (root / "link").symlink_to(outside)
        (root / "EOSSDK-Win32-Shipping.dll").symlink_to(outside / "EOSSDK-Win32-Shipping.dll")
        self.assertEqual(self.run_harness("scan", root)["flags"], SDK64)

    def test_eos_scan_depth_limit_and_errors(self):
        root = Path(tempfile.mkdtemp(dir=self.work))
        deep = root
        for i in range(9):
            deep = deep / f"d{i}"
        deep.mkdir(parents=True)
        (deep / "EOSSDK-Win64-Shipping.dll").write_bytes(b"MZ")
        self.assertEqual(self.run_harness("scan", root)["flags"], TRUNC)
        self.assertEqual(self.run_harness("scan", root / "missing")["flags"], -1)
        (root / "file").write_bytes(b"")
        self.assertEqual(self.run_harness("scan", root / "file")["flags"], -1)
        # A symlinked game root is refused, not followed.
        (root / "rootlink").symlink_to(root / "d0")
        self.assertEqual(self.run_harness("scan", root / "rootlink")["flags"], -1)
        self.assertEqual(self.run_harness("scan", "")["flags"], -1)

    def test_eos_scan_entry_limit_and_long_paths(self):
        root = Path(tempfile.mkdtemp(dir=self.work))
        fd = os.open(root, os.O_RDONLY)
        try:  # 6 x 200-byte names: > 1024-byte scan path (and host PATH_MAX), built with dir fds
            for _ in range(6):
                os.mkdir("n" * 200, dir_fd=fd)
                nfd = os.open("n" * 200, os.O_RDONLY, dir_fd=fd); os.close(fd); fd = nfd
            os.close(os.open("EOSSDK-Win64-Shipping.dll", os.O_WRONLY | os.O_CREAT, 0o600, dir_fd=fd))
        finally:
            os.close(fd)
        self.assertEqual(self.run_harness("scan", root)["flags"], TRUNC)


if __name__ == "__main__":
    unittest.main()
