# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.27 (docs/RUNTIME_27.md): fork 0097, the C39 child loader tries every libkernel candidate. On the
console (runtime .26, Antstream Arcade with PW_CHILDREN=1) the child's user-space load of ntdll.prx.elf said "at 124: imports
0 by dlsym, 66 by the kernel's table, 2 ours, 117 unresolved": every libSceLibcInternal import resolved, every libkernel one
failed against the first "libkernel*" module of the list alone, and the log lost the end of "at 127" (the title shut the
stream down before reading it). pw_child.elf now tries each libkernel* module of the list, then 0x1 and 0x2001, names the
candidates ("at 120") and counts what each resolved (a second "at 124" line), gives each unresolved NID its own stub; the
title drains a child's output before the shutdown. Wine, RADV, DXVK, VKD3D-Proton and the prefix are unchanged."""
import hashlib
import json
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
OUT = ROOT / '.toolchain/runtime'
FORK = ROOT / '.local/fork'
VERSION, PREVIOUS = '0.2.0-ps5steam.27', '0.2.0-ps5steam.26'
PATCH = '0097-ps5steam-the-child-loader-tries-every-libkernel-cand.patch'
FILES = ['native/child/pw_child.c', 'native/pw_children_run.c', 'native/pw_prx_elf_ps5.c', 'native/pw_prx_elf_ps5.h',
         'src/pw_prx_elf.c', 'src/pw_prx_elf.h', 'tests/test_pw_children_run.c', 'tests/test_pw_prx_elf.c']
# .26's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('5323c549f2b0b800c36cde106ed95d4d508218cb7fb489203d178778df2da8e7', 'd42fdea4e044192ad2c7d0b876aae8924ce65257')
PREVIOUS_CHILD_LOADER = '57c31c4bc93b40d04d0b380fb5685b6f2cce1de73e7616917010293f17deb783'
PREVIOUS_TEMPLATE = '9e3977cf32c189947ddff6e3a872d9c217faabe17cbebdf0c21b6561b1422c2a'
SERIES = {'patches': 272, 'sha256': '75af2dae516ed71491bf2fe3d8006966d7bb25a68b6fb3d02155665b9af7cd80'}
# .27's pins (docs/RUNTIME_27.md section 4).
EBOOT = ('5d7522427b9dcb5b2e2a9866d7492539610642c7a57266b2a56d075f50b76353', '3fe6e9ba135e4ce1331fccfbb774eceea884f9d6')
CHILD_LOADER = '6696274421a7393c08dabcdf866677f49eff22d9cac47cce1837cafcf2a4cc11'
TEMPLATE = 'd730babfb042cc72dd498fe24498fc41818bc0ed305fcea6ab78e8c48031abfa'
ZIP = '972f4fd2bdfc5518400ea3c4191150445ffaa6f0e7f7dabdbc266fa2dc340dc6'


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


def patch_text() -> str:
    return (PATCHES / PATCH).read_text()


def parts(text: str) -> dict:
    return {part.split()[2][2:]: part for part in re.split(r'(?m)^(?=diff --git )', text)[1:]}


def added(path: str) -> list:
    """The + lines the patch gives `path`."""
    return [line[1:] for line in parts(patch_text())[path].split('\n') if line.startswith('+') and not line.startswith('+++')]


class Runtime27Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD_LOADER)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_own_pins(self):
        """Current, or fork.previous[.27] / previous_zip_sha256[.27] once a later release exists."""
        fork, template = lock()['fork'], lock()['build']['template']
        pins = fork if is_current() else fork['previous'][VERSION]
        self.assertEqual((pins['eboot_sha256'], pins['eboot_build_id']), EBOOT)
        self.assertEqual(pins['child_loader_sha256'], CHILD_LOADER)
        self.assertEqual(template['zip_sha256'] if is_current() else template['previous_zip_sha256'][VERSION], TEMPLATE)

    def test_patch_pinned_without_capability(self):
        entry = next(p for p in lock()['fork']['patches'] if p['file'] == PATCH)
        self.assertEqual(entry['sha256'], sha256(PATCHES / PATCH))
        self.assertEqual(entry['capabilities'], [])
        for needle in ('sysophelper', 'GPL-3.0-or-later', 'LGPL-2.1-or-later', '0x1 and 0x2001'):
            self.assertIn(needle, entry['origin'])

    def test_series_order(self):
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        self.assertEqual([p['file'] for p in lock()['fork']['patches']], names)
        self.assertEqual(names.index(PATCH), 95)
        self.assertTrue(all(n > PATCH for n in names[96:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_unchanged(self):
        """No Wine change: .26's series and modules (no previous_modules_sha256 entry for .26)."""
        wine = lock()['wine_ps5']
        series = series_of(wine, VERSION)   # current, or kept by a later release (.29)
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertNotIn(PREVIOUS, wine['previous_modules_sha256'])
        self.assertNotIn(PREVIOUS, wine['wine_series']['previous'])


class Patch0097(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), FILES)
        self.assertNotIn('wine/patches/', text)                                # no Wine patch
        self.assertNotIn('new file mode', text)

    def test_candidates_core(self):
        core = '\n'.join(added('src/pw_prx_elf.c'))
        self.assertIn('uint32_t pw_prx_elf_kernel_candidates(', core)
        self.assertIn('!strncmp(names[i], "libkernel", 9) && handles[i] > 0 && !candidate_known(out, n, handles[i])', core)
        self.assertIn('listed = capacity - fixed_count;', core)
        self.assertIn('enum { PW_PRX_ELF_KERNEL_CANDIDATES = 8 };', added('src/pw_prx_elf.h'))
        self.assertIn('    test_kernel_candidates();', added('tests/test_pw_prx_elf.c'))

    def test_console_glue(self):
        glue = '\n'.join(added('native/pw_prx_elf_ps5.c'))
        for needle in ('#define SDK_KERNEL_HANDLE 0x1', 'static const int32_t fixed[] = { SDK_KERNEL_HANDLE, KERNEL_HANDLE };',
                       'pw_prx_elf_kernel_candidates(name_of, handles, (uint32_t)count, fixed,',
                       'if (libkernel) stats.by_candidate[i]++;', 'if ((address = lookup_kernel(name, 0))) return address;',
                       'if ((address = lookup_kernel(name, 1))) return address;', 'return unresolved_stub(name);',
                       '"pw_prx_elf: unresolved import "', '_Static_assert(sizeof(stubs) / sizeof(stubs[0]) == PW_PRX_ELF_PS5_STUBS',
                       'point(PW_PRX_ELF_PS5_MODULES);'):
            self.assertIn(needle, glue, needle)
        self.assertNotIn('kernel_module', glue)                                # the single first match is gone
        self.assertNotIn('printf', glue)
        header = '\n'.join(added('native/pw_prx_elf_ps5.h'))
        self.assertIn('PW_PRX_ELF_PS5_STUBS = 128', header)
        self.assertIn('PW_PRX_ELF_PS5_MODULES = 0, PW_PRX_ELF_PS5_READ,', header)

    def test_child_lines(self):
        lines = added('native/child/pw_child.c')
        text = '\n'.join(lines)
        self.assertIn('say("at 120: modules %u (list %d), libSceLibcInternal 0x%x, %u libkernel candidates"', text)
        self.assertIn('say("libkernel candidate %u: %s, handle 0x%x"', text)
        self.assertIn('say("at 124: libkernel by candidate %s; other libraries by a candidate %u"', text)
        # the only %s are a sanitised system library name and the counts string
        glue = '\n'.join(added('native/pw_prx_elf_ps5.c'))
        self.assertIn("c == '_' || c == '.' ||", glue)

    def test_title_drains_output(self):
        run = '\n'.join(added('native/pw_children_run.c'))
        for needle in ('enum { DRAIN_STEP_MS = 20, DRAIN_QUIET_MS = 60, DRAIN_MAX_MS = 500 };', 'static void drain_output(Child *child)',
                       '    drain_output(child);   /* its last lines say why */', 'child->received += (uint64_t)n;'):
            self.assertIn(needle, run, needle)
        test = '\n'.join(added('tests/test_pw_children_run.c'))
        self.assertIn('MODE_DIES', test)
        self.assertIn('while (recv(fd, sink, sizeof(sink), MSG_DONTWAIT) > 0) {}', test)
        self.assertIn('assert(logged(": pw_prx_elf: unresolved import AbCdEfGhIjK of ntdll was called"));', test)

    def test_message(self):
        text = patch_text().replace('\n', ' ').replace('  ', ' ')
        for needle in ('66 by the kernel\'s table, 2 ours, 117 unresolved', 'at 127: ntdll ma', 'soshutdown', 'mqQMh1zPPT8'):
            self.assertIn(needle, text, needle)


class Runtime27Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_27.md', 'docs/en/RUNTIME_27.md'):
            text = (ROOT / path).read_text()
            for needle in ('0097', EBOOT[0], CHILD_LOADER, ZIP, 'UPSTREAM-0.2.0-ps5steam.26.json', 'at 120', 'at 124',
                           'drain_output'):
                self.assertIn(needle, text, (path, needle))


PACKAGE = OUT / f'package/{VERSION}'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.27 not built')
class Runtime27Package(unittest.TestCase):
    def test_lock_copy(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['patches'][-1]['file'], PATCH)
        self.assertEqual((copy['fork']['eboot_sha256'], copy['fork']['eboot_build_id']), EBOOT)
        self.assertEqual(copy['fork']['child_loader_sha256'], CHILD_LOADER)
        self.assertIn('child_processes', json.loads((PACKAGE / 'package.json').read_text())['capabilities'])

    @unittest.skipUnless((FORK / 'src/pw_prx_elf.c').is_file() and shutil.which('/usr/bin/clang'), 'no fork tree or clang')
    def test_candidates_harness(self):
        """The fork's pure candidate choice (ASan/UBSan, host) on module lists shaped like an elfldr process's."""
        with tempfile.TemporaryDirectory() as scratch:
            binary = Path(scratch) / 'harness'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', f'-I{FORK}',
                            str(ROOT / 'tests/runtime27_candidates_harness.c'), str(FORK / 'src/pw_prx_elf.c'),
                            str(FORK / 'wine/ps5/pw_wine_prx.c'), '-o', str(binary)], check=True, timeout=300)
            out = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
        text = out.stdout
        self.assertIn('capacity=8\n', text)
        self.assertIn('elfldr=4 0x30/0 0x1/2 0x31/3 0x2001/-1\n', text)        # every libkernel*, then 0x2001
        self.assertIn('none=2 0x1/-1 0x2001/-1\n', text)
        self.assertIn('empty=2 0x1/-1 0x2001/-1\n', text)
        self.assertIn('many=8 0x10/0 0x11/1 0x12/2 0x13/3 0x14/4 0x15/5 0x1/-1 0x2001/-1\n', text)   # fixed ones kept
        self.assertIn('unnamed=2 0x2001/2 0x1/-1\n', text)                    # no name / bad handle skipped, no repeat


if __name__ == '__main__':
    unittest.main()
