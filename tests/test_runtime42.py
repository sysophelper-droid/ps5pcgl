# SPDX-License-Identifier: GPL-3.0-or-later
"""BeamNG #8. Check the exported CEF rules, the pinned host and the rollback pair."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / 'third_party/prospero-win/patches'
VERSION, PREVIOUS = '0.2.0-ps5pcgl.42', '0.2.0-ps5pcgl.41'
PACKAGE = ROOT / '.toolchain/runtime/package' / (VERSION + '-in-title')
TITLE = '62a3d648b05ea9a41aa7e92337c88075b93d8208d26abfa1c050d8c6cf513a66'
HOST = 'b3eeb18ef1a98574df199161bf77d4155a6cfc55293b300a0f1f1e940c5adfcf'


class Runtime42(unittest.TestCase):
    def test_title_only_pin_and_rollback(self):
        lock = json.loads((PATCHES.parent / 'UPSTREAM.json').read_text())
        fork, template = lock['fork'], lock['build']['template']
        current = fork['runtime_version'] == VERSION
        pinned = fork if current else fork['previous'][VERSION]
        old = fork['previous'][PREVIOUS]
        self.assertEqual(old['eboot_sha256'], '897ebdf82eead4747750c4c76295ad0a1b90d1ff2c519152db33ccb46f213636')
        self.assertEqual(pinned['eboot_sha256'], TITLE)
        self.assertEqual(pinned['child_loader_sha256'], old['child_loader_sha256'])
        self.assertEqual(template['zip_sha256'] if current else template['previous_zip_sha256'][VERSION],
                         '9a97b70c17ca3b1dd94fa8b727c691c914b850389b222ec09ddba06a9be891d5')
        patch, = PATCHES.glob('0133-*.patch')
        entries = fork['patches']
        index = [entry['file'] for entry in entries].index(patch.name)
        self.assertTrue(entries[index - 1]['file'].startswith('0132-'))
        self.assertEqual(entries[index]['sha256'], hashlib.sha256(patch.read_bytes()).hexdigest())
        self.assertEqual(entries[index]['capabilities'], [])

    @unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'in-title .42 not built')
    def test_shipped_host_and_loader(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        pkg = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['eboot_sha256'], TITLE)
        self.assertEqual(pkg['template_version'], VERSION)
        self.assertEqual(pkg['eboot_sha256'], HOST)
        with zipfile.ZipFile(PACKAGE / pkg['zip']) as archive:
            for name, digest in [('pw.bin', HOST), ('pw_child.elf', copy['fork']['child_loader_sha256'])]:
                data = archive.read(f'pw-{VERSION}/{name}')
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest)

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
