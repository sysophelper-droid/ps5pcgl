# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime .41 candidate. Exercise the exported rules without a release lock or a console."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / 'third_party/prospero-win/patches'


def patch(number):
    path, = PATCHES.glob(f'{number:04d}-*.patch')
    return path.read_text()


class Runtime41(unittest.TestCase):
    def test_scoped_profile_and_wine_patch(self):
        setup = patch(130)
        self.assertIn('wine/patches/1283-ntdll-ps5-cef-helper-high-area.patch', setup)
        self.assertIn('pw_cef_profile(launch.executable, helpers, budget, setenv)', setup)
        self.assertIn('pw_cef_max_running(run.cef_budget, ps5.max_value)', setup)
        self.assertIn('ps5_role() == PW_CHILDREN_CHILD && pw_children_switch_on( getenv( PW_CEF_BUDGET_ENV ) )', setup)
        self.assertIn('PW_CEF_RESERVE ok=%u', setup)
        self.assertNotIn('diff --git a/wine/ps5/children/pw_children_budget.h', setup + patch(131) + patch(132))
        self.assertIn('PW_CEF_RESERVE ok=%u', (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text())

    def test_shutdown_and_log_wiring(self):
        lifecycle = patch(131) + patch(132)
        changes = patch(132).splitlines()
        added = '\n'.join(line[1:] for line in changes if line.startswith('+'))
        removed = '\n'.join(line[1:] for line in changes if line.startswith('-'))
        for word in ('pw_cef_frame_limit(marks.no_frame_ms)', 'cef_budget ? swapchain_flips',
                     'pw_cef_loop_expired(now_ns()'):
            self.assertIn(word, removed)
            self.assertNotIn(word, added)
        for word in ('pw_cef_wait_exit(&cef_leaving, usleep)', 'pw_cef_finish_exit(&cef_leaving)',
                     'pw_children_run_cef_active(children_census ? &server : NULL)', 'PW_CEF census=0',
                     'pw_cef_frames(content_frames, game_frame, swapchain_frame)', 'pw_cef_loop_tick(&cef_watch',
                     'pw_cef_watch_poll(&cef_watch', 'if (action == PW_CEF_FALLBACK)',
                     'pw_cef_stop_lock(&child->send_lock, sleep_ms)', 'left=%u stop_drops=%u'):
            self.assertIn(word, added)
        self.assertIn('if (cef_budget) say_exit(1, "_exit")', lifecycle)
        events = [line for line in lifecycle.splitlines() if line.startswith('+') and '"PW_CEF ' in line]
        self.assertTrue(events)
        for line in events:
            self.assertNotIn('%s', line)
        self.assertIn('test_pw_children_run" --cef', (ROOT / 'docker/runtime/build-title.sh').read_text())

    def test_exported_rules_under_sanitizers(self):
        # The rules, guard and both tests originate in the fork series. Replay only their hunks.
        paths = ('src/pw_memory_guard.c', 'src/pw_memory_guard.h', 'native/pw_cef_budget.h', 'wine/ps5/children/pw_children_allow.h',
                 'wine/ps5/children/pw_children_budget.h', 'wine/ps5/children/pw_children_rules.h',
                 'tests/test_pw_cef_budget.c', 'tests/test_pw_children_rules.c')
        with tempfile.TemporaryDirectory() as tmp:
            for p in sorted(PATCHES.glob('*.patch')):
                if int(p.name[:4]) > 132:
                    break
                data = p.read_bytes()
                if any(f'diff --git a/{path} '.encode() in data for path in paths):
                    subprocess.run(['git', 'apply', '--whitespace=nowarn', *['--include=' + path for path in paths]],
                                   input=data, cwd=tmp, check=True)
            for name in ('pw_cef_budget', 'pw_children_rules'):
                exe = Path(tmp) / name
                extra = ['src/pw_memory_guard.c', '-pthread'] if name == 'pw_cef_budget' else []
                subprocess.run(['clang', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                f'tests/test_{name}.c', *extra, '-o', str(exe)], cwd=tmp, check=True)
                self.assertIn(f'{name}: ok', subprocess.check_output([str(exe)], text=True, timeout=30))
