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
TITLE = 'd723b84b743c81a1d341bd0c8d2ce2c9575d8ad8a8350c37bbea22fe439ae824'
HOST = '11d336f865af767354932a490eb514ae988f72fbaf741771147e38b340919c8b'
CHILD = 'e8502b204fc1d830a7337e8dda7cb5f9a684d79342cf0db468bfe4ab505d75ed'
SERVER = 'x86_64-unix/wineserver.prx'
NTDLL = 'x86_64-unix/ntdll.prx'
WIN32U = 'x86_64-unix/win32u.prx'
MODULES = {
    SERVER: ('28f366344c8bb2f1cf2d6132869fa2b3f165633534ab483d8595e4230e4eb77d', 804331),
    WIN32U: ('6d133a74f77dbe0d853ec49d8aea2a299f148a5bc4ebdd0a9ac50ceb5d21c02a', 2461586),
    NTDLL: ('098e09fa3945eaf22528f7f020650550ffe81c113dc13a4b0c005ebb2abe3705', 902882),
    NTDLL + '.elf': ('cfa5e171d1001ef836228c683a0e482ea0cf0f602e52ad205fce93a4199d50e6', 1022404),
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
        self.assertEqual([p['file'][:4] for p in entries[first-1:first+10]],
                         ['0133', '0134', '0135', '0136', '0137', '0138', '0139', '0140', '0141', '0142', '0143'])
        for item in entries[first:first+10]:
            patch = PATCHES / item['file']
            self.assertEqual(item['sha256'], hashlib.sha256(patch.read_bytes()).hexdigest())
            self.assertEqual(item['capabilities'], [])
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS], {
            WIN32U: '1fb7a97a340250b3a5e9fe2ee237faaee8326749222b45c5817b81e2f50dcb45',
            SERVER: 'aa27f657d870d49adfd30a04ab5b2b81d946cd3b74758f8bd0d6ffea5930c3d6',
            NTDLL: 'e7fb9256517ac6d4684780a3f8d5275cfbf732bce4714374f8ce0f2dd62b4a3d',
            NTDLL + '.elf': 'cecff1b7abf07cfb631bedf626f074d41d78e4bce34da5ba0a08967252ac5e02',
        })
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS]['patches'], 292)
        self.assertIn('299 patches, d60ff5cb', wine['checks']['runtime_' + VERSION]['wine_series'])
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
                if name.endswith('/win32u.prx'):
                    self.assertIn(b'BeamNG present family=%u graphics=%u status=%d', data)
                if name.endswith('/wineserver.prx'):
                    self.assertIn(b'anonymous fds=%u views=%u view_kib=%llu', data)
                    self.assertIn(b'watch usb=%u entries=%u turns=%u', data)
                if name == 'pw.bin':
                    self.assertIn(b'PW_CEF renderer=%u direct_kib=%llu limit_refused=%u system_refused=%u views=%lld', data)
                    self.assertIn(b'faults=%llu images=%llu views=%llu', data)
                    self.assertIn(b'PW_CEF frames_direct_kib=%zu status=%d', data)
                    self.assertIn(b'PW_CEF vk_filter=1', data)
                    self.assertIn(b'PW_CEF vm_mib=%llu decommits=%llu discards=%llu '
                                  b'reserve_failures=%llu missing=%llu', data)
                    self.assertIn(b'PW_CEF fixed_failed=%llu decommit_failed=%llu repair_failed=%llu', data)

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
                    if name == WIN32U:
                        # Wine 1297 changes the presentation queries. Keep checking both endpoints.
                        self.assertEqual(digest, '1fb7a97a340250b3a5e9fe2ee237faaee8326749222b45c5817b81e2f50dcb45')
                        self.assertEqual(digests[name], MODULES[WIN32U][0])
                    else:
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

    def test_rally_counts_live_views(self):
        """Keep the live view diagnostic separate from the conservative mapping estimate."""
        patch, = PATCHES.glob('0143-*.patch')
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            subprocess.run(['git', 'apply', '--whitespace=nowarn', '--include=wine/patches/*', str(patch)],
                           cwd=tmp, check=True)
            wine, = (work / 'wine/patches').glob('1299-*.patch')
            body = '\n'.join(line[1:] for line in wine.read_text().splitlines() if line.startswith((' ', '+')))
            header = ''
            for name in ('enum { VM_STAT_MMAP', 'static void register_view(', 'static void unregister_view('):
                start = body.index(name)
                header += body[start:body.index('\n}', start) + 2] + '\n'
            added = '\n'.join(line[1:] for line in patch.read_text().splitlines() if line.startswith((' ', '+')))
            start = added.index('enum { PW_CHILDREN_LIVE_VIEW_INDEX')
            header += added[start:added.index('\n}', start) + 2] + '\n'
            (work / 'views.h').write_text(header)
            exe = work / 'views'
            subprocess.run(['clang', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', tmp,
                            str(ROOT / 'tests/fixtures/runtime_build/beamng_views.c'), '-o', str(exe)], check=True)
            self.assertIn('BeamNG views: ok', subprocess.check_output([exe], text=True, timeout=15))

    def test_beamng_frame_and_section_lifetime(self):
        """Use the host allocation helper and the server's view attachment logic from the exported patch."""
        patch, = PATCHES.glob('0142-*.patch')
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            subprocess.run(['git', 'apply', '--whitespace=nowarn', '--include=native/pw_cef_frames.h',
                            '--include=wine/patches/*', str(patch)], cwd=tmp, check=True)
            wine, = (work / 'wine/patches').glob('1298-*.patch')
            text = '\n'.join(line[1:] for line in wine.read_text().splitlines() if line.startswith((' ', '+')))
            start = text.index('static int ps5_transient_section(')
            end = text.index('\n#endif', start)
            attach = text.index('        view->ps5_unpinned = mapping->ps5_unpinned;')
            stop = text.index('        view->committed', attach)
            self.assertIn('if (is_shm && data->ps5_unpinned)', text)
            self.assertIn('if (view->ps5_unpinned) ps5_note_view( view->size, 0 );', text)
            (work / 'section.h').write_text(text[start:end] +
                '\nstatic void attach(struct mapping *mapping, struct memory_view *view)\n{\n#ifdef __PROSPERO__\n' +
                text[attach:stop] + '}\n')
            exe = work / 'memory'
            subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', tmp,
                            str(ROOT / 'tests/fixtures/runtime_build/beamng_memory.c'), '-o', str(exe)], check=True)
            self.assertIn('BeamNG memory: ok', subprocess.check_output([exe], text=True, timeout=30))

    def test_write_watch_retry_and_decommit(self):
        """Exercise the actual Wine functions on both sides of 1295, without a Wine checkout."""
        patch, = PATCHES.glob('0140-*.patch')
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            subprocess.run(['git', 'apply', '--whitespace=nowarn', '--include=wine/patches/*', str(patch)],
                           cwd=tmp, check=True)
            wine, = (work / 'wine/patches').glob('1295-*.patch')
            lines = wine.read_text().splitlines()
            for baseline in (True, False):
                with self.subTest(baseline=baseline):
                    body = '\n'.join(line[1:] for line in lines if line.startswith((' ', '-' if baseline else '+')))

                    def function(signature):
                        start = body.index(signature + '(')
                        return body[start:body.index('\n}', start) + 2] + '\n'

                    (work / 'mapping.h').write_text(function('static inline void *counted_mmap') +
                                                    function('static inline int counted_mprotect'))
                    (work / 'fault.h').write_text(function('static NTSTATUS decommit_pages') +
                                                  function('NTSTATUS virtual_handle_fault'))
                    exe = work / 'fault'
                    subprocess.run(['clang', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', tmp,
                                    *(['-DBASELINE'] if baseline else []),
                                    str(ROOT / 'tests/fixtures/runtime_build/beamng_fault.c'), '-o', str(exe)], check=True)
                    log = subprocess.check_output([exe], text=True, timeout=15)
                    self.assertIn('retries=10000 writable=0' if baseline else 'retries=1 writable=1', log)
                    self.assertIn('BeamNG fault: ok', log)

    def test_unload_regression_checks_in_title_build(self):
        patch, = PATCHES.glob('0138-*.patch')
        added = '\n'.join(x[1:] for x in patch.read_text().splitlines() if x.startswith('+'))
        self.assertIn('if (!cef_budget && start.memory_stats', added)
        self.assertIn('pw_wine_dmem_discard(&dmem, at, span)', added)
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
