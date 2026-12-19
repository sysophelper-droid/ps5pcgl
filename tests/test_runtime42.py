# SPDX-License-Identifier: GPL-3.0-or-later
"""BeamNG #8. Test the exported candidate without a local fork or a release lock."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / 'third_party/prospero-win/patches'


class Runtime42(unittest.TestCase):
    def test_filtered_stderr_and_renderer_reader(self):
        patch, = PATCHES.glob('0133-*.patch')
        text = patch.read_text()
        self.assertNotIn('diff --git a/wine/', text)
        self.assertIn('forward_stderr.cef_only = cef_budget > 0;', text)
        self.assertLess(text.index('status = capture_fd(2, &forward_stderr)'),
                        text.index('!status && !setenv("PS5PCGL_CEF_DIAG", "1", 1)'))
        self.assertIn('if (forward->cef_only)', text)
        self.assertIn('pw_children_run_cef_stderr(buffer, line + 1, pw_diagnostics_log);', text)
        self.assertIn('pw_cef_stderr(&cef_session, &cef_stderr, line, size, log);', text)
        self.assertIn('if (child->cef_role == PW_CEF_RENDERER) pw_cef_report(&cef_session, &child->cef_log, child->cef_id, raw, say);', text)
        self.assertIn('say("PW_CEF suppressed=%u", __atomic_load_n(&cef_session.suppressed', text)
        self.assertIn('pw_cef_census_reason(ready, census ? &server : NULL)', text)
        self.assertIn('PW_CEF census=%u reason=%u version=%u', text)
        self.assertIn('file_refusals=%u files=%d running=%u max=%u', text)

    def test_exported_diagnostics_and_guard(self):
        paths = ('src/pw_memory_guard.c', 'src/pw_memory_guard.h', 'native/pw_cef_budget.h', 'native/pw_log_redact.h',
                 'wine/ps5/children/pw_children_allow.h', 'wine/ps5/children/pw_children_budget.h',
                 'wine/ps5/children/pw_children_rules.h', 'tests/test_pw_cef_budget.c')
        with tempfile.TemporaryDirectory() as tmp:
            for patch in sorted(PATCHES.glob('*.patch')):
                if int(patch.name[:4]) > 133:
                    break
                data = patch.read_bytes()
                if any(f'diff --git a/{path} '.encode() in data for path in paths):
                    subprocess.run(['git', 'apply', '--whitespace=nowarn', *['--include=' + path for path in paths]],
                                   input=data, cwd=tmp, check=True)
            exe = Path(tmp) / 'cef'
            subprocess.run(['clang', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', 'tests/test_pw_cef_budget.c',
                            'src/pw_memory_guard.c', '-o', str(exe)], cwd=tmp, check=True)
            self.assertIn('pw_cef_budget: ok', subprocess.check_output([exe], text=True, timeout=30))
