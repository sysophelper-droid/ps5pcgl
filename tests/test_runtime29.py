# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.29 (docs/RUNTIME_29.md): fork 0099, direct memory for the C39 helper processes.
On the console (runtime .28, Antstream Arcade with PW_CHILDREN=1, a 32-bit CEF helper under WoW64) the helper's Wine
started, then every direct-memory allocation of its ntdll was refused (0x80020023, "largest free block 0 MiB") while the
title had 11290 MiB free: sceKernelAllocateMainDirectMemory in an elfldr payload draws on the system partition. The child
now takes its direct memory with sceKernelAllocateDirectMemoryForApp within a cap the title sends in the hand-over frame;
the title (PW_CHILDREN=1 only) holds a reserve of slices it gives back one per start; Wine patch 1230 ends a helper's
free-area search instead of stepping through ntdll's own 512 GiB reservation for ever. Only ntdll.prx/ntdll.prx.elf
change among the Wine modules; RADV, DXVK, VKD3D-Proton and the prefix are unchanged."""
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
VERSION, PREVIOUS = '0.2.0-ps5steam.29', '0.2.0-ps5steam.28'
PATCH = '0099-ps5steam-direct-memory-for-the-child-loader-s-progra.patch'
WINE_PATCH = 'wine/patches/1230-ntdll-ps5-a-helper-process-s-free-area-search-ends.patch'
FILES = ['Makefile', 'native/child/pw_child.c', 'native/child/pw_child_dmem_ps5.c', 'native/child/pw_child_dmem_ps5.h',
         'native/pw_children_ps5.c', 'native/pw_children_ps5.h', 'native/pw_children_run.c', 'native/pw_children_run.h',
         'native/pw_prx_elf_ps5.c', 'native/pw_prx_elf_ps5.h', 'native/wine64_main.c', 'tests/test_pw_children_dmem.c',
         'tests/test_pw_children_rules.c', 'tests/test_pw_children_run.c', 'tools/build_native.sh', WINE_PATCH,
         'wine/ps5/children/pw_children_dmem.h', 'wine/ps5/children/pw_children_rules.h']
# .28's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('43e3cb9ea29d374ce428eab73ff7f44c18536b3fef207852b0d9cdcc3dc13e9a', 'f87cfe0d4e58adf92f9f8774ce3c2148db12bedb')
PREVIOUS_CHILD_LOADER = 'd462c34290c3b163e70df3c4fd773f6359d0826fd07e1f3f15c6aac49a3ced96'
PREVIOUS_TEMPLATE = 'ccd3680c834761acc1a09878eee66d4b3882f3adbf3d155c306192a97b9a093a'
PREVIOUS_SERIES = {'patches': 272, 'sha256': '75af2dae516ed71491bf2fe3d8006966d7bb25a68b6fb3d02155665b9af7cd80'}
PREVIOUS_MODULES = {'x86_64-unix/ntdll.prx': '42d5b2ddf30801affbae15ee5ab16f11269baeecf125d36099e54d9d0513ced8',
                    'x86_64-unix/ntdll.prx.elf': 'ac0257b79fc4f06be7f7c555f9d54b7472fdd3100f653081b1026c6ae0ec090d'}
# .29's pins (one build each, docs/RUNTIME_29.md section 4).
SERIES = {'patches': 273, 'sha256': '2321a1741c0252f86ec0bc4f6ca0363b573c7c390271d20a8dc3a98553697121'}
MODULES = {'x86_64-unix/ntdll.prx': '4403f05c44b8a8ddcdeeea3e28d391e3bc9fe8b3ef8d7d238f0f5a2994896e5a', 'x86_64-unix/ntdll.prx.elf': '730f61ff6eaec1bf02986f3234e16b465f0bd2f1eac8d707908ed44b6eaaef93'}
EBOOT = ('468c7da1ca5dee8b465ef67ac318278fdb0f93cd67715a7ff11cab8dfaefd685', '71c5ce94888d09616b077281347f6647d811e00d')
CHILD_LOADER = '66f0456bf1a232bd8c6ec6178713fd375cb97d1269447988edac9f71fef805c9'
TEMPLATE = 'b70086ba39d2ba1a970ccb984eacc4daa4d6d01000d4d4b5a5f0c42e34c7d2a3'
ZIP = '9e93e8749906c388f4a1f3e3100025c275d7019245f0b1c99dcc3b71c390c509'
APP = 'homebrew/PPSA99995/'
UNIX = APP + 'win/wine/lib/wine/x86_64-unix/'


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
    """Wine patch 1230 as the fork ships it (a new file in fork 0099)."""
    return '\n'.join(added(WINE_PATCH))


class Runtime29Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD_LOADER)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_own_pins(self):
        """Current, or fork.previous[.29] / previous_zip_sha256[.29] once a later release exists."""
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
        self.assertEqual(names.index(PATCH), 97)
        self.assertTrue(all(n > PATCH for n in names[98:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_series_and_modules(self):
        """273 patches (+1230); only ntdll.prx and ntdll.prx.elf change, .28's pins kept for the way back."""
        wine = lock()['wine_ps5']
        series = wine['wine_series']['previous'].get(VERSION, wine['wine_series'])
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS], PREVIOUS_SERIES)
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS], PREVIOUS_MODULES)
        self.assertTrue(any(a.startswith("1230 (the fork's 0099") for a in wine['wine_series']['added']))
        if is_current():
            for name, digest in MODULES.items():
                self.assertEqual(wine['modules_sha256'][name], digest, name)
        self.assertEqual([s for s in wine['ship'] if s.endswith('.prx.elf')], ['x86_64-unix/ntdll.prx.elf'])


class Patch0099(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), FILES)

    def test_rules(self):
        """The reserve, the slices and a program's books (pure, wine/ps5/children/pw_children_dmem.h)."""
        rules = '\n'.join(added('wine/ps5/children/pw_children_dmem.h'))
        for needle in ('#define PW_CHILDREN_DMEM_ENV "PW_CHILDREN_DMEM_MIB"', 'PW_CHILDREN_DMEM_DEFAULT_MIB = 1536,',
                       'PW_CHILDREN_DMEM_MIN_MIB = 256,', 'PW_CHILDREN_DMEM_MAX_MIB = 4096,',
                       'PW_CHILDREN_DMEM_SLICE_MIN_MIB = 64,', 'if (!n) return 0;',
                       'return running >= slices ? 0 : slices - running;',
                       'static inline int pw_child_dmem_claim( PwChildDmem *b, uint64_t bytes )',
                       'b->used = b->used > bytes ? b->used - bytes : 0;'):
            self.assertIn(needle, rules, needle)
        tests = '\n'.join(added('tests/test_pw_children_dmem.c'))
        self.assertIn('assert(pw_children_dmem_slice_mib(1536, 4) == 384);', tests)
        self.assertIn('test_pw_children_dmem', '\n'.join(added('Makefile')))

    def test_child_overrides(self):
        """The four libkernel functions the child's loader gives ntdll from pw_child_dmem_ps5.c, by NID."""
        glue = '\n'.join(added('native/child/pw_child_dmem_ps5.c'))
        for symbol, define in (('sceKernelAllocateMainDirectMemory', 'ALLOCATE_MAIN_NID'),
                               ('sceKernelAvailableDirectMemorySize', 'AVAILABLE_NID'),
                               ('sceKernelReleaseDirectMemory', 'RELEASE_NID'), ('sceKernelMapDirectMemory', 'MAP_NID')):
            self.assertRegex(glue, rf'#define {define} "{re.escape(nid(symbol))}"', symbol)
        for needle in ('status = sceKernelAllocateDirectMemoryForApp(0, (int64_t)sceKernelGetDirectMemorySize(), bytes, alignment, type,',
                       'if (status) status = sceKernelAllocateMainDirectMemory(bytes, alignment, type, offset);',
                       'status = pw_child_dmem_claim(&books, bytes) ? SCE_ENOMEM : 0;',
                       'if (protection & GPU_BITS) {', 'return left ? 0 : SCE_ENOMEM;'):
            self.assertIn(needle, glue, needle)
        loader = '\n'.join(added('native/pw_prx_elf_ps5.c'))
        self.assertIn('return extra_override ? extra_override(nid) : 0;   /* runtime .29: the program\'s direct memory */',
                      loader)
        child = '\n'.join(added('native/child/pw_child.c'))
        for needle in ('pw_child_dmem_ps5_init(pw_child_dmem_cap_bytes(frame.value));',
                       'pw_prx_elf_ps5_set_override(pw_child_dmem_ps5_override);',
                       'say("memory budget: flexible %lld MiB free, direct reserve %llu MiB, used %llu MiB, refusals %u (%s)"',
                       'say("memory budget: peak %llu MiB, %u allocations, %u releases, %u over the cap, %u GPU mappings refused (%s)"',
                       'memory_budget("start");', '(void)atexit(memory_at_exit);', 'memory_budget("failed");',
                       'setenv("WINE_PS5_HEAP_HEADROOM_MB", "0", 0)'):
            self.assertIn(needle, child, needle)
        self.assertIn('"$root/native/child/pw_child_dmem_ps5.c"', '\n'.join(added('tools/build_native.sh')))

    def test_title_reserve(self):
        """Only pw_children_ps5_start (PW_CHILDREN=1) takes the reserve; the hand-over carries the cap."""
        title = '\n'.join(added('native/pw_children_ps5.c'))
        for needle in ('dmem.reserve_mib = pw_children_dmem_reserve_mib(getenv(PW_CHILDREN_DMEM_ENV));',
                       '    dmem_start(run.max_running);\n', 'ps5.set_spawn(pw_children_ps5_spawn);',
                       'if (dmem.held && !dmem_give_locked()) { gave = 1; dmem.given++; }',
                       'dmem_balance_locked(stats.running, why);   /* runtime .29: slices of programs that ended */',
                       '"PW_WINE64 children direct reserve %u MiB: %u slices of %u MiB, held %u, per program %u MiB, status 0x%x"',
                       '"PW_WINE64 children direct reserve gave %u MiB to a start (%s): held %u of %u, given %u, taken back %u"'):
            self.assertIn(needle, title, needle)
        self.assertIn('pw_children_frame_set(&frame, PW_CHILDREN_HANDOVER, (int32_t)config.child_dmem_mib, 0, 0);',
                      added('native/pw_children_run.c')[-1])
        self.assertIn('return pw_children_ps5_spawn(spawn); }', '\n'.join(added('native/wine64_main.c')))

    def test_wine_1230(self):
        """In a helper only: the free-area search ends; the title's path is guarded by the role."""
        wine = wine_patch()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', wine)
        self.assertIn('Subject: [PATCH] ntdll: PS5: a helper process\'s free-area search ends.', wine)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', wine, re.M), ['dlls/ntdll/unix/virtual.c'])
        code = '\n'.join(line[1:] for line in wine.split('\n') if line.startswith('+') and not line.startswith('+++'))
        for needle in ('#include "pw_children_rules.h"',
                       'ps5_free_area_role = pw_children_role( getenv( PW_CHILDREN_ENV ), getenv( PW_CHILDREN_SERVER_FD_ENV ) );',
                       'const int memory_refused = errno == ENOMEM;  /* before ERR, which may change errno */',
                       'if (pw_children_free_area_stop( ps5_role(), ++ps5_free_area_refusals, 0 ))',
                       'if (ps5_free_area_stopped) goto stopped;',
                       'ERR( "helper process: the search for %p bytes ends after %u refused addresses%s\\n", (void *)size,'):
            self.assertIn(needle, code, needle)
        # the title's path: the role block sits inside the file's own __PROSPERO__ block (after ps5_gpu_overlaps, before
        # its #endif); every other added line is between an added #ifdef __PROSPERO__ and #endif
        hunks = re.split(r'(?m)^@@ ', wine.split('diff --git ', 1)[1])[1:]
        self.assertEqual(len(hunks), 6)
        for hunk in hunks:
            lines = hunk.split('\n')[1:]
            if '+#include "pw_children_rules.h"' in lines:
                self.assertIn('ps5_gpu_high && pw_wine_vm_overlaps', hunk)
                self.assertEqual([l for l in lines if l.startswith(' ')][-3:][0], ' #endif')
                continue
            depth = 0
            for line in lines:
                if line == '+#ifdef __PROSPERO__':
                    depth += 1
                elif line == '+#endif':
                    depth -= 1
                elif line.startswith('+') and line[1:].strip():
                    self.assertEqual(depth, 1, line)
            self.assertEqual(depth, 0)
        rules = '\n'.join(added('wine/ps5/children/pw_children_rules.h'))
        self.assertIn('enum { PW_CHILDREN_FREE_AREA_REFUSALS = 1024 };', rules)
        self.assertIn('    if (role != PW_CHILDREN_CHILD) return 0;\n    return memory_refused || refusals >= PW_CHILDREN_FREE_AREA_REFUSALS;',
                      rules)

    def test_message(self):
        text = patch_text().replace('\n', ' ').replace('  ', ' ')
        for needle in ('0x80020023', '11290 MiB', 'map_fixed_area out of memory for 7ffe0000-7ffe1000',
                       'sceKernelAllocateDirectMemoryForApp', 'PS5_MihawkOS', 'ee6f530', 'payload_allocate_direct'):
            self.assertIn(needle, text, needle)


class HostRules(unittest.TestCase):
    @unittest.skipUnless((FORK / 'tests/test_pw_children_dmem.c').is_file() and shutil.which('/usr/bin/clang'),
                         'no fork tree or clang')
    def test_fork_rules_under_sanitizers(self):
        """The fork's host tests of the reserve and of the free-area rule, ASan/UBSan, clang on the Mac."""
        with tempfile.TemporaryDirectory() as scratch:
            for test in ('test_pw_children_dmem', 'test_pw_children_rules'):
                binary = Path(scratch) / test
                subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                str(FORK / f'tests/{test}.c'), '-o', str(binary)], check=True, timeout=300)
                out = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
                self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
                self.assertIn(test[len('test_'):] + ': ok', out.stdout)


class Runtime29Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_29.md', 'docs/en/RUNTIME_29.md'):
            text = (ROOT / path).read_text()
            for needle in ('0099', '1230', EBOOT[0], EBOOT[1], CHILD_LOADER, ZIP, TEMPLATE, MODULES['x86_64-unix/ntdll.prx'],
                           'UPSTREAM-0.2.0-ps5steam.28.json', 'PW_CHILDREN_DMEM_MIB', 'memory budget',
                           'sceKernelAllocateDirectMemoryForApp', '7ffe0000'):
                self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_29.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_29.md').read_text())


PACKAGE = OUT / f'package/{VERSION}'
RUNTIME_ZIP = PACKAGE / f'ps5steam-runtime-{VERSION}.zip'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.29 not built')
class Runtime29Package(unittest.TestCase):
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
        self.assertIn(b'helper process: the search for %p bytes ends after %u refused addresses', ntdll)
        self.assertIn(b'memory budget: flexible %lld MiB free, direct reserve %llu MiB, used %llu MiB, refusals %u (%s)', child)
        self.assertIn(b'sceKernelAllocateDirectMemoryForApp', child)


if __name__ == '__main__':
    unittest.main()
