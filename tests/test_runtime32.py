# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.32 (docs/RUNTIME_32.md): fork 0102 with Wine patch 1233, native WoW64 in the C39 helper
processes. On the console (runtime .31, Antstream Arcade with PW_CHILDREN=1) the 32-bit CEF renderer, a helper process
started through elfldr, logged "native WoW64 caps 0: libkernel syscall 0, sysarch 0" and ran on the wowprospero
translator: Wine patch 0883 looks for the kernel's syscall instruction in the title's libkernel (handle 0x2001,
libkernel.sprx), and a helper's libkernel is libkernel_sys.sprx at handle 0x1. Now the child loader hands ntdll a syscall
instruction of its own text, which only a helper takes, only after 0883's proof; one more helper line says where it came
from. Only ntdll.prx/ntdll.prx.elf change among the Wine modules; pw_child.elf and the title's eboot.bin are rebuilt;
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
VERSION, PREVIOUS = '0.2.0-ps5steam.32', '0.2.0-ps5steam.31'
PATCH = '0102-ps5steam-native-WoW64-in-helper-processes-through-th.patch'
WINE_PATCH = ('wine/patches/1233-ntdll-ps5-a-helper-process-takes-the-child-loader-s-syscall-instruction-for-native-'
              'wow64.patch')
FILES = ['Makefile', 'native/child/pw_child.c', 'tests/test_build_wine_ps5.py', 'tests/test_pw_children_kernel.c', 'tools/build_host_wine.sh', 'tools/build_wine_ps5.sh', WINE_PATCH,
         'wine/ps5/children/pw_children_kernel.h']
# .31's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('7ba9b53fed85db4c21abf9637e9994996a6476f8d940b689a526eacaec3ab7e8', '156515ddf26794f77977a75e526f9822f7d71bd1')
PREVIOUS_CHILD_LOADER = '72a781c3f985d5f8d21f420ab2a030bbaed2d95a939af3f2d9824a522e52b3e2'
PREVIOUS_TEMPLATE = '78f148d36cbb87d8025f14011f7c07f68bb2834c492ac431a1dfc440c321b7c9'
PREVIOUS_SERIES = {'patches': 275, 'sha256': 'f9a1dd6e9b0b65adb77218c443a2c320c9b0065670b881840dbb721a63c7aac3'}
PREVIOUS_MODULES = {'x86_64-unix/ntdll.prx': '1966f6214fa3ab907d218167e3dcdd34a1dde5c6f284bf643918e0731245abb3',
                    'x86_64-unix/ntdll.prx.elf': '3370250306a70a19ccf3970af582f5698aaa4f5f739ca0306a1057041e6ef945'}
# .32's pins (one build each, docs/RUNTIME_32.md section 4).
SERIES = {'patches': 276, 'sha256': '10526efbdb59d07fcf068e3bb2d133079826cacae7a65bf13b9373a56c9b52ec'}
MODULES = {'x86_64-unix/ntdll.prx': '024444efd225e586ca473ec04bdbab878308f94569ebfa6321cb0d7669939462', 'x86_64-unix/ntdll.prx.elf': '5398321565be098f97360e444e5e1cfb8ba7fdd883ae832990c16b6295dd9354'}
EBOOT = ('e7b1e84bf9508bda56e6cf47ddf80ccaaff2e9cdd8a9a79ac160a5234d0967a9', 'c02a3e74fb37bf257e97a8ac786c0334facb8fc7')
CHILD_LOADER = 'd9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5'
TEMPLATE = '0dd86dbd57b638659563fb34098ce5e49b5d475096106cf4a01ddeb22d19fef4'
ZIP = 'e041e7bf5a91431bf6f8c54558490bf6cc1bbb23c1a49b35e12f2c5a1b20211e'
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
    """Wine patch 1233 as the fork ships it (a new file in fork 0102)."""
    return '\n'.join(added(WINE_PATCH))


class Runtime32Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD_LOADER)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_own_pins(self):
        """Current, or fork.previous[.32] / previous_zip_sha256[.32] once a later release exists."""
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
        self.assertEqual(names.index(PATCH), 100)
        self.assertTrue(all(n > PATCH for n in names[101:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_series_and_modules(self):
        """276 patches (+1233); only ntdll.prx and ntdll.prx.elf change, .31's pins kept for the way back."""
        wine = lock()['wine_ps5']
        series = wine['wine_series']['previous'].get(VERSION, wine['wine_series'])
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS], PREVIOUS_SERIES)
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS], PREVIOUS_MODULES)
        self.assertTrue(any(a.startswith("1233 (the fork's 0102") for a in wine['wine_series']['added']))
        if is_current():
            for name, digest in MODULES.items():
                self.assertEqual(wine['modules_sha256'][name], digest, name)
        self.assertEqual([s for s in wine['ship'] if s.endswith('.prx.elf')], ['x86_64-unix/ntdll.prx.elf'])


class Patch0102(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), FILES)

    def test_loader_gives_its_syscall_instruction(self):
        child = '\n'.join(added('native/child/pw_child.c'))
        for needle in ('"pw_child_syscall:\\n\\t"', '"syscall\\n\\t"', '"jb 1f\\n\\t"', '"movq $-1,%rax\\n\\t"',
                       'pw_prx_lookup(start.descriptor, "__wine_ps5_set_helper_syscall");',
                       'if (set_syscall) set_syscall((uintptr_t)pw_child_syscall);',
                       'say("native WoW64: this loader\'s syscall instruction %s", set_syscall ? "given to ntdll"'):
            self.assertIn(needle, child, needle)
        # handed over before Wine's thread starts (signal_init_process runs on it)
        text = parts(patch_text())['native/child/pw_child.c']
        self.assertNotIn('AT(10', '\n'.join(added('native/child/pw_child.c')))
        self.assertIn('AT(9, "hooks set, Wine\'s environment next");', text)

    def test_rules(self):
        rules = '\n'.join(added('wine/ps5/children/pw_children_kernel.h'))
        for needle in ('#define PW_CHILDREN_KERNEL_SWITCH "PW_CHILD_NATIVE_WOW64"',
                       'if (found) { how = PW_CHILDREN_KERNEL_LIBKERNEL; chosen = found; }',
                       'else if (!helper) reason = PW_CHILDREN_KERNEL_WHY_NOT_HELPER;',
                       'return value && value[0] == \'0\' && !value[1];',
                       '"wine-ps5: helper native caps: syscall gadget %#llx from %s, sysarch %s, ldt %s, "'):
            self.assertIn(needle, rules, needle)
        build = '\n'.join(added('tools/build_wine_ps5.sh'))
        self.assertIn('cp "$root/wine/ps5/children/pw_children_kernel.h" "$tree/dlls/ntdll/unix/pw_children_kernel.h" ||', build)
        self.assertIn('"$root/wine/ps5/children/pw_children_kernel.h"; } |', build)
        self.assertIn('__wine_ps5_set_helper_syscall \\', build)
        self.assertIn('children/pw_children_kernel.h:dlls/ntdll/unix', '\n'.join(added('tools/build_host_wine.sh')))
        self.assertIn('test_pw_children_kernel', '\n'.join(added('Makefile')))

    def test_wine_1233(self):
        """Only a helper takes the loader's instruction, after 0883's own search; PS5 only."""
        wine = wine_patch()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', wine)
        self.assertIn("Subject: [PATCH] ntdll: PS5: a helper process takes the child loader's syscall", wine)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', wine, re.M), ['dlls/ntdll/unix/signal_x86_64.c'])
        code = '\n'.join(added('dlls/ntdll/unix/signal_x86_64.c', wine))
        for needle in ('void __wine_ps5_set_helper_syscall( uintptr_t entry )',
                       'if (!sceKernelGetModuleInfo( 0x2001, info ))',
                       'if (ps5_children_role() == PW_CHILDREN_CHILD)',
                       'pw_helper_how = pw_children_kernel_choose( 1, getenv( PW_CHILDREN_KERNEL_SWITCH ), pw_native_kernel.syscall,',
                       'if (pw_helper_how == PW_CHILDREN_KERNEL_LOADER)',
                       'if (pw_native_kernel.syscall && !(pw_helper_frame = pw_native_frame_verified()))',
                       'ldt_errno = sysarch( PW_CHILDREN_KERNEL_I386_GET_LDT, &ldt ) < 0 ? (errno > 0 ? errno : 1) : 0;'):
            self.assertIn(needle, code, needle)
        # the title's search is the same call as before (only its early return became a condition)
        removed = [l[1:] for l in parts(wine)['dlls/ntdll/unix/signal_x86_64.c'].split('\n')
                   if l.startswith('-') and not l.startswith('---')]
        self.assertIn('    if (sceKernelGetModuleInfo( 0x2001, info )) return;', removed)
        self.assertEqual(len(removed), 4)


class HostRules(unittest.TestCase):
    @unittest.skipUnless((FORK / 'tests/test_pw_children_kernel.c').is_file() and shutil.which('/usr/bin/clang'),
                         'no fork tree or clang')
    def test_fork_rules_under_sanitizers(self):
        """The helper's syscall rules (choice, proof, line) and the helper roles, ASan/UBSan, clang on the Mac."""
        with tempfile.TemporaryDirectory() as scratch:
            for test in ('test_pw_children_kernel', 'test_pw_children_rules'):
                binary = Path(scratch) / test
                subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                str(FORK / f'tests/{test}.c'), '-o', str(binary)], check=True, timeout=300)
                out = subprocess.run([str(binary)], capture_output=True, text=True, timeout=300)
                self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
                self.assertIn(test[len('test_'):] + ': ok', out.stdout)


class Runtime32Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_32.md', 'docs/en/RUNTIME_32.md'):
            text = (ROOT / path).read_text()
            for needle in ('0102', '1233', EBOOT[0], EBOOT[1], CHILD_LOADER, ZIP, TEMPLATE, MODULES['x86_64-unix/ntdll.prx'],
                           MODULES['x86_64-unix/ntdll.prx.elf'], 'UPSTREAM-0.2.0-ps5steam.31.json',
                           'helper native caps', 'PW_CHILD_NATIVE_WOW64', 'NtContinue', 'NtRaiseException',
                           'wow64native initialized', 'unifdef'):
                self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_32.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_32.md').read_text())


PACKAGE = OUT / f'package/{VERSION}'
RUNTIME_ZIP = PACKAGE / f'ps5steam-runtime-{VERSION}.zip'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.32 not built')
class Runtime32Package(unittest.TestCase):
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
            child = archive.read(APP + 'pw_child.elf')
        self.assertIn(b'wine-ps5: helper native caps: syscall gadget %#llx from %s', ntdll)
        self.assertIn(b'wine-ps5: helper process: native WoW64 caps %#x', ntdll)   # .31's line stays
        self.assertIn(b'__wine_ps5_set_helper_syscall', ntdll)
        self.assertIn(b'__wine_ps5_set_helper_syscall', child)
        self.assertIn(b"native WoW64: this loader's syscall instruction %s", child)


if __name__ == '__main__':
    unittest.main()
