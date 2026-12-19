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
TITLE = '473eb9a9397f6c53fdee69e1d37486b3253dd1ff4aaf5b459dabb6ea4fca7e9a'
HOST = '67f896b570069b51efc27993b44fb453a86581533ac469c36ac93f70be313c89'
CHILD = 'fb54ce50653ce1b474762994fa9f31b59b9fa2bef90111540d406dd308949289'
SERVER = 'x86_64-unix/wineserver.prx'
NTDLL = 'x86_64-unix/ntdll.prx'
MODULES = {
    SERVER: ('cb8d9ae07e371df3b82760c5bb5d3e4e187051e1f25f129ffbe442c0214160cb', 803163),
    NTDLL: ('ec578616511a7feadca408367b4107fe5b1fd3099dbc4e4c77e390f89599990f', 901586),
    NTDLL + '.elf': ('6beebe18f7263ff91dda7ba8d152121d47b688c662f210cbbe115120c6487fe0', 1022372),
}


class Runtime42(unittest.TestCase):
    def test_title_pin_and_rollback(self):
        lock = json.loads((PATCHES.parent / 'UPSTREAM.json').read_text())
        fork, template = lock['fork'], lock['build']['template']
        current = fork['runtime_version'] == VERSION
        pinned = fork if current else fork['previous'][VERSION]
        old = fork['previous'][PREVIOUS]
        self.assertEqual(old['eboot_sha256'], '897ebdf82eead4747750c4c76295ad0a1b90d1ff2c519152db33ccb46f213636')
        self.assertEqual(pinned['eboot_sha256'], TITLE)
        self.assertEqual(pinned['child_loader_sha256'], CHILD)
        self.assertEqual(old['child_loader_sha256'], 'b0f22107c99b6e5148d9e8191b6fb9af00e7e76eb42ec4ca024f535614ed262d')
        self.assertEqual(template['zip_sha256'] if current else template['previous_zip_sha256'][VERSION],
                         '9a97b70c17ca3b1dd94fa8b727c691c914b850389b222ec09ddba06a9be891d5')
        patch, = PATCHES.glob('0133-*.patch')
        entries = fork['patches']
        index = [entry['file'] for entry in entries].index(patch.name)
        self.assertTrue(entries[index - 1]['file'].startswith('0132-'))
        self.assertEqual(entries[index]['sha256'], hashlib.sha256(patch.read_bytes()).hexdigest())
        self.assertEqual(entries[index]['capabilities'], [])
        wine = lock['wine_ps5']
        first = next(i for i, p in enumerate(entries) if p['file'].startswith('0134-'))
        self.assertEqual([p['file'][:4] for p in entries[first-1:first+6]],
                         ['0133', '0134', '0135', '0136', '0137', '0138', '0139'])
        for item in entries[first:first+6]:
            patch = PATCHES / item['file']
            self.assertEqual(item['sha256'], hashlib.sha256(patch.read_bytes()).hexdigest())
            self.assertEqual(item['capabilities'], [])
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS], {
            SERVER: 'aa27f657d870d49adfd30a04ab5b2b81d946cd3b74758f8bd0d6ffea5930c3d6',
            NTDLL: 'e7fb9256517ac6d4684780a3f8d5275cfbf732bce4714374f8ce0f2dd62b4a3d',
            NTDLL + '.elf': 'cecff1b7abf07cfb631bedf626f074d41d78e4bce34da5ba0a08967252ac5e02',
        })
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS]['patches'], 292)
        self.assertIn('294 patches, c2934970', wine['checks']['runtime_' + VERSION]['wine_series'])
        if current:
            for name, (digest, size) in MODULES.items():
                self.assertEqual(wine['modules_sha256'][name], digest)
                self.assertEqual(wine['modules_size'][name], size)

    @unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'in-title .42 not built')
    def test_shipped_host_loader_and_server(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        pkg = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['eboot_sha256'], TITLE)
        self.assertEqual(pkg['template_version'], VERSION)
        self.assertEqual(pkg['eboot_sha256'], HOST)
        files = {'pw.bin': HOST, 'pw_child.elf': CHILD}
        for name, (digest, size) in MODULES.items():
            self.assertEqual(copy['wine_ps5']['modules_sha256'][name], digest)
            self.assertEqual(copy['wine_ps5']['modules_size'][name], size)
            rel = 'win/wine/lib/wine/' + name
            self.assertEqual(pkg['wine_modules'][rel], digest)
            files[rel] = digest
        with zipfile.ZipFile(PACKAGE / pkg['zip']) as archive:
            for name, digest in files.items():
                data = archive.read(f'pw-{VERSION}/{name}')
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest)
                if name in ('pw.bin', 'win/wine/lib/wine/' + NTDLL + '.elf'):
                    self.assertIn(b'__wine_ps5_try_memory_stats', data)
                if name == 'pw.bin':
                    self.assertIn(b'PW_CEF vm_mib=%llu decommits=%llu discards=%llu '
                                  b'reserve_failures=%llu missing=%llu', data)

    def test_beamng_vulkan_stack_matches_observed_startup(self):
        """Only reuse .40 startup evidence while the graphics stack still matches."""
        baseline = '0.2.0-ps5pcgl.40'
        runtime = ('x86_64-unix/libvulkan.prx', 'x86_64-unix/winevulkan.prx', 'x86_64-unix/win32u.prx',
                   'x86_64-windows/vulkan-1.dll', 'x86_64-windows/winevulkan.dll')
        system32 = ('vulkan-1.dll', 'winevulkan.dll', 'winevulkan.json')
        for version in (baseline, VERSION):
            folder = PACKAGE.parent / (version + '-in-title')
            kit = folder / f'ps5pcgl-runtime-{version}.zip'
            template = ROOT / 'dist/release' / f'runtime-{version}' / f'ps5pcgl-template-{version}.zip'
            if not kit.is_file() or not template.is_file():
                self.skipTest(f'no local runtime and template pair for {version}')
            digests = {}
            for archive, prefix, names in (
                (kit, f'pw-{version}/win/wine/lib/wine/', runtime),
                (template, f'runtime/template/{version}/drive_c/windows/system32/', system32),
            ):
                with zipfile.ZipFile(archive) as z:
                    for name in names:
                        digests[name] = hashlib.sha256(z.read(prefix + name)).hexdigest()
            if version == baseline:
                reference = digests
            else:
                for name, digest in reference.items():
                    self.assertEqual(digests[name], digest, f'{name} changed, revisit BeamNG Vulkan evidence')

    def run_memory_fixture(self, scenario):
        fork = ROOT / '.local/fork'
        if not (fork / 'wine/ps5/pw_wine_dmem.c').is_file():
            self.skipTest('requires the local scripts/fork.py checkout')
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / scenario
            subprocess.run(['clang', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', str(fork),
                            str(ROOT / 'tests/fixtures/runtime_build' / f'beamng_{scenario}.c'),
                            str(fork / 'wine/ps5/pw_wine_dmem.c'), '-o', str(exe)], check=True)
            self.assertIn(f'BeamNG {scenario}: ok', subprocess.check_output([exe], text=True, timeout=30))

    def test_freeroam_unload_under_sampling(self):
        self.run_memory_fixture('unload')

    def test_freeroam_decommit_with_competing_allocation(self):
        self.run_memory_fixture('remap')

    def test_unload_regression_checks_in_title_build(self):
        patch, = PATCHES.glob('0138-*.patch')
        added = '\n'.join(x[1:] for x in patch.read_text().splitlines() if x.startswith('+'))
        self.assertIn('if (!cef_budget && start.memory_stats', added)
        self.assertIn('pw_wine_dmem_discard(&dmem, at, piece)', added)
        self.assertIn('pw_wine_dmem_try_stats(&dm, &stats)', added)
        self.assertIn('test_pw_child_refusal', (ROOT / 'docker/runtime/build-title.sh').read_text())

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

    def test_beamng_renderer_scheduling(self):
        with tempfile.TemporaryDirectory() as tmp:
            for number, name in [('0081', 'wine/ps5/threads/pw_thread_priority.h'),
                                 ('0137', 'native/child/pw_renderer_sched.h')]:
                patch, = PATCHES.glob(number + '-*.patch')
                subprocess.run(['git', 'apply', '--whitespace=nowarn', '--include=' + name],
                               input=patch.read_bytes(), cwd=tmp, check=True)
            exe = Path(tmp) / 'sched'
            subprocess.run(['clang', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', tmp,
                            str(ROOT / 'tests/fixtures/cef_proxy/renderer_sched.c'), '-o', str(exe)], check=True)
            subprocess.run([exe], check=True, timeout=10)

    def test_native_pad_diagnostics_are_aggregate_and_scoped(self):
        patch, = PATCHES.glob('0136-*.patch')
        added = '\n'.join(line[1:] for line in patch.read_text().splitlines() if line.startswith('+'))
        self.assertIn('if (cef_budget > 0 && pad_status == PW_OK && tick % 300 == 0)', added)
        section = added.split('PS5LOG_LOG("PW_WINE64 pad_stats ', 1)[1].split(');', 1)[0]
        self.assertEqual(section.count('%llu'), 7)
        self.assertEqual([x.split()[0].rstrip(',') for x in section.split('pad.')[1:]],
                         ['polls', 'empty_reads', 'read_errors', 'connected_samples', 'fresh_samples',
                          'intercepted_samples', 'disconnected_samples'])

    def test_exported_diagnostics_and_guard(self):
        paths = ('src/pw_memory_guard.c', 'src/pw_memory_guard.h', 'native/pw_cef_budget.h', 'native/pw_log_redact.h',
                 'wine/ps5/children/pw_children_allow.h', 'wine/ps5/children/pw_children_budget.h',
                 'wine/ps5/children/pw_children_rules.h', 'tests/test_pw_cef_budget.c')
        with tempfile.TemporaryDirectory() as tmp:
            for patch in sorted(PATCHES.glob('*.patch')):
                if int(patch.name[:4]) > 139:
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
