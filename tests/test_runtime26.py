# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.26 (docs/RUNTIME_26.md): fork 0096, the C39 child loader maps ntdll's unsigned ELF itself. On the
console (runtime .25, Antstream Arcade with PW_CHILDREN=1, elfldr on 9021) every child faulted inside the kernel's
sceKernelLoadStartModule of the fake-signed ntdll.prx ("at 102: ntdll step 1 (0)", "fault signal=11 ... at=102 module=none").
pw_child.elf now loads x86_64-unix/ntdll.prx.elf (the unsigned module ELF the Wine build signs into ntdll.prx, newly shipped)
with the user-space loader ported from PS5_MihawkOS ee6f530 (src/pw_prx_elf.c, native/pw_prx_elf_ps5.c, GPL-3.0-or-later)
and hands it to pw_wine_start_load as its load_start/module_info; PW_CHILD_KERNEL_LOADER=1 keeps the kernel's loader. The
title, Wine's other modules, RADV, DXVK, VKD3D-Proton and the prefix are unchanged."""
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
VERSION, PREVIOUS = '0.2.0-ps5steam.26', '0.2.0-ps5steam.25'
PATCH = '0096-ps5steam-the-child-loader-maps-ntdll-s-unsigned-ELF-.patch'
FILES = ['LICENSING.md', 'Makefile', 'native/child/pw_child.c', 'native/pw_prx_elf_ps5.c', 'native/pw_prx_elf_ps5.h',
         'src/pw_prx_elf.c', 'src/pw_prx_elf.h', 'tests/test_pw_prx_elf.c', 'tools/build_native.sh']
PORTED = ['native/pw_prx_elf_ps5.c', 'native/pw_prx_elf_ps5.h', 'src/pw_prx_elf.c', 'src/pw_prx_elf.h', 'tests/test_pw_prx_elf.c']
ELF_NAME = 'x86_64-unix/ntdll.prx.elf'
# .25's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('28b4ba290c57a6fbc6969d5965710fdeb3d11a86a21e3e563a0a2cd1868baeae', 'c4adb07eed69719b01bb58ae2fd3b114239eed07')
PREVIOUS_CHILD_LOADER = '3d8b3db81846d32930453f895378171d591cc1a7698248393bf36a855062d674'
PREVIOUS_TEMPLATE = '7327c153cd63c7648b8ef45834be1df3cdc1d5b6153f5a0f3125740ca5f366e9'
SERIES = {'patches': 272, 'sha256': '75af2dae516ed71491bf2fe3d8006966d7bb25a68b6fb3d02155665b9af7cd80'}
NTDLL = '42d5b2ddf30801affbae15ee5ab16f11269baeecf125d36099e54d9d0513ced8'
# .26's pins (two builds each, identical; docs/RUNTIME_26.md section 4).
NTDLL_ELF = 'ac0257b79fc4f06be7f7c555f9d54b7472fdd3100f653081b1026c6ae0ec090d'
NTDLL_ELF_SIZE = 1002572


def lock() -> dict:
    return json.loads(LOCK.read_text())


def series_of(wine: dict, version: str) -> dict:
    """The Wine series runtime `version` shipped: wine_series.previous of the first release at or after it that keeps one
    (a later release that changes the series files the old one under its own version, .29 under .28), else the current."""
    number = lambda v: int(v.rsplit('.', 1)[1])
    later = [v for v in wine['wine_series']['previous']
             if v.startswith('0.2.0-ps5steam.') and v.rsplit('.', 1)[1].isdigit() and number(v) >= number(version)]
    return wine['wine_series']['previous'][min(later, key=number)] if later else wine['wine_series']


def is_current() -> bool:
    return lock()['fork']['runtime_version'] == VERSION


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def modules_of(wine: dict, version: str) -> dict:
    """The shipped modules' pins as runtime `version` had them (test_runtime19's rule)."""
    number = lambda v: int(v.rsplit('.', 1)[1])
    modules = dict(wine['modules_sha256'])
    for v in sorted((v for v in wine['previous_modules_sha256'] if number(v) >= number(version)), key=lambda v: -number(v)):
        for name, digest in wine['previous_modules_sha256'][v].items():
            if digest is None: modules.pop(name, None)
            else: modules[name] = digest
    return modules


def patch_text() -> str:
    return (PATCHES / PATCH).read_text()


def parts(text: str) -> dict:
    return {part.split()[2][2:]: part for part in re.split(r'(?m)^(?=diff --git )', text)[1:]}


def added(path: str) -> list:
    """The + lines the patch gives `path`."""
    return [line[1:] for line in parts(patch_text())[path].split('\n') if line.startswith('+') and not line.startswith('+++')]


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


class Runtime26Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD_LOADER)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_patch_pinned_without_capability(self):
        entry = next(p for p in lock()['fork']['patches'] if p['file'] == PATCH)
        self.assertEqual(entry['sha256'], sha256(PATCHES / PATCH))
        self.assertEqual(entry['capabilities'], [])
        for needle in ('PS5_MihawkOS ee6f530', 'GPL-3.0-or-later', 'LGPL-2.1-or-later', 'PW_CHILD_KERNEL_LOADER=1'):
            self.assertIn(needle, entry['origin'])

    def test_series_order(self):
        # .26 is fork 0001-0096 (no 0009): 0096 is the last patch while .26 is current; a later release appends after it.
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        self.assertEqual([p['file'] for p in lock()['fork']['patches']], names)
        self.assertEqual(names.index(PATCH), 94)
        self.assertTrue(all(n > PATCH for n in names[95:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_series_and_modules(self):
        """Wine's series and every module stay .25's; ntdll.prx.elf is new (added, null under .25)."""
        wine = lock()['wine_ps5']
        series = series_of(wine, VERSION)   # current, or kept by a later release (.29)
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertNotIn(PREVIOUS, wine['wine_series']['previous'])            # .25's series is .26's
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS], {ELF_NAME: None})
        pins, old = modules_of(wine, VERSION), modules_of(wine, PREVIOUS)
        self.assertEqual(pins.pop(ELF_NAME), NTDLL_ELF)
        self.assertEqual(pins, old)
        self.assertEqual(pins['x86_64-unix/ntdll.prx'], NTDLL)
        self.assertIn(ELF_NAME, wine['ship'])
        self.assertIn(ELF_NAME, wine['added'])
        if wine['modules_sha256'][ELF_NAME] == NTDLL_ELF:   # sizes are kept for the current pins only (.29 rebuilt it)
            self.assertEqual(wine['modules_size'][ELF_NAME], NTDLL_ELF_SIZE)


class Patch0096(unittest.TestCase):
    def test_author_files_and_licences(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), FILES)
        for path in PORTED:
            part = parts(text)[path]
            self.assertIn('new file mode', part)
            self.assertIn('SPDX-License-Identifier: GPL-3.0-or-later', part)
            self.assertRegex(part, r'Ported from PS5_MihawkOS ee6f530 \S+ \(GPL-3.0-or-later, Mihawk\)')
        licensing = '\n'.join(added('LICENSING.md'))
        for needle in ('PS5_MihawkOS', '`ee6f530`', 'pw_child.elf', 'GPL-3.0-or-later', '`eboot.bin` does not contain them'):
            self.assertIn(needle, licensing)
        self.assertNotIn('wine/patches/', text)                                # no Wine patch

    def test_core_kept_and_extended(self):
        core = '\n'.join(added('src/pw_prx_elf.c'))
        for needle in ('int pw_prx_elf_load(const void *bytes, size_t size, uintptr_t preferred_base,',
                       'R_X86_64_RELATIVE = 8', 'ET_SCE_MODULE = 0xfe18', 'if (pw_prx_find_descriptor(out->segments, scan, &out->descriptor)',
                       'int pw_prx_elf_span(', 'int pw_prx_elf_libraries(', 'enum { DT_SCE_IMPORT_LIB = 0x61000049 };',
                       'int pw_prx_elf_library_index(', 'int pw_prx_elf_module_info(', 'int pw_prx_elf_protection_runs(',
                       'return !(kernel_loader && !strcmp(kernel_loader, "1"));'):
            self.assertIn(needle, core, needle)
        self.assertNotIn('strnlen', core)                                      # -std=c11 on glibc has no strnlen
        self.assertNotIn('WINE_PS5_PRX_LOADER', core)                          # MihawkOS's switch is not ours

    def test_console_glue(self):
        glue = '\n'.join(added('native/pw_prx_elf_ps5.c'))
        self.assertIn(f'#define MODULE_INFO_NID "{nid("sceKernelGetModuleInfo")}"', glue)
        self.assertEqual(nid('sceKernelGetModuleInfo'), 'kUpgrXIrz7Q')
        for needle in ('sceKernelReserveVirtualRange(&at, loader.span, 0, PAGE)', 'MAP_ANON | MAP_PRIVATE | MAP_FIXED',
                       'sceKernelJitCreateSharedMemory("pw-prx", bytes, PROT_READ | PROT_WRITE | PROT_EXEC, &fd)',
                       'kernel_mprotect(getpid(), (intptr_t)run->address, run->bytes, PROT_READ | PROT_EXEC)',
                       'kernel_dynlib_resolve(getpid(), (uint32_t)handle, nid)', 'sceKernelDlsym(handle, nid, &address)',
                       'return (uintptr_t)pw_prx_elf_ps5_module_info;', 'if (handle != PW_PRX_ELF_PS5_HANDLE) return sceKernelGetModuleInfo(handle, info);',
                       'memcpy(elf_path + length, ".elf", sizeof(".elf"));', 'PW_PRX_ELF_PS5_MAX_FILE'):
            self.assertIn(needle, glue, needle)
        self.assertNotIn('printf', glue)                                       # counters only; pw_child says the lines
        self.assertNotIn('module_start(', glue)                                # pw_wine_start_load calls it
        self.assertIn('    PW_PRX_ELF_PS5_HANDLE = 0x7fe00001,   /* never a kernel module handle */',
                      added('native/pw_prx_elf_ps5.h'))

    def test_child_lines_and_switch(self):
        lines = added('native/child/pw_child.c')
        text = '\n'.join(lines)
        points = re.findall(r'say\("at (\d+): ', text)
        self.assertEqual(points, [str(n) for n in range(121, 128)])
        for line in lines:
            if 'say("at ' in line:
                self.assertNotIn('%s', line, line)                             # numbers only
        self.assertIn('            say("unresolved import %s", s->unresolved_nid[i]);   /* a system symbol\'s NID */', lines)
        self.assertIn('    user_space = pw_prx_elf_wanted(getenv("PW_CHILD_KERNEL_LOADER"));', lines)
        self.assertIn('    static const PwWineStartOps elf_ops = { pw_prx_elf_ps5_load_start, pw_prx_elf_ps5_module_info, set_env, no_thread,', lines)
        self.assertIn('    if (!user_space && status != PW_OK && start.stage == PW_WINE_START_LOAD && boot.app0[0]) {', lines)
        self.assertIn('    AT(5, "ntdll next, prefix %d, user-space loader %d", config.prefix != NULL, user_space);', lines)
        self.assertIn('    checkpoint = 120 + point;', lines)
        self.assertIn('    const PwPrxElfImage *image = pw_prx_elf_ps5_image();', lines)

    def test_build_and_host_test(self):
        build = '\n'.join(added('tools/build_native.sh'))
        self.assertIn('"$root/src/pw_prx_elf.c" "$root/native/pw_prx_elf_ps5.c" -lpthread -o "$dist/pw_child.elf"', build)
        makefile = '\n'.join(added('Makefile'))
        self.assertIn('test_rule,test_pw_prx_elf,tests/test_pw_prx_elf.c src/pw_prx_elf.c wine/ps5/pw_wine_prx.c,', makefile)
        script = (ROOT / 'docker/runtime/build-title.sh').read_text()
        self.assertIn('build/host/test_pw_wine_start build/host/test_pw_prx_elf', script)
        self.assertIn('test_pw_wine_start test_pw_prx_elf', script.split('for test in', 1)[1])
        test = '\n'.join(added('tests/test_pw_prx_elf.c'))
        for needle in ('test_launcher_additions();', 'ehdr->e_type = 0xfe18;', 'n_dyn(7, 0x61000049',
                       '== PW_PRX_ELF_ERR_MAP);', 'pw_prx_elf_wanted("1") == 0'):
            self.assertIn(needle, test, needle)

    def test_message(self):
        text = patch_text().replace('\n', ' ').replace('  ', ' ')
        for needle in ('at 102: ntdll step 1 (0)', 'fault signal=11 addr=0x800484000', 'errno 92', 'kUpgrXIrz7Q',
                       'win32u', 'PW_CHILD_KERNEL_LOADER=1'):
            self.assertIn(needle, text, needle)


class Runtime26Scripts(unittest.TestCase):
    def test_wine_build_ships_the_elf(self):
        script = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        self.assertIn('cp "$work"/prx/ntdll.elf "$out/prx/ntdll.prx.elf"', script)
        self.assertIn('[[ -f $out/prx/ntdll.prx.elf ]] || fail', script)
        self.assertIn('sha256sum prx/*.prx prx/*.prx.elf', script)

    def test_ship_name(self):
        import importlib.util
        spec = importlib.util.spec_from_file_location('runtime_build_26', ROOT / 'scripts/runtime_build.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        self.assertTrue(module.ship_name_ok(ELF_NAME))
        self.assertFalse(module.ship_name_ok('x86_64-unix/ntdll.elf'))
        self.assertFalse(module.ship_name_ok('x86_64-windows/ntdll.prx.elf'))


class Runtime26Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_26.md', 'docs/en/RUNTIME_26.md'):
            text = (ROOT / path).read_text()
            for needle in ('0096', NTDLL_ELF, 'PW_CHILD_KERNEL_LOADER=1', 'UPSTREAM-0.2.0-ps5steam.25.json', 'PS5_MihawkOS',
                           'ntdll.prx.elf', 'at 127', 'win32u'):
                self.assertIn(needle, text, (path, needle))


PACKAGE = OUT / f'package/{VERSION}'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.26 not built')
class Runtime26Package(unittest.TestCase):
    def package(self) -> dict:
        return json.loads((PACKAGE / 'package.json').read_text())

    def test_lock_copy_and_elf(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['patches'][-1]['file'], PATCH)
        self.assertEqual(copy['wine_ps5']['modules_sha256'], modules_of(lock()['wine_ps5'], VERSION))
        self.assertEqual(copy['wine_ps5']['modules_sha256'][ELF_NAME], NTDLL_ELF)
        package = self.package()
        self.assertIn('child_processes', package['capabilities'])
        zips = sorted(PACKAGE.glob(f'ps5steam-runtime-{VERSION}.zip'))
        self.assertEqual(len(zips), 1)
        with zipfile.ZipFile(zips[0]) as archive:
            names = [n for n in archive.namelist() if n.endswith('/x86_64-unix/ntdll.prx.elf')]
            self.assertEqual(len(names), 1)
            data = archive.read(names[0])
            self.assertTrue(any(n.endswith('/x86_64-unix/ntdll.prx') for n in archive.namelist()))
        self.assertEqual(hashlib.sha256(data).hexdigest(), NTDLL_ELF)
        self.assertEqual(data[:4], b'\x7fELF')
        self.assertEqual(int.from_bytes(data[16:18], 'little'), 0xfe18)
        self.assertIn(b'PRXDESC1', data)
        self.assertIn(f'{nid("sceKernelGetModuleInfo")}#'.encode(), data)       # the import pw_child serves

    @unittest.skipUnless((FORK / 'src/pw_prx_elf.c').is_file() and shutil.which('/usr/bin/clang'), 'no fork tree or clang')
    def test_the_loader_core_loads_the_shipped_elf(self):
        """The fork's core (ASan/UBSan, host) loads the packaged ntdll.prx.elf as pw_child.elf does on the console."""
        with zipfile.ZipFile(next(PACKAGE.glob(f'ps5steam-runtime-{VERSION}.zip'))) as archive, \
                tempfile.TemporaryDirectory() as scratch:
            name = next(n for n in archive.namelist() if n.endswith('/x86_64-unix/ntdll.prx.elf'))
            elf = Path(scratch) / 'ntdll.prx.elf'
            elf.write_bytes(archive.read(name))
            binary = Path(scratch) / 'harness'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', f'-I{FORK}',
                            str(ROOT / 'tests/runtime26_prx_elf_harness.c'), str(FORK / 'src/pw_prx_elf.c'),
                            str(FORK / 'wine/ps5/pw_wine_prx.c'), '-o', str(binary)], check=True, timeout=300)
            out = subprocess.run([str(binary), str(elf)], capture_output=True, text=True, timeout=60)
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        text = out.stdout
        self.assertIn('libraries=0 tags=2 lib0=libSceLibcInternal lib1=libkernel', text)
        self.assertIn('load=0 segments=5 ', text)
        self.assertIn('module_start=1 wine_main=1 dl_adopt=1 set_spawn=1 set_thread_registry=1', text)
        self.assertIn('plain=0 module_info=2', text)
        self.assertIn('segment=0 offset=0 size=0x81740 prot=5', text)                  # text, read-execute
        self.assertIn('module_info=0 parsed=0 count=4 descriptor=0 same=1', text)      # found again, text skipped
        self.assertRegex(text, r'runs=\d+')


if __name__ == '__main__':
    unittest.main()
