"""Ustawienia "Runtime" / "Aktualizacja aplikacji" jobs (src/system_update.c, docs/NIGHT_PLAN_2026-12-13.md row 2): one worker,
one job at a time, progress, cancel, the runtime selection after an install, error classes, install / rollback / restart;
runtime_fetch_*, app_update_* and the runtime selection are fakes (tests/system_update_harness.c), ASan/UBSan and TSan."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
FLAGS = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-pthread', '-DSYSTEM_UPDATE_TEST', '-DPS5PCGL_STEAM_ONLINE=1', '-I', str(ROOT / 'src')]
SOURCES = [str(ROOT / 'tests/system_update_harness.c'), str(ROOT / 'src/system_update.c')]


class SystemUpdateTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.programs = {}
        for name, san in [('asan', ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined']), ('tsan', ['-fsanitize=thread'])]:
            program = Path(cls.tmp.name) / name
            subprocess.run([*FLAGS, *san, *SOURCES, '-o', str(program)], check=True)
            cls.programs[name] = program

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_program(self, name):
        r = subprocess.run([str(self.programs[name])], capture_output=True, text=True, timeout=120,
                           env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'TSAN_OPTIONS': 'halt_on_error=1'})
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        self.assertIn('"system_update":true', r.stdout)

    def test_jobs_progress_cancel_selection_errors_install_rollback_restart(self):
        self.run_program('asan')

    def test_worker_and_ui_thread_are_race_free_under_thread_sanitizer(self):
        self.run_program('tsan')

    def test_module_header_and_no_catalogue_texts_on_the_worker(self):
        text = (ROOT / 'src/system_update.c').read_text()
        self.assertTrue(text.startswith('/* SPDX-License-Identifier: GPL-3.0-or-later */\n/* Module(install): '))
        self.assertNotIn('i18n_text', text)
        self.assertNotIn('I18N_FORMAT', text)


if __name__ == '__main__':
    unittest.main()
