"""Start-up order of src/main.c (integration, docs/DOWNLOADS.md section 2):
Lapy /data grant (native app only) -> download_prepare_root (private root
selection and /download0 -> /data migration) -> runtime return arguments ->
screen. Without a grant the private root stays the legacy /download0 root.
main.c is built as the interactive payload and as the native app (-Dmain)
against the real app_paths.c and runtime_launch.c; ASan + UBSan."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
SESSION = '0f1e2d3c-4b5a-4987-8a6b-5c4d3e2f1a0b'
FLAGS = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
         '-fno-sanitize-recover=undefined']


class MainStartupTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        work = Path(cls.tmp.name)
        (work / 'build_info.h').write_text('#define PS5PCGL_BUILD_ID "test"\n#define PS5PCGL_SDK_VERSION "v0.44"\n'
                                           '#define PS5PCGL_LOG_HOST ""\n#define PS5PCGL_LOG_PORT 9022\n#define PS5PCGL_DIAG_SELFTEST 0\n'
                                           '#define PS5PCGL_SCREEN_ENABLED 1\n#define PS5PCGL_INTERACTIVE 1\n'
                                           '#define PS5PCGL_SCREEN_SECONDS 20\n#define PS5PCGL_PERF_PROBE 0\n')
        include = ['-I', str(work), '-I', str(ROOT / 'src')]
        common = []
        for name in ['app_paths.c', 'runtime_launch.c', 'runtime_prospero.c', 'memory_budget.c', 'i18n.c', 'i18n_plural.c', 'i18n_store.c',
                     'private_store.c', 'settings_platform.c', 'issue_report.c', 'storage_targets.c']:
            obj = work / (name + '.o')
            subprocess.run([*FLAGS, *include, '-c', str(ROOT / 'src' / name), '-o', str(obj)], check=True)
            common.append(str(obj))
        harness = work / 'harness.o'
        subprocess.run([*FLAGS, *include, '-c', str(ROOT / 'tests/main_startup_harness.c'), '-o', str(harness)], check=True)
        cls.programs = {}
        for flavour, defines in [('payload', []), ('native', ['-DPS5PCGL_NATIVE_APP=1'])]:
            main = work / f'main-{flavour}.o'
            subprocess.run([*FLAGS, *include, *defines, '-Dmain=ps5steam_main', '-Dissue_report_system_firmware=startup_firmware',
                            '-c', str(ROOT / 'src/main.c'), '-o', str(main)], check=True)
            program = work / f'startup-{flavour}'
            subprocess.run([*FLAGS, str(harness), str(main), *common, '-o', str(program)], check=True)
            cls.programs[flavour] = program

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_startup(self, flavour, lapy, *args, legacy_store=True, firmware="14420000", language=None):
        work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        legacy, data, app0 = work / 'download0' / 'ps5steam', work / 'data' / 'ps5steam', work / 'app0'
        (work / 'download0').mkdir()
        (work / 'data').mkdir()
        app0.mkdir()
        if legacy_store:
            legacy.mkdir(mode=0o700)
            (legacy / 'settings.bin').write_bytes(b'S' * 64)
            if language:
                (legacy / 'ui-lang.txt').write_text(language + '\n')
                (legacy / 'ui-lang.txt').chmod(0o600)
        out = subprocess.run([str(self.programs[flavour]), str(legacy), str(data), str(app0), lapy, *args], capture_output=True,
                             text=True, timeout=60, env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'STARTUP_FW': firmware})
        self.assertEqual(out.returncode, 0, out.stderr)
        return json.loads(out.stdout), legacy, data, app0

    def test_payload_keeps_the_legacy_root_and_never_asks_lapy(self):
        r, legacy, data, _ = self.run_startup('payload', 'ok')
        self.assertEqual(r['order'], ['diag_init', 'prepare_root', 'update_resume', 'runtime_recover', 'system_startup', 'base_start', 'video'])
        self.assertEqual((r['lapy_step'], r['granted'], r['root_kind']), (-1, 0, 0))
        self.assertEqual(r['root_at_video'], str(legacy))
        self.assertTrue((legacy / 'settings.bin').is_file())
        self.assertFalse(any(data.iterdir()) if data.exists() else False)

    def test_notification_shows_name_and_version_only(self):
        # 2026-12-13: "PS5 PC Game Launcher v<version>" (+ "Runtime <version>" with the private runtime), no build marker.
        r, _, _, _ = self.run_startup('payload', 'ok')
        self.assertEqual(r['notification'], 'PS5 PC Game Launcher v0.0.0-dev')
        r, _, _, _ = self.run_startup('native', 'ok')
        self.assertTrue(r['notification'].startswith('PS5 PC Game Launcher v0.0.0-dev'), r['notification'])
        self.assertNotIn('ELF', r['notification'])
        source = (ROOT / 'src/main.c').read_text()
        self.assertIn('"\\nRuntime " PS5PCGL_PRIVATE_RUNTIME_VERSION', source)
        self.assertIn('static volatile const char marker[] = "PS5 PC Game Launcher: ELF dziala! Build "', source)

    def test_base_job_gets_the_template_state_of_the_start_up_check(self):
        import os as _os
        _os.environ['STARTUP_TEMPLATE_BAD'] = '1'
        try:
            r, *_ = self.run_startup('native', 'ok')
        finally:
            del _os.environ['STARTUP_TEMPLATE_BAD']
        self.assertEqual((r['base_runtime'], r['base_template']), (1, 2))
        self.assertLess(r['order'].index('system_startup'), r['order'].index('base_start'))

    def test_payload_first_start_creates_the_legacy_root_0700(self):
        r, legacy, _, _ = self.run_startup('payload', 'ok', legacy_store=False)
        self.assertEqual(r['root_at_video'], str(legacy))
        self.assertTrue(legacy.is_dir())
        self.assertEqual(legacy.stat().st_mode & 0o777, 0o700)
        self.assertFalse(r['root_failed'])

    def test_native_grant_migrates_before_any_store_and_before_the_screen(self):
        r, legacy, data, app0 = self.run_startup('native', 'ok')
        self.assertEqual(r['order'], ['np_init', 'diag_init', 'kbd_preload', 'lapy', 'prepare_root', 'update_resume', 'loading', 'runtime_recover',
                                      'system_startup', 'base_start', 'video'])   # keyboard before the grant
        # O11 (1.4.5): the Wine base job right after the runtime selection, with the start-up check's states (it decides)
        self.assertEqual((r['base_runtime'], r['base_template']), (1, 0))
        self.assertEqual(r['resume_step'], r['prepare_step'] + 1)   # app update journal: right after the data root, before any worker
        self.assertEqual(r['helper'], str(app0 / 'lapy.elf'))
        self.assertEqual((r['granted'], r['root_kind']), (1, 1))
        self.assertEqual(r['root_at_video'], str(data))
        self.assertEqual((data / 'settings.bin').read_bytes(), b'S' * 64)

    def test_native_tile_return_exits_without_opening_a_display(self):
        r, *_ = self.run_startup('native', 'ok', 'from=prospero-win', f'session={SESSION}', 'home=1')
        self.assertEqual(r['order'][-1], 'exit_home')
        self.assertNotIn('loading', r['order'])
        self.assertNotIn('video', r['order'])

    def test_native_without_grant_keeps_download0(self):
        for mode in ['denied', 'data-hidden']:
            with self.subTest(mode=mode):
                r, legacy, data, _ = self.run_startup('native', mode)
                self.assertLess(r['lapy_step'], r['prepare_step'])
                self.assertLess(r['order'].index('update_resume'), r['order'].index('loading'))
                self.assertLess(r['order'].index('loading'), r['order'].index('runtime_recover'))
                self.assertEqual((r['granted'], r['root_kind']), (0, 0))
                self.assertEqual(r['root_at_video'], str(legacy))
                self.assertTrue((legacy / 'settings.bin').is_file())
                self.assertFalse((data / 'settings.bin').exists())

    def test_access_diagnostic_once_and_only_after_failure(self):
        for fw, expected in [('14000000', '14.00'), ('1442ffff', '14.42'), ('14ff0000', 'unknown'), ('0', 'unknown')]:
            r, *_ = self.run_startup('native', 'reset', firmware=fw, language='en')
            self.assertIn('helper did not respond', r['notification'])
            self.assertEqual(r['notification'].count('Lapy 201'), 1)
            self.assertIn('errno 54', r['notification'])
            self.assertIn('FW ' + expected, r['notification'])
            self.assertEqual(r['order'].count('access_failure'), 1)
        r, *_ = self.run_startup('native', 'reset', firmware='14430000', language='en')
        self.assertIn('does not support firmware 14.43 yet', r['notification'])
        self.assertNotIn('did not respond', r['notification'])
        r, *_ = self.run_startup('native', 'reset', language='pl')
        self.assertIn('Pomocnik nie odpowiedział', r['notification'])
        for mode, stage in [('missing', 200), ('timeout', 202), ('visible-only', 203)]:
            r, legacy, data, _ = self.run_startup('native', mode, language='en')
            self.assertIn('Lapy ' + str(stage), r['notification'])
            self.assertNotIn('did not respond', r['notification'])
            self.assertEqual(r['root_at_video'], str(legacy))
            self.assertFalse(data.exists())
            self.assertEqual(list(data.parent.iterdir()), [])
        r, *_ = self.run_startup('native', 'ok', firmware='15000000')
        self.assertNotIn('Lapy', r['notification'])
        self.assertNotIn('access_failure', r['order'])

    def test_runtime_return_arguments_reach_the_bridge_before_the_screen(self):
        for flavour in ['payload', 'native']:
            with self.subTest(flavour=flavour):
                r, *_ = self.run_startup(flavour, 'ok', 'from=prospero-win', f'session={SESSION}', 'exit=3')
                self.assertLess(r['prepare_step'], r['return_step'])
                self.assertLess(r['return_step'], r['video_step'])
                self.assertEqual((r['session'], r['has_exit'], r['exit']), (SESSION, 1, 3))
                r, *_ = self.run_startup(flavour, 'ok', 'from=prospero-win', f'session={SESSION}', 'exit=unknown')
                self.assertEqual((r['return_step'] >= 0, r['has_exit']), (True, 0))

    def test_tile_launch_arguments_reach_the_bridge_before_the_screen(self):
        """psfwd tile: --launch steam:<appid> [--exit-after-game] -> ui_bridge_net_set_launch; malformed -> runtime.failed 850 only."""
        for flavour in ['payload', 'native']:
            with self.subTest(flavour=flavour):
                r, *_ = self.run_startup(flavour, 'ok', '--launch', 'steam:220', '--exit-after-game')
                self.assertLess(r['prepare_step'], r['launch_step'])
                self.assertLess(r['launch_step'], r['video_step'])
                self.assertEqual((r['launch_appid'], r['launch_exit'], r['launch_bad']), (220, 1, 0))
                # 2026-12-13: any provider's <key>:<local id>; a Steam id keeps the provider bits clear.
                r, *_ = self.run_startup(flavour, 'ok', '--launch=steam:268435455')
                self.assertEqual((r['launch_appid'], r['launch_exit']), (268435455, 0))
                r, *_ = self.run_startup(flavour, 'ok', '--launch', 'epic:5', '--exit-after-game')
                self.assertEqual((r['launch_appid'], r['launch_exit']), ((1 << 28) | 5, 1))
        for args in [['--launch', 'steam:0'], ['--launch', 'steam:0220'], ['--launch', 'steam:4294967295'], ['--launch', 'xbox:5'], ['--launch']]:
            with self.subTest(args=args):
                r, *_ = self.run_startup('payload', 'ok', *args)
                self.assertEqual((r['launch_step'], r['launch_bad']), (-1, 1))
                self.assertIn('video', r['order'])
        r, *_ = self.run_startup('payload', 'ok', 'from=prospero-win', f'session={SESSION}', 'exit=0')
        self.assertEqual((r['launch_step'], r['launch_bad']), (-1, 0))

    def test_other_arguments_are_not_a_runtime_return(self):
        for args in [[], ['--launch', 'steam:220'], [f'session={SESSION}', 'exit=0'], ['from=other']]:
            with self.subTest(args=args):
                r, *_ = self.run_startup('payload', 'ok', *args)
                self.assertEqual(r['return_step'], -1)
                self.assertNotIn('set_return', r['order'])


    def test_update_resume_and_runtime_recovery_reach_the_settings_and_restart_follows_the_teardown(self):
        # 2026-12-13 review: the resume result and the runtime state (recovery before the selection) go to system_update; a
        # requested restart calls LoadExec only after the screen returned (its teardown stopped the workers).
        os.environ['STARTUP_RESUME'] = '-21'
        try:
            r, _, _, _ = self.run_startup('payload', 'ok')
        finally:
            del os.environ['STARTUP_RESUME']
        self.assertEqual((r['startup_resume'], r['startup_runtime'], r['restart_calls']), (-21, 1, 0))
        os.environ['STARTUP_RESTART'] = '1'
        try:
            r, _, _, _ = self.run_startup('payload', 'ok')
        finally:
            del os.environ['STARTUP_RESTART']
        self.assertEqual(r['order'][-2:], ['video', 'restart'])
        self.assertEqual(r['restart_calls'], 1)

if __name__ == '__main__':
    unittest.main()
