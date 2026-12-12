# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.28 (docs/RUNTIME_28.md): fork 0098, the C39 child loader maps the Wine Unix modules ntdll opens.
On the console (runtime .27, Antstream Arcade with PW_CHILDREN=1, a 32-bit CEF helper under WoW64) ntdll loaded in user
space, Wine started and connected, then ntdll's dlopen of wow64native's and wowprospero's Unix side went through the
kernel's sceKernelLoadStartModule and faulted at their first text page (0x800484000, 0x800494000). pw_child.elf now gives
every module it maps its own sceKernelLoadStartModule/StopUnloadModule/Dlsym: a Wine module is read from "<path>.elf" or
from the plaintext container the Wine build signs it as, its imports of ntdll/win32u resolve against their NID export
tables, a sibling it imports from is loaded first; "at 130" ... "at 136" lines, "at 120" names the lowest module (elfldr's
carrier at 0x400000). Wine, every Wine module, RADV, DXVK, VKD3D-Proton and the prefix are unchanged."""
import hashlib
import json
import re
import shutil
import struct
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
VERSION, PREVIOUS = '0.2.0-ps5steam.28', '0.2.0-ps5steam.27'
PATCH = '0098-ps5steam-the-child-loader-maps-the-Wine-modules-ntdl.patch'
FILES = ['native/child/pw_child.c', 'native/pw_prx_elf_ps5.c', 'native/pw_prx_elf_ps5.h', 'src/pw_prx_elf.c',
         'src/pw_prx_elf.h', 'tests/test_pw_prx_elf.c']
# .27's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('5d7522427b9dcb5b2e2a9866d7492539610642c7a57266b2a56d075f50b76353', '3fe6e9ba135e4ce1331fccfbb774eceea884f9d6')
PREVIOUS_CHILD_LOADER = '6696274421a7393c08dabcdf866677f49eff22d9cac47cce1837cafcf2a4cc11'
PREVIOUS_TEMPLATE = 'd730babfb042cc72dd498fe24498fc41818bc0ed305fcea6ab78e8c48031abfa'
SERIES = {'patches': 272, 'sha256': '75af2dae516ed71491bf2fe3d8006966d7bb25a68b6fb3d02155665b9af7cd80'}
# .28's pins (one build each, docs/RUNTIME_28.md section 4).
EBOOT = ('43e3cb9ea29d374ce428eab73ff7f44c18536b3fef207852b0d9cdcc3dc13e9a', 'f87cfe0d4e58adf92f9f8774ce3c2148db12bedb')
CHILD_LOADER = 'd462c34290c3b163e70df3c4fd773f6359d0826fd07e1f3f15c6aac49a3ced96'
TEMPLATE = 'ccd3680c834761acc1a09878eee66d4b3882f3adbf3d155c306192a97b9a093a'
ZIP = '72b2dcb0457bae43dde2a5891d728fcdf1c397401a9c6113be8ba6fad712b022'
UNIX = 'homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/'
# every Unix module of the package, ntdll first (as the child holds it before Wine starts)
MODULES = ['ntdll', 'wow64native', 'wowprospero', 'win32u', 'winevulkan', 'opengl32', 'wineps5', 'winedmo',
           'winegstreamer', 'ws2_32', 'crypt32', 'secur32', 'libgnutls', 'dwrite', 'xinput1_3', 'libfreetype', 'libvulkan',
           'wineserver']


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


class Runtime28Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD_LOADER)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_own_pins(self):
        """Current, or fork.previous[.28] / previous_zip_sha256[.28] once a later release exists."""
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
        for needle in ('sysophelper', 'GPL-3.0-or-later', 'LGPL-2.1-or-later', 'PS5_MihawkOS ee6f530', 'plaintext container'):
            self.assertIn(needle, entry['origin'])

    def test_series_order(self):
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        self.assertEqual([p['file'] for p in lock()['fork']['patches']], names)
        self.assertEqual(names.index(PATCH), 96)
        self.assertTrue(all(n > PATCH for n in names[97:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_unchanged(self):
        """No Wine change and no new shipped file: .27's series and modules (no previous_modules_sha256 entry for .27)."""
        wine = lock()['wine_ps5']
        series = wine['wine_series']['previous'].get(VERSION, wine['wine_series'])
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertNotIn(PREVIOUS, wine['previous_modules_sha256'])
        self.assertNotIn(PREVIOUS, wine['wine_series']['previous'])
        self.assertEqual([s for s in wine['ship'] if s.endswith('.prx.elf')], ['x86_64-unix/ntdll.prx.elf'])


class Patch0098(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), FILES)
        self.assertNotIn('wine/patches/', text)                                # no Wine patch
        self.assertNotIn('new file mode', text)

    def test_core(self):
        core = '\n'.join(added('src/pw_prx_elf.c'))
        for needle in ('int pw_prx_elf_from_self(const void *bytes, size_t size, void *out, size_t capacity, size_t *elf_size)',
                       'SELF_MAGIC = 0xEEF51454u, SELF_MAGIC_ALTERNATE = 0x1D3D154Fu',
                       'if (flags & (SELF_ENCRYPTED | SELF_COMPRESSED)) return PW_PRX_ELF_ERR_UNSUPPORTED;',
                       'uintptr_t pw_prx_elf_export(const PwPrxElfImage *image, const char *nid)',
                       "if (memcmp(text, nid, length) || text[length] != '#') continue;",
                       "return module[length] == 0 || module[length] == '.';",
                       'module->handle = PW_PRX_ELF_FIRST_HANDLE + (int32_t)registry->count;',
                       'case DT_SCE_SYMTABSZ: symtab_bytes = value; break;',
                       'image_contains(out, symtab, (size_t)count * ELF64_SYM_SIZE)) {'):
            self.assertIn(needle, core, needle)
        header = '\n'.join(added('src/pw_prx_elf.h'))
        self.assertIn('enum { PW_PRX_ELF_MODULES = 32, PW_PRX_ELF_PATH = 512, PW_PRX_ELF_MODULE_NAME = 64,', header)
        self.assertIn('PW_PRX_ELF_FIRST_HANDLE = 0x7fe00001 };', header)
        self.assertIn('    test_runtime28();', added('tests/test_pw_prx_elf.c'))

    def test_console_glue(self):
        glue = '\n'.join(added('native/pw_prx_elf_ps5.c'))
        # the NIDs the child takes from libkernel, each as prospero-nid computes it
        for symbol, define in (('sceKernelGetModuleInfo', 'MODULE_INFO_NID'), ('sceKernelLoadStartModule', 'LOAD_START_NID'),
                               ('sceKernelStopUnloadModule', 'STOP_UNLOAD_NID'), ('sceKernelDlsym', 'DLSYM_NID')):
            self.assertRegex(glue, rf'#define {define} "{re.escape(nid(symbol))}"', symbol)
        for needle in ('if (!strcmp(nid, LOAD_START_NID)) return (uintptr_t)pw_prx_elf_ps5_wine_load_start;',
                       '(module = pw_prx_elf_registry_library(&registry, loader->libraries.names[index]))) {',
                       'if ((address = pw_prx_elf_export(&module->image, name))) { s->by_module++; return address; }',
                       'if (!ntdll) load_siblings(path, &loader->libraries, depth, s);',
                       'if (pw_prx_elf_from_self(bytes, size, NULL, 0, &elf_size) != PW_PRX_ELF_OK ||',
                       's->reason = PW_PRX_ELF_PS5_KERNEL_CONTAINER;', 'if (pw_prx_elf_routed(path, NULL)) {',
                       'handle = sceKernelLoadStartModule(path, argc, argv, flags, option, result);',
                       'point_of(PW_PRX_ELF_PS5_MODULE_UNLOAD, s);   /* the mapping stays: code may still point into it */',
                       'if (!module) return sceKernelGetModuleInfo(handle, info);',
                       '_Static_assert(PW_PRX_ELF_PS5_HANDLE == PW_PRX_ELF_FIRST_HANDLE'):
            self.assertIn(needle, glue, needle)
        self.assertNotIn('printf', glue)
        self.assertNotIn('.sprx", sizeof', glue)                               # no system library is loaded here
        header = '\n'.join(added('native/pw_prx_elf_ps5.h'))
        self.assertIn('PW_PRX_ELF_PS5_MODULE_NEXT = 10, PW_PRX_ELF_PS5_MODULE_LOADED, PW_PRX_ELF_PS5_MODULE_KERNEL,', header)
        self.assertIn('PW_PRX_ELF_PS5_DEPTH = 4,', header)

    def test_child_lines(self):
        text = '\n'.join(added('native/child/pw_child.c'))
        for needle in ('say("at 120: lowest module %s 0x%llx-0x%llx, this loader\'s text 0x%llx"',
                       'say("at 130: module %s user-space next, %lld bytes from %s, depth %d"',
                       'say("at 131: module %s user-space, status %d, %u segments, %u libraries, handle 0x%x"',
                       'say("at 131: module %s imports %u by Wine modules, %u by dlsym, %u by the kernel\'s table, %u ours, "',
                       'say("module %s: unresolved import %s"', 'say("at 132: module %s kernel (%s)"',
                       'say("at 133: module %s kernel, handle 0x%x"', 'say("at 134: module %s needs %s, loaded first"',
                       'say("at 135: module %s again, handle 0x%x, references %u"',
                       'say("at 136: module %s unload, handle 0x%x, references %u, kept mapped"'):
            self.assertIn(needle, text, needle)

    def test_message(self):
        text = patch_text().replace('\n', ' ').replace('  ', ' ')
        for needle in ('syscall fault 0xc0000005 at 800484000', 'wow64native.dll not loaded (c0000142)', '0x800494000',
                       'wzvqT4UqKX8', 'self --extract', '0x400000-0x584000', 'IA32_DESIGN.md'):
            self.assertIn(needle, text, needle)


class Runtime28Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_28.md', 'docs/en/RUNTIME_28.md'):
            text = (ROOT / path).read_text()
            for needle in ('0098', EBOOT[0], EBOOT[1], CHILD_LOADER, ZIP, TEMPLATE, 'UPSTREAM-0.2.0-ps5steam.27.json',
                           'at 130', 'at 136', 'wow64native', '0x400000'):
                self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_28.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_28.md').read_text())


PACKAGE = OUT / f'package/{VERSION}'
RUNTIME_ZIP = PACKAGE / f'ps5steam-runtime-{VERSION}.zip'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.28 not built')
class Runtime28Package(unittest.TestCase):
    def test_lock_copy_and_child(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['patches'][-1]['file'], PATCH)
        self.assertEqual((copy['fork']['eboot_sha256'], copy['fork']['eboot_build_id']), EBOOT)
        self.assertEqual(copy['fork']['child_loader_sha256'], CHILD_LOADER)
        self.assertIn('child_processes', json.loads((PACKAGE / 'package.json').read_text())['capabilities'])
        with zipfile.ZipFile(RUNTIME_ZIP) as archive:
            self.assertEqual(hashlib.sha256(archive.read('homebrew/PPSA99995/pw_child.elf')).hexdigest(), CHILD_LOADER)
            unix = sorted(n[len(UNIX):] for n in archive.namelist() if n.startswith(UNIX) and n != UNIX)
        self.assertEqual(sorted([m + '.prx' for m in MODULES] + ['ntdll.prx.elf']), unix)

    @unittest.skipUnless((FORK / 'src/pw_prx_elf.c').is_file() and shutil.which('/usr/bin/clang'), 'no fork tree or clang')
    def test_every_unix_module_loads_from_its_container(self):
        """The fork's core (ASan/UBSan, host) rebuilds each packaged Unix module from its container and loads it; every
        import of a Wine module resolves through that module's export table; a sibling is loaded first."""
        with tempfile.TemporaryDirectory() as scratch:
            binary, directory = Path(scratch) / 'harness', Path(scratch) / 'unix'
            directory.mkdir()
            with zipfile.ZipFile(RUNTIME_ZIP) as archive:
                for name in MODULES + ['ntdll.prx.elf']:
                    target = name if name.endswith('.elf') else name + '.prx'
                    (directory / target).write_bytes(archive.read(UNIX + target))
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', f'-I{FORK}',
                            str(ROOT / 'tests/runtime28_modules_harness.c'), str(FORK / 'src/pw_prx_elf.c'),
                            str(FORK / 'wine/ps5/pw_wine_prx.c'), '-o', str(binary)], check=True, timeout=300)
            out = subprocess.run([str(binary), 'load', str(directory), *MODULES], capture_output=True, text=True,
                                 timeout=300)
            self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
            lines = {m.group(1): m.group(0) for m in re.finditer(r'(?m)^module=(\S+) .*$', out.stdout)}
            self.assertEqual(sorted(lines), sorted(MODULES))
            for name, line in lines.items():
                self.assertIn(' load=0 segments=5 ', line, name)
                self.assertIn(' module_unresolved=0 ', line, name)
                self.assertIn(' module_start=1 ', line, name)
            for name, count in (('ntdll', 0), ('wow64native', 5), ('wowprospero', 13), ('win32u', 91), ('winevulkan', 8)):
                self.assertIn(f' by_module={count} ', lines[name], name)
            self.assertIn('module=ntdll load=0 segments=5 symbols=1004 ', lines['ntdll'])
            self.assertIn(' handle=0x7fe00001', lines['ntdll'])
            self.assertIn('held=18 failed=0\n', out.stdout)
            # a module whose siblings are not held yet: ntdll and win32u first, as on the console
            out = subprocess.run([str(binary), 'load', str(directory), 'winevulkan'], capture_output=True, text=True,
                                 timeout=300)
            self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
            self.assertRegex(out.stdout, r'needs ntdll\nmodule=ntdll load=0 .*\nneeds win32u\nmodule=win32u load=0 .*'
                                         r'by_module=91 .*\nmodule=winevulkan load=0 .*by_module=8 module_unresolved=0 ')
            # the rebuilt ntdll equals the shipped ntdll.prx.elf in its headers, PT_LOAD and PT_DYNAMIC bytes
            rebuilt = Path(scratch) / 'ntdll.rebuilt.elf'
            out = subprocess.run([str(binary), 'dump', str(directory / 'ntdll.prx'), str(rebuilt)], capture_output=True,
                                 text=True, timeout=60)
            self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
            ours, shipped = rebuilt.read_bytes(), (directory / 'ntdll.prx.elf').read_bytes()
        self.assertEqual(len(ours), len(shipped))
        phoff, phnum = struct.unpack_from('<Q', shipped, 0x20)[0], struct.unpack_from('<H', shipped, 0x38)[0]
        self.assertEqual(ours[:64 + 56 * phnum], shipped[:64 + 56 * phnum])
        compared = 0
        for i in range(phnum):
            kind, _, offset, _, _, filesz = struct.unpack_from('<IIQQQQ', shipped, phoff + 56 * i)
            if kind in (1, 2):
                self.assertEqual(ours[offset:offset + filesz], shipped[offset:offset + filesz], i)
                compared += 1
        self.assertEqual(compared, 6)                                          # five PT_LOADs and PT_DYNAMIC


if __name__ == '__main__':
    unittest.main()
