# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.31 (docs/RUNTIME_31.md): fork 0101 with Wine patch 1232, the next round for the C39 helper
processes and one privacy fix for every game. On the console (runtime .30, Antstream Arcade with PW_CHILDREN=1) helpers
ended "how=output-closed ... alive=1" and the title's stop counted only programs whose output was open, so a helper could
outlive the title (PS5_MihawkOS saw a kernel panic when a title closes while helpers still map its shared memory); the
renderer helper never created a section and stopped talking to the server after ~3.5 s; and the title logged the game's
whole argument line (Epic: -AUTH_PASSWORD's one-time exchange code, -epicusername, -epicuserid). Now: counts only for the
arguments and masked secret values in every forwarded line, helpers stopped and waited for on every way out, a section
probe at the hand-over, census version 2 (Wine 1232) with "idle" lines, a helper's section and descriptor counters, and
what native WoW64 readiness was made of. Only ntdll.prx/ntdll.prx.elf and wineserver.prx change among the Wine modules;
RADV, DXVK, VKD3D-Proton and the prefix are unchanged."""
import hashlib
import json
import re
import shutil
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
OUT = ROOT / '.toolchain/runtime'
FORK = ROOT / '.local/fork'
VERSION, PREVIOUS = '0.2.0-ps5steam.31', '0.2.0-ps5steam.30'
PATCH = '0101-ps5steam-helpers-end-before-the-title-a-section-prob.patch'
WINE_PATCH = 'wine/patches/1232-server-ntdll-ps5-count-how-helper-processes-use-the-title-s-sections-and-descriptors.patch'
FILES = ['Makefile', 'native/child/pw_child.c', 'native/pw_children_ps5.c', 'native/pw_children_ps5.h',
         'native/pw_children_run.c', 'native/pw_children_run.h', 'native/pw_log_redact.h', 'native/wine64_main.c',
         'tests/test_pw_children_budget.c', 'tests/test_pw_children_rules.c', 'tests/test_pw_children_run.c',
         'tests/test_pw_children_wire.c', 'tests/test_pw_log_redact.c', WINE_PATCH,
         'wine/ps5/children/pw_children_budget.h', 'wine/ps5/children/pw_children_rules.h',
         'wine/ps5/children/pw_children_wire.h', 'wine/ps5/pw_wine_dmem_ps5.c']
WINE_FILES = ['dlls/ntdll/unix/server.c', 'dlls/ntdll/unix/signal_x86_64.c', 'dlls/ntdll/unix/sync.c',
              'dlls/ntdll/unix/unix_private.h', 'dlls/ntdll/unix/virtual.c', 'server/handle.c', 'server/mapping.c',
              'server/request.c', 'server/thread.c', 'server/thread.h']
# .30's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('ca31374db0ef08ad4f991bbe8c5d4687866755f807bc8c5335a4f2f3e0c82a5f', 'c2a3e8bfa9693c873468c7663555628d26af1d54')
PREVIOUS_CHILD_LOADER = '4e345cfe7b61ae8779c48e9f7a97c901695f79886994b78f164d7fb6696914d7'
PREVIOUS_TEMPLATE = '3636f284a4487106a25b7f0861c09d97273be7680eb54145d33dcbeff80803c5'
PREVIOUS_SERIES = {'patches': 274, 'sha256': 'b052a35a1d8aa8295640561df141a0e63ae18b1861d8038315cdb0b68dd3d9bd'}
PREVIOUS_MODULES = {'x86_64-unix/ntdll.prx': 'e68f91f9ad781d84c69ccb8da66917be66ad91206b4be74270996d8ee87134bd',
                    'x86_64-unix/ntdll.prx.elf': '61e56878a4578c490b35162b0c930ff79748d3436b11ef407e5275fce8249263',
                    'x86_64-unix/wineserver.prx': 'c00638d86a0b7bf06ab5da7aab29816d5e46d6657a699e5e9506d96c196d0de3'}
# .31's pins (one build each, docs/RUNTIME_31.md section 4).
SERIES = {'patches': 275, 'sha256': 'f9a1dd6e9b0b65adb77218c443a2c320c9b0065670b881840dbb721a63c7aac3'}
MODULES = {'x86_64-unix/ntdll.prx': '1966f6214fa3ab907d218167e3dcdd34a1dde5c6f284bf643918e0731245abb3', 'x86_64-unix/ntdll.prx.elf': '3370250306a70a19ccf3970af582f5698aaa4f5f739ca0306a1057041e6ef945',
           'x86_64-unix/wineserver.prx': 'aa27f657d870d49adfd30a04ab5b2b81d946cd3b74758f8bd0d6ffea5930c3d6'}
EBOOT = ('7ba9b53fed85db4c21abf9637e9994996a6476f8d940b689a526eacaec3ab7e8', '156515ddf26794f77977a75e526f9822f7d71bd1')
CHILD_LOADER = '72a781c3f985d5f8d21f420ab2a030bbaed2d95a939af3f2d9824a522e52b3e2'
TEMPLATE = '78f148d36cbb87d8025f14011f7c07f68bb2834c492ac431a1dfc440c321b7c9'
ZIP = 'b897fd76c08a1f11bd62a5b2f9ed822428a5b17f0d8b781077ceaec2e90adc9f'
APP = 'homebrew/PPSA99995/'
UNIX = APP + 'win/wine/lib/wine/x86_64-unix/'


def lock() -> dict:
    return json.loads(LOCK.read_text())


def is_current() -> bool:
    return lock()['fork']['runtime_version'] == VERSION


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def patch_text() -> str:
    return (PATCHES / PATCH).read_text()


def parts(text: str) -> dict:
    return {part.split()[2][2:]: part for part in re.split(r'(?m)^(?=diff --git )', text)[1:]}


def added(path: str, text: str = None) -> list:
    """The + lines a patch gives `path`."""
    return [line[1:] for line in parts(text or patch_text())[path].split('\n')
            if line.startswith('+') and not line.startswith('+++')]


def wine_patch() -> str:
    """Wine patch 1232 as the fork ships it (a new file in fork 0101)."""
    return '\n'.join(added(WINE_PATCH))


class Runtime31Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD_LOADER)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_own_pins(self):
        """Current, or fork.previous[.31] / previous_zip_sha256[.31] once a later release exists."""
        fork, template = lock()['fork'], lock()['build']['template']
        pins = fork if is_current() else fork['previous'][VERSION]
        self.assertEqual((pins['eboot_sha256'], pins['eboot_build_id']), EBOOT)
        self.assertEqual(pins['child_loader_sha256'], CHILD_LOADER)
        self.assertEqual(template['zip_sha256'] if is_current() else template['previous_zip_sha256'][VERSION], TEMPLATE)
        self.assertIn('single run (no reproducibility comparison)', template[f'derivation_{VERSION}'])

    def test_patch_pinned_without_capability(self):
        entry = next(p for p in lock()['fork']['patches'] if p['file'] == PATCH)
        self.assertEqual(entry['sha256'], sha256(PATCHES / PATCH))
        self.assertEqual(entry['capabilities'], [])
        self.assertIn('sysophelper', entry['origin'])

    def test_series_order(self):
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        self.assertEqual([p['file'] for p in lock()['fork']['patches']], names)
        self.assertEqual(names.index(PATCH), 99)
        self.assertTrue(all(n > PATCH for n in names[100:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_series_and_modules(self):
        """275 patches (+1232); only ntdll.prx, ntdll.prx.elf and wineserver.prx change, .30's pins kept for the way back."""
        wine = lock()['wine_ps5']
        series = wine['wine_series']['previous'].get(VERSION, wine['wine_series'])
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS], PREVIOUS_SERIES)
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS], PREVIOUS_MODULES)
        self.assertTrue(any(a.startswith("1232 (the fork's 0101") for a in wine['wine_series']['added']))
        if is_current():
            for name, digest in MODULES.items():
                self.assertEqual(wine['modules_sha256'][name], digest, name)
        self.assertEqual([s for s in wine['ship'] if s.endswith('.prx.elf')], ['x86_64-unix/ntdll.prx.elf'])


class Patch0101(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), FILES)

    def test_no_argument_text_in_logs(self):
        """All games: the argument line is counted, never logged; forwarded lines go through the redactor."""
        main = parts(patch_text())['native/wine64_main.c']
        self.assertIn('-        else if (words) PS5LOG_LOG("PW_WINE64 arguments words=%d line=%s", words, game->app.arguments);',
                      main)
        self.assertIn('-        if (words < 0) PS5LOG_LOG("PW_WINE64 arguments refused: %s", game->app.arguments);', main)
        code = '\n'.join(added('native/wine64_main.c'))
        self.assertIn('PS5LOG_LOG("PW_WINE64 arguments words=%d dashed=%d", words, dashed);', code)
        self.assertIn('PS5LOG_LOG("PW_WINE64 arguments refused: bytes=%zu", strlen(game->app.arguments));', code)
        self.assertNotRegex(code, r'PS5LOG_LOG\([^;]*,\s*game->app\.arguments\)')
        self.assertIn('(void)pw_log_redact(sink_line, sizeof(sink_line));', code)
        run = '\n'.join(added('native/pw_children_run.c'))
        self.assertIn('(void)pw_log_redact(line, sizeof(line));', run)
        redact = '\n'.join(added('native/pw_log_redact.h'))
        for word in ('"password"', '"token"', '"auth_login"', '"epicusername"', '"epicuserid"', '"epicovt"'):
            self.assertIn(word, redact)
        tests = '\n'.join(added('tests/test_pw_log_redact.c'))
        self.assertIn('-AUTH_PASSWORD=***', tests)
        self.assertIn('test_pw_log_redact', '\n'.join(added('Makefile')))

    def test_stop_before_exit(self):
        """Every pid of the run until seen gone; STOP, SIGKILL, a bounded wait; one line; no start after it."""
        run = '\n'.join(added('native/pw_children_run.c'))
        for needle in ('static struct { volatile pid_t pid; volatile int gone; } known[PW_CHILDREN_RUN_KNOWN];',
                       'known_add_locked(pid);   /* runtime .31: from here on, the title\'s end ends it */',
                       'if (pid > 1 && pid_alive(pid) == 0) {',
                       'stopping_all = 1;   /* no start from here on (pw_children_run_spawn) */',
                       'if (ops.kill && ops.kill(ops.ctx, pids[i], SIGKILL) == 0) {',
                       'until = pw_children_io_now_ms() + ms_or(config.kill_wait_ms, PW_CHILDREN_RUN_KILL_WAIT_MS);',
                       'say("PW_CHILDREN stop before exit: killed=%u waited_ms=%llu left=%u reason=%s", killed,',
                       'say("PW_CHILDREN start refused program=%08x class=%s reason=title-ending", spawn->image_hash,',
                       'void pw_children_run_kill_now(void)'):
            self.assertIn(needle, run, needle)
        self.assertIn('PW_CHILDREN_RUN_KILL_WAIT_MS = 3000,', '\n'.join(added('native/pw_children_run.h')))
        ps5 = '\n'.join(added('native/pw_children_ps5.c'))
        for needle in ('int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };',
                       'info.ki_structsize == (int)sizeof(info) && info.ki_pid == pid)',
                       'return info.ki_stat == SZOMB ? 0 : 1;', 'alive_op, shm_anon_op };'):
            self.assertIn(needle, ps5, needle)
        main = '\n'.join(added('native/wine64_main.c'))
        self.assertIn('pw_children_ps5_kill_now();   /* runtime .31: no started program outlives the title (kill() only) */', main)
        self.assertIn('children_stop("done");', main)
        tests = '\n'.join(added('tests/test_pw_children_run.c'))
        self.assertIn('static void test_output_gone(void)', tests)
        self.assertIn('assert(logged("PW_CHILDREN stop before exit: killed=1 waited_ms=") && logged(" left=0 reason=close-timeout"));',
                      tests)

    def test_section_probe(self):
        wire = '\n'.join(added('wine/ps5/children/pw_children_wire.h'))
        for needle in ('PW_CHILDREN_PROBE = 13,', 'PW_CHILDREN_PROBED = 14,', 'PW_CHILDREN_FRAME_LAST = PW_CHILDREN_PROBED,',
                       'PW_CHILDREN_PROBE_BYTES = 64 * 1024,', '_Static_assert( sizeof(struct pw_children_probe) == 8,',
                       '_Static_assert( sizeof(struct pw_children_probed) == 16,'):
            self.assertIn(needle, wire, needle)
        run = '\n'.join(added('native/pw_children_run.c'))
        for needle in ('probe_send(child);   /* runtime .31: answered once the loader reads its frames */',
                       '(view = mmap(NULL, PW_CHILDREN_PROBE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED',
                       'say("PW_CHILDREN shm probe pid=%d map=%d read=%s write=%s", (int)child->pid, (int)probed.map_errno,',
                       'wrote = pw_children_probe_check(child->probe_view, PW_CHILDREN_PROBE_BYTES, child->probe_seed, 1);'):
            self.assertIn(needle, run, needle)
        self.assertIn('if ((fd = shm_open(SHM_ANON, O_RDWR, 0600)) < 0) return -1;', '\n'.join(added('native/pw_children_ps5.c')))
        child = '\n'.join(added('native/child/pw_child.c'))
        for needle in ('view = mmap(NULL, probe.bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);',
                       'if (frame.kind == PW_CHILDREN_PROBE) { probe_answer(&frame, &answer, r[0]); r[0] = -1; }',
                       '"memory budget: sections %lld asked, %lld refused; views %lld mapped, %lld refused (first errno %lld); "'):
            self.assertIn(needle, child, needle)

    def test_census_v2_title(self):
        budget = '\n'.join(added('wine/ps5/children/pw_children_budget.h'))
        for needle in ('#define PW_CHILDREN_CENSUS_VERSION 2u', 'PW_CHILDREN_CENSUS_IDLE_MS = 5000,',
                       'return asked >= 2 && asked < 0x10000u;'):
            self.assertIn(needle, budget, needle)
        ps5 = '\n'.join(added('native/pw_children_ps5.c'))
        for needle in ('server.version = PW_CHILDREN_CENSUS_VERSION;   /* runtime .31: version 2 asked; an older server answers 1 */',
                       '"PW_WINE64 children census2 why=%s section_fds=%u section_views=%u fd_send_failed=%u dup_handles=%u "',
                       'PS5LOG_LOG("PW_CHILDREN idle pid=%d threads=%u last_request_s=%u requests=%u", (int)p->pid, p->threads,'):
            self.assertIn(needle, ps5, needle)
        self.assertIn('pw_children_ps5_idle(children_census);', '\n'.join(added('native/wine64_main.c')))
        rules = '\n'.join(added('wine/ps5/children/pw_children_rules.h'))
        self.assertIn('return role == PW_CHILDREN_CHILD;', rules)
        self.assertIn('static void test_census_v2(void)', '\n'.join(added('tests/test_pw_children_budget.c')))

    def test_wine_1232(self):
        """Server rules only for processes of another native pid; ntdll rules only in a helper; PS5 only."""
        wine = wine_patch()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', wine)
        self.assertIn('Subject: [PATCH] server, ntdll: PS5: Count how helper processes use the', wine)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', wine, re.M), WINE_FILES)
        code = lambda path: '\n'.join(added(path, wine))
        thread = code('server/thread.c')
        for needle in ('if (pw_children_census_wants_v2( asked ))',
                       'fprintf( stderr, "wine-ps5: program pid %d inherited %u handles\\n", process->unix_pid, handles );',
                       'if (!thread->ps5_remote || (slot = ps5_census_slot( thread->process, 0 )) < 0) return;'):
            self.assertIn(needle, thread, needle)
        self.assertIn('if (current->ps5_remote) ps5_children_census_request( current );  /* Wine patch 1232 */',
                      code('server/request.c'))
        self.assertIn('if (ps5_children_remote( process ))', code('server/request.c'))
        self.assertIn('if (current && ps5_children_remote( current->process )) ps5_children_census_note( PS5_CENSUS_SECTION_FD );',
                      code('server/mapping.c'))
        self.assertIn('if (reply->handle && (ps5_children_remote( src ) || ps5_children_remote( dst )))', code('server/handle.c'))
        for path in ('dlls/ntdll/unix/sync.c', 'dlls/ntdll/unix/virtual.c', 'dlls/ntdll/unix/server.c'):
            self.assertIn('pw_children_helper_counts(', code(path), path)
        self.assertIn('ERR( "helper process: no descriptor came for handle %p type %u\\n", handle, (unsigned int)no_fd_type );',
                      code('dlls/ntdll/unix/server.c'))
        self.assertIn('if (ps5_children_role() == PW_CHILDREN_CHILD)', code('dlls/ntdll/unix/signal_x86_64.c'))
        # new blocks in shared Wine code are PS5-only (the rest lies in existing __PROSPERO__ blocks; docs: unifdef)
        for path in ('dlls/ntdll/unix/server.c', 'dlls/ntdll/unix/sync.c', 'dlls/ntdll/unix/virtual.c', 'server/handle.c',
                     'server/mapping.c', 'server/request.c'):
            self.assertIn('#ifdef __PROSPERO__', code(path), path)
        self.assertIn('extern unsigned int __wine_ps5_helper_note( unsigned int which, int error );',
                      code('dlls/ntdll/unix/unix_private.h'))


class HostRules(unittest.TestCase):
    @unittest.skipUnless((FORK / 'tests/test_pw_log_redact.c').is_file() and shutil.which('/usr/bin/clang'),
                         'no fork tree or clang')
    def test_fork_rules_under_sanitizers(self):
        """The fork's pure host tests (redactor, wire, census, rules) and the run, ASan/UBSan, clang on the Mac."""
        with tempfile.TemporaryDirectory() as scratch:
            for test, extra in (('test_pw_log_redact', []), ('test_pw_children_wire', []), ('test_pw_children_budget', []),
                                ('test_pw_children_rules', []),
                                ('test_pw_children_run', [str(FORK / 'native/pw_children_run.c'),
                                                          str(FORK / 'native/pw_children_io.c'), '-pthread'])):
                binary = Path(scratch) / test
                subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                str(FORK / f'tests/{test}.c'), *extra, '-o', str(binary)], check=True, timeout=300)
                out = subprocess.run([str(binary)], capture_output=True, text=True, timeout=300)
                self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
                self.assertIn(test[len('test_'):] + ': ok', out.stdout)


class Runtime31Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_31.md', 'docs/en/RUNTIME_31.md'):
            text = (ROOT / path).read_text()
            for needle in ('0101', '1232', EBOOT[0], EBOOT[1], CHILD_LOADER, ZIP, TEMPLATE, MODULES['x86_64-unix/ntdll.prx'],
                           MODULES['x86_64-unix/wineserver.prx'], 'UPSTREAM-0.2.0-ps5steam.30.json',
                           'PW_CHILDREN stop before exit', 'PW_CHILDREN shm probe', 'PW_CHILDREN idle',
                           'children census2', 'inherited', 'no descriptor came', 'AUTH_PASSWORD', 'unifdef'):
                self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_31.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_31.md').read_text())


PACKAGE = OUT / f'package/{VERSION}'
RUNTIME_ZIP = PACKAGE / f'ps5steam-runtime-{VERSION}.zip'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.31 not built')
class Runtime31Package(unittest.TestCase):
    def test_lock_copy_child_and_modules(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['patches'][-1]['file'], PATCH)
        self.assertEqual((copy['fork']['eboot_sha256'], copy['fork']['eboot_build_id']), EBOOT)
        self.assertEqual(copy['fork']['child_loader_sha256'], CHILD_LOADER)
        self.assertIn('child_processes', json.loads((PACKAGE / 'package.json').read_text())['capabilities'])
        with zipfile.ZipFile(RUNTIME_ZIP) as archive:
            self.assertEqual(hashlib.sha256(archive.read(APP + 'pw_child.elf')).hexdigest(), CHILD_LOADER)
            for name, digest in MODULES.items():
                data = archive.read(UNIX + name.split('/')[1])
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest, name)
            ntdll = archive.read(UNIX + 'ntdll.prx')
            server = archive.read(UNIX + 'wineserver.prx')
            child = archive.read(APP + 'pw_child.elf')
            eboot = archive.read(APP + 'eboot.bin')
        self.assertIn(b'helper process: no descriptor came for handle %p type %u', ntdll)
        self.assertIn(b'wine-ps5: helper process: native WoW64 caps %#x', ntdll)
        self.assertIn(b'wine-ps5: program pid %d inherited %u handles', server)
        self.assertIn(b'memory budget: sections %lld asked, %lld refused', child)
        self.assertIn(b'shm probe: map %d, read %s, wrote %s', child)
        self.assertIn(b'PW_CHILDREN stop before exit: killed=%u waited_ms=%llu left=%u reason=%s', eboot)
        self.assertIn(b'PW_CHILDREN shm probe pid=%d map=%d read=%s write=%s', eboot)
        self.assertIn(b'PW_WINE64 arguments words=%d dashed=%d', eboot)
        self.assertNotIn(b'PW_WINE64 arguments words=%d line=%s', eboot)


if __name__ == '__main__':
    unittest.main()
