# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.30 (docs/RUNTIME_30.md): fork 0100 with Wine patch 1231, the next fixes for the C39 helper
processes. On the console (runtime .29, Antstream Arcade with PW_CHILDREN=1, 32-bit CEF helpers under WoW64) the title's
reserve worked and the helpers ran CEF, then a helper reached 378 of its 384 MiB and every allocation was refused; Wine's
search then logged 1024 "reservation refused ... which no mapping holds" lines at 0x8000000000; ws2_32.prx had libSceNet's
7 imports unresolved; and each helper's end was lost behind the title's 4000-line cap. The title now keeps the end of a
helper's output (repeats folded, a ring of the last lines, one summary line), a helper may go past its slice up to
PW_CHILD_DMEM_LIMIT_MIB and then use bounded flexible memory, its libSceNet resolver asks the title, and Wine 1231 gives a
helper a 64 GiB high area and a quieter, shorter search. Only ntdll.prx/ntdll.prx.elf change among the Wine modules; RADV,
DXVK, VKD3D-Proton and the prefix are unchanged."""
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
VERSION, PREVIOUS = '0.2.0-ps5steam.30', '0.2.0-ps5steam.29'
PATCH = '0100-ps5steam-helper-processes-keep-their-log-s-end-go-pa.patch'
WINE_PATCH = 'wine/patches/1231-ntdll-ps5-a-helper-process-s-free-area-search-says-less-and-stops-sooner.patch'
FILES = ['Makefile', 'native/child/pw_child.c', 'native/child/pw_child_dmem_ps5.c', 'native/child/pw_child_dmem_ps5.h',
         'native/child/pw_child_net_ps5.c', 'native/child/pw_child_net_ps5.h', 'native/pw_children_ps5.c',
         'native/pw_children_run.c', 'native/pw_children_run.h', 'tests/test_pw_children_dmem.c',
         'tests/test_pw_children_log.c', 'tests/test_pw_children_rules.c', 'tests/test_pw_children_run.c',
         'tests/test_pw_children_wire.c', 'tests/test_pw_wine_dmem.c', 'tools/build_native.sh', 'tools/build_wine_ps5.sh',
         WINE_PATCH, 'wine/ps5/children/pw_children_dmem.h', 'wine/ps5/children/pw_children_log.h',
         'wine/ps5/children/pw_children_rules.h', 'wine/ps5/children/pw_children_wire.h', 'wine/ps5/pw_wine_dmem.c',
         'wine/ps5/pw_wine_dmem.h', 'wine/ps5/pw_wine_dmem_ps5.c']
# .29's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('468c7da1ca5dee8b465ef67ac318278fdb0f93cd67715a7ff11cab8dfaefd685', '71c5ce94888d09616b077281347f6647d811e00d')
PREVIOUS_CHILD_LOADER = '66f0456bf1a232bd8c6ec6178713fd375cb97d1269447988edac9f71fef805c9'
PREVIOUS_TEMPLATE = 'b70086ba39d2ba1a970ccb984eacc4daa4d6d01000d4d4b5a5f0c42e34c7d2a3'
PREVIOUS_SERIES = {'patches': 273, 'sha256': '2321a1741c0252f86ec0bc4f6ca0363b573c7c390271d20a8dc3a98553697121'}
PREVIOUS_MODULES = {'x86_64-unix/ntdll.prx': '4403f05c44b8a8ddcdeeea3e28d391e3bc9fe8b3ef8d7d238f0f5a2994896e5a',
                    'x86_64-unix/ntdll.prx.elf': '730f61ff6eaec1bf02986f3234e16b465f0bd2f1eac8d707908ed44b6eaaef93'}
# .30's pins (one build each, docs/RUNTIME_30.md section 4).
SERIES = {'patches': 274, 'sha256': 'b052a35a1d8aa8295640561df141a0e63ae18b1861d8038315cdb0b68dd3d9bd'}
MODULES = {'x86_64-unix/ntdll.prx': 'e68f91f9ad781d84c69ccb8da66917be66ad91206b4be74270996d8ee87134bd', 'x86_64-unix/ntdll.prx.elf': '61e56878a4578c490b35162b0c930ff79748d3436b11ef407e5275fce8249263'}
EBOOT = ('ca31374db0ef08ad4f991bbe8c5d4687866755f807bc8c5335a4f2f3e0c82a5f', 'c2a3e8bfa9693c873468c7663555628d26af1d54')
CHILD_LOADER = '4e345cfe7b61ae8779c48e9f7a97c901695f79886994b78f164d7fb6696914d7'
TEMPLATE = '3636f284a4487106a25b7f0861c09d97273be7680eb54145d33dcbeff80803c5'
ZIP = '5ab0bec6841b2cf32578f087ec9051afcf84020f7f687ade313a3679a2cd2033'
APP = 'homebrew/PPSA99995/'
UNIX = APP + 'win/wine/lib/wine/x86_64-unix/'
# libSceNet's functions ws2_32.prx imports, unresolved in .29's helpers (console log, "module ws2_32.prx: unresolved import")
NET = ('sceNetInit', 'sceNetPoolCreate', 'sceNetPoolDestroy', 'sceNetResolverCreate', 'sceNetResolverDestroy',
       'sceNetResolverStartNtoa', 'sceNetResolverStartNtoa6')
NET_SEEN_ON_CONSOLE = ('Nlev7Lg8k3A', 'dgJBaeJnGpo', 'C4UgDHHPvdw', 'Nd91WaWmG2w')


def lock() -> dict:
    return json.loads(LOCK.read_text())


def is_current() -> bool:
    return lock()['fork']['runtime_version'] == VERSION


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def nid(symbol: str) -> str:
    """The NID of a symbol name (the payload SDK's prospero-nid)."""
    digest = bytearray(hashlib.sha1(symbol.encode() + bytes.fromhex('518d64a635ded8c1e6b039b1c3e55230')).digest())
    digest[0:8] = digest[0:8][::-1]
    digest[8:16] = bytes(8)
    charset = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-'
    out = []
    for i in range(0, 12, 3):
        abc = digest[i] << 16 | digest[i + 1] << 8 | digest[i + 2]
        out += [charset[abc >> 18 & 63], charset[abc >> 12 & 63], charset[abc >> 6 & 63], charset[abc & 63]]
    return ''.join(out[:11])


def patch_text() -> str:
    return (PATCHES / PATCH).read_text()


def parts(text: str) -> dict:
    return {part.split()[2][2:]: part for part in re.split(r'(?m)^(?=diff --git )', text)[1:]}


def added(path: str) -> list:
    """The + lines the patch gives `path`."""
    return [line[1:] for line in parts(patch_text())[path].split('\n') if line.startswith('+') and not line.startswith('+++')]


def wine_patch() -> str:
    """Wine patch 1231 as the fork ships it (a new file in fork 0100)."""
    return '\n'.join(added(WINE_PATCH))


class Runtime30Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD_LOADER)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_own_pins(self):
        """Current, or fork.previous[.30] / previous_zip_sha256[.30] once a later release exists."""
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
        self.assertEqual(names.index(PATCH), 98)
        self.assertTrue(all(n > PATCH for n in names[99:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_series_and_modules(self):
        """274 patches (+1231); only ntdll.prx and ntdll.prx.elf change, .29's pins kept for the way back."""
        wine = lock()['wine_ps5']
        series = wine['wine_series']['previous'].get(VERSION, wine['wine_series'])
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS], PREVIOUS_SERIES)
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS], PREVIOUS_MODULES)
        self.assertTrue(any(a.startswith("1231 (the fork's 0100") for a in wine['wine_series']['added']))
        if is_current():
            for name, digest in MODULES.items():
                self.assertEqual(wine['modules_sha256'][name], digest, name)
        self.assertEqual([s for s in wine['ship'] if s.endswith('.prx.elf')], ['x86_64-unix/ntdll.prx.elf'])


class Patch0100(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), FILES)

    def test_log_filter(self):
        """The title keeps a helper's last lines, folds repeats and always says how it ended (pw_children_log.h)."""
        rules = '\n'.join(added('wine/ps5/children/pw_children_log.h'))
        for needle in ('PW_CHILDREN_LOG_LIVE = 2500,', 'PW_CHILDREN_LOG_TAIL = 1500,', 'PW_CHILDREN_LOG_REPEATS = 3,',
                       'if (pw_children_log_loader_text( line ) || !strncmp( line, "pw_prx_elf: ", 12 ))',
                       'if (++log->run > PW_CHILDREN_LOG_REPEATS)', 'log->kept++;\n    return PW_CHILDREN_LOG_KEEP;',
                       '"exit status "', '"fault signal="', '"failed at "', '"(_exit)"', 'log->budget_end = 1;'):
            self.assertIn(needle, rules, needle)
        run = '\n'.join(added('native/pw_children_run.c'))
        for needle in ('#include "../wine/ps5/children/pw_children_log.h"',
                       'action = pw_children_log_take(&child->log, line, &before);',
                       '"... the line before repeated %u more times"',
                       '"PW_CHILD %d: ... past the first %u lines: %u left out, the last %u follow"',
                       '"PW_CHILDREN summary pid=%d program=%08x end=%s last_at=%d budget_end=%d lines=%u shown=%u folded=%u "',
                       '"tail=%u dropped=%u names=%u names_failed=%u"'):
            self.assertIn(needle, run, needle)
        # the summary after every output, whatever ended it
        self.assertIn('     ended(child, "output-closed");\n+    output_end(child);\n     thread_done(child);',
                      parts(patch_text())['native/pw_children_run.c'])
        self.assertNotIn('PW_CHILDREN_RUN_LINES_MAX', parts(patch_text())['native/pw_children_run.c'].replace(
            '-    if ((shown = child->lines < PW_CHILDREN_RUN_LINES_MAX)) child->lines++;', ''))
        tests = '\n'.join(added('tests/test_pw_children_log.c'))
        self.assertIn('assert(before == 1024 - PW_CHILDREN_LOG_REPEATS);', tests)
        self.assertIn('assert(logged("end=exit 0 last_at=-1 budget_end=1"));', '\n'.join(added('tests/test_pw_children_run.c')))
        self.assertIn('test_pw_children_log', '\n'.join(added('Makefile')))

    def test_limit_and_fallback(self):
        """Past the slice up to the limit; Wine's flexible fallback only in a helper, bounded."""
        dmem = '\n'.join(added('wine/ps5/children/pw_children_dmem.h'))
        for needle in ('#define PW_CHILD_DMEM_LIMIT_ENV "PW_CHILD_DMEM_LIMIT_MIB"', 'PW_CHILD_DMEM_LIMIT_DEFAULT_MIB = 1024,',
                       'b->limit = limit > b->cap ? limit : b->cap;', 'return b->used >= b->limit ? 0 : b->limit - b->used;',
                       'if (b->used > b->cap) b->past_slice++;'):
            self.assertIn(needle, dmem, needle)
        rules = '\n'.join(added('wine/ps5/children/pw_children_rules.h'))
        for needle in ('#define PW_CHILDREN_FLEX_ENV "WINE_PS5_HELPER_FLEX_MIB"', 'PW_CHILDREN_FLEX_DEFAULT_MIB = 256,',
                       'PW_CHILDREN_FLEX_MAX_MIB = 1024,', '#define PW_CHILDREN_HIGH_RESERVE_ENV "PW_CHILD_HIGH_RESERVE_GB"',
                       'PW_CHILDREN_HIGH_RESERVE_GB_DEFAULT = 64,', 'PW_CHILDREN_REFUSALS_LOGGED = 8,',
                       'return role != PW_CHILDREN_CHILD || refusals_before < PW_CHILDREN_REFUSALS_LOGGED;'):
            self.assertIn(needle, rules, needle)
        # the title and a process without a role: no high-area size of their own, no fallback
        self.assertEqual(rules.count('    if (role != PW_CHILDREN_CHILD) return 0;'), 2)
        module = '\n'.join(added('wine/ps5/pw_wine_dmem.c'))
        for needle in ('if (!ops->fallback) goto failed;', 'add_run(d, (PwWineDmemRun){ address, bytes, PW_WINE_DMEM_FLEXIBLE });',
                       'd->stats.flexible_bytes -= to - from;'):
            self.assertIn(needle, module, needle)
        self.assertIn('#define PW_WINE_DMEM_FLEXIBLE ((int64_t)-2)', '\n'.join(added('wine/ps5/pw_wine_dmem.h')))
        shim = '\n'.join(added('wine/ps5/pw_wine_dmem_ps5.c'))
        for needle in ('fallback_mib = (int)pw_children_flex_mib(pw_children_role(getenv(PW_CHILDREN_ENV), getenv(PW_CHILDREN_SERVER_FD_ENV)),',
                       'if (!fallback_mib) return -1;',
                       'static const PwWineDmemOps ops = { NULL, PAGE, reserve, allocate, map, protect, unmap, release, fallback };',
                       'unsigned int __wine_ps5_fallback_stats(uint64_t *out, unsigned int count)'):
            self.assertIn(needle, shim, needle)
        self.assertIn('__wine_ps5_fallback_stats pw_cwd_set', '\n'.join(added('tools/build_wine_ps5.sh')))
        self.assertIn('static void test_fallback(void)', '\n'.join(added('tests/test_pw_wine_dmem.c')))

    def test_child(self):
        """The child's limit, headroom, end lines, exit by NID and libSceNet by NID (computed here)."""
        child = '\n'.join(added('native/child/pw_child.c'))
        self.assertRegex(child, rf'#define EXIT_NID "{re.escape(nid("exit"))}"')
        self.assertRegex(child, rf'#define QUICK_EXIT_NID "{re.escape(nid("_exit"))}"')
        for needle in ('pw_child_dmem_ps5_set_limit((uint64_t)pw_child_dmem_limit_mib(getenv(PW_CHILD_DMEM_LIMIT_ENV)) << 20);',
                       'setenv("WINE_PS5_HEAP_HEADROOM_MB", "64", 0)', 'say("exit status %d (%s)", status, how);',
                       '"memory budget: limit %llu MiB, %u allocations past the slice; Wine flexible fallback %lld MiB (peak %lld), "',
                       'pw_prx_elf_ps5_set_override(overrides);', '"__wine_ps5_fallback_stats"',
                       'case PW_CHILDREN_RESOLVED: pw_child_net_ps5_answer(frame.extra, &answer); break;',
                       'if ((!strcmp(when, "end") || !strcmp(when, "failed")) && __atomic_exchange_n(&end_said, 1, __ATOMIC_ACQ_REL)) return;'):
            self.assertIn(needle, child, needle)
        self.assertNotIn('setenv("WINE_PS5_HEAP_HEADROOM_MB", "0", 0)', child)
        net = '\n'.join(added('native/child/pw_child_net_ps5.c'))
        for function in NET:
            self.assertIn(f'{{ "{nid(function)}", "{function}" }},', net, function)
        for seen in NET_SEEN_ON_CONSOLE:
            self.assertIn(f'"{seen}"', net)
        self.assertIn('pw_children_frame_set(&frame, PW_CHILDREN_RESOLVE, 0, id, sizeof(request));', net)
        self.assertNotIn('dlopen', net)
        self.assertNotIn('sceKernelLoadStartModule', net)   # libSceNet is never loaded in a helper (MihawkOS)
        self.assertIn('"$root/native/child/pw_child_net_ps5.c"', '\n'.join(added('tools/build_native.sh')))

    def test_title_resolver(self):
        """The title answers a helper's lookup with its own resolver, on a thread of its own; names never logged."""
        wire = '\n'.join(added('wine/ps5/children/pw_children_wire.h'))
        for needle in ('PW_CHILDREN_RESOLVE = 11,', 'PW_CHILDREN_RESOLVED = 12,', 'PW_CHILDREN_FRAME_LAST = PW_CHILDREN_RESOLVED,',
                       '_Static_assert( sizeof(struct pw_children_resolve) == 264,',
                       '_Static_assert( sizeof(struct pw_children_resolved) == 24,'):
            self.assertIn(needle, wire, needle)
        title = '\n'.join(added('native/pw_children_ps5.c'))
        for needle in ('enum { RESOLVE_TIMEOUT_US = 5000000, RESOLVE_RETRIES = 2, RESOLVE_POOL = 0x4000 };',
                       'status = ipv6 ? sceNetResolverStartNtoa6(resolver, name, address, RESOLVE_TIMEOUT_US, RESOLVE_RETRIES, 0)',
                       'random_op, title_state, log_op, resolve_op };'):
            self.assertIn(needle, title, needle)
        run = '\n'.join(added('native/pw_children_run.c'))
        for needle in ('busy = resolving >= PW_CHILDREN_RUN_RESOLVING_MAX;',
                       'failed = pthread_create(&thread, &attr, resolve_thread, r);',
                       'alive = child->used && !child->ended && child->pid == pid && child->control >= 0;',
                       '    case PW_CHILDREN_RESOLVE:\n        resolve_request(child, frame, payload);'):
            self.assertIn(needle, run, needle)
        for text in (run, title):
            self.assertNotRegex(text, r'say\([^;]*request\.name|PS5LOG_LOG\([^;]*name')

    def test_wine_1231(self):
        """In a helper only: 64 GiB high area, quieter search, no second piece after memory was refused."""
        wine = wine_patch()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', wine)
        self.assertIn("Subject: [PATCH] ntdll: PS5: a helper process's free-area search says less and", wine)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', wine, re.M), ['dlls/ntdll/unix/virtual.c'])
        code = '\n'.join(line[1:] for line in wine.split('\n') if line.startswith('+') and not line.startswith('+++'))
        for needle in ('const unsigned int helper_gb = pw_children_high_reserve_gb( ps5_role(), getenv( PW_CHILDREN_HIGH_RESERVE_ENV ) );',
                       'if (helper_gb) want = (size_t)helper_gb << 30;',
                       'if (ps5_free_area_trying && !pw_children_refusal_logged( ps5_role(), ps5_free_area_refusals ))',
                       'if (!ptr && ps5_free_area_stopped && ps5_free_area_memory) break;',
                       'ps5_free_area_memory = memory_refused;',
                       'ERR( "helper process: the search for %p bytes found room at %p after %u refused addresses (the first "',
                       'helper_gb ? ", a helper process\'s" : env && *env ? ", PW_PS5_HIGH_RESERVE_GB" : "", heap );'):
            self.assertIn(needle, code, needle)
        # every hunk lies in a PS5-only function or block (docs/RUNTIME_30.md: unifdef -U__PROSPERO__ of virtual.c before
        # and after 1231 gives the same file)
        where = re.findall(r'(?m)^@@ [^@]+ @@ (.*)$', wine.split('diff --git ', 1)[1])
        self.assertEqual(len(where), 9)
        for context in where:
            self.assertRegex(context, r'ps5_gpu_overlaps|anon_mmap_tryfixed|mmap_init|try_map_free_area|map_free_area')
        # the try_map_free_area hunk keeps the original line for other platforms
        self.assertIn('+#else\n         if (anon_mmap_tryfixed( start, size, unix_prot, 0 ) != MAP_FAILED) return start;\n+#endif',
                      wine)


class HostRules(unittest.TestCase):
    @unittest.skipUnless((FORK / 'tests/test_pw_children_log.c').is_file() and shutil.which('/usr/bin/clang'),
                         'no fork tree or clang')
    def test_fork_rules_under_sanitizers(self):
        """The fork's pure host tests (log filter, rules, limit, wire), ASan/UBSan, clang on the Mac."""
        with tempfile.TemporaryDirectory() as scratch:
            for test in ('test_pw_children_log', 'test_pw_children_rules', 'test_pw_children_dmem', 'test_pw_children_wire'):
                binary = Path(scratch) / test
                subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                str(FORK / f'tests/{test}.c'), '-o', str(binary)], check=True, timeout=300)
                out = subprocess.run([str(binary)], capture_output=True, text=True, timeout=120)
                self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
                self.assertIn(test[len('test_'):] + ': ok', out.stdout)


class Runtime30Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_30.md', 'docs/en/RUNTIME_30.md'):
            text = (ROOT / path).read_text()
            for needle in ('0100', '1231', EBOOT[0], EBOOT[1], CHILD_LOADER, ZIP, TEMPLATE, MODULES['x86_64-unix/ntdll.prx'],
                           'UPSTREAM-0.2.0-ps5steam.29.json', 'PW_CHILD_DMEM_LIMIT_MIB', 'WINE_PS5_HELPER_FLEX_MIB',
                           'PW_CHILD_HIGH_RESERVE_GB', 'PW_CHILDREN summary', 'Nlev7Lg8k3A', 'unifdef'):
                self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_30.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_30.md').read_text())


PACKAGE = OUT / f'package/{VERSION}'
RUNTIME_ZIP = PACKAGE / f'ps5steam-runtime-{VERSION}.zip'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.30 not built')
class Runtime30Package(unittest.TestCase):
    def test_lock_copy_child_and_ntdll(self):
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
            child = archive.read(APP + 'pw_child.elf')
            eboot = archive.read(APP + 'eboot.bin')
        self.assertIn(b'helper process: the search for %p bytes found room at %p after %u refused addresses', ntdll)
        self.assertIn(b'WINE_PS5_HELPER_FLEX_MIB', ntdll)
        self.assertIn(b'__wine_ps5_fallback_stats', ntdll)
        self.assertIn(b'libSceNet %s (%s): this loader\'s, names go to the title', child)
        self.assertIn(b'exit status %d (%s)', child)
        self.assertIn(b'PW_CHILD_DMEM_LIMIT_MIB', child)
        self.assertIn(b'PW_CHILDREN summary pid=%d program=%08x end=%s', eboot)


if __name__ == '__main__':
    unittest.main()
