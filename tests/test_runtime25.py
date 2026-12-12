# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.25 (docs/RUNTIME_25.md): fork 0095, diagnostics of the C39 child loader, title side only. On the
console (app 1.2.2, runtime .24, Antstream Arcade with PW_CHILDREN=1) pw_child.elf got through HELLO, HANDOVER and HELD and then
ended without a word (PW_CHILDREN ... how=output-closed lines=1, step=ready errno=54). pw_child.elf now says numbered
checkpoints ("at <n>: ...", with the steps of pw_wine_start_load through the optional PwWineStartOps.progress) and one line for a
fatal signal before Wine has handlers (native/pw_children_fault.c, host-tested); the title writes its PW_CHILDREN lines into the
session log too (pw_diagnostics_log). Wine, RADV, DXVK, VKD3D-Proton and the prefix are unchanged."""
import hashlib
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
OUT = ROOT / '.toolchain/runtime'
VERSION, PREVIOUS = '0.2.0-ps5steam.25', '0.2.0-ps5steam.24'
PATCH = '0095-ps5steam-the-child-loader-says-where-it-stops-a-fata.patch'
FILES = ['Makefile', 'native/child/pw_child.c', 'native/pw_children_fault.c', 'native/pw_children_fault.h',
         'native/pw_children_ps5.c', 'native/wine64_main.c', 'src/pw_wine_start.c', 'src/pw_wine_start.h',
         'tests/test_pw_children_fault.c', 'tests/test_pw_wine_start.c', 'tools/build_native.sh']
# .24's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('8f4d5c23cc830afce594d88f4b6230cce36f675875a1da0a46c319f061bac13b', 'a8d3624ee6d89393554f72e81babce9a4add10c6')
PREVIOUS_CHILD_LOADER = '63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b'
PREVIOUS_TEMPLATE = '2601d4f6bd1b9bfeb3d7fbf3c5383eef2946ca5f51c4b6e6de14d332e8a156f3'
# .25's pins (two builds each, identical; docs/RUNTIME_25.md section 4).
EBOOT_SHA256 = '28b4ba290c57a6fbc6969d5965710fdeb3d11a86a21e3e563a0a2cd1868baeae'
EBOOT_BUILD_ID = 'c4adb07eed69719b01bb58ae2fd3b114239eed07'
CHILD_LOADER_SHA256 = '3d8b3db81846d32930453f895378171d591cc1a7698248393bf36a855062d674'
TEMPLATE_SHA256 = '7327c153cd63c7648b8ef45834be1df3cdc1d5b6153f5a0f3125740ca5f366e9'
SERIES = {'patches': 272, 'sha256': '75af2dae516ed71491bf2fe3d8006966d7bb25a68b6fb3d02155665b9af7cd80'}
NTDLL = '42d5b2ddf30801affbae15ee5ab16f11269baeecf125d36099e54d9d0513ced8'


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


def removed(path: str) -> list:
    return [line[1:] for line in parts(patch_text())[path].split('\n') if line.startswith('-') and not line.startswith('---')]


def current_or_previous(block: dict, key: str):
    return block[key] if is_current() else block['previous'][VERSION][key]


class Runtime25Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD_LOADER)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_title_loader_and_template_pins(self):
        fork = lock()['fork']
        title = fork if is_current() else fork['previous'][VERSION]
        if not title['eboot_sha256']:
            self.skipTest('the title of .25 is not pinned yet (runtime_build.py pin)')
        self.assertEqual((title['eboot_sha256'], title['eboot_build_id']), (EBOOT_SHA256, EBOOT_BUILD_ID))
        # pw_child.elf changes in .25 (it did not in .24): pin took the new loader.
        self.assertEqual(title['child_loader_sha256'], CHILD_LOADER_SHA256)
        self.assertNotEqual(CHILD_LOADER_SHA256, PREVIOUS_CHILD_LOADER)
        template = lock()['build']['template']
        self.assertEqual(template['zip_sha256'] if is_current() else template['previous_zip_sha256'][VERSION], TEMPLATE_SHA256)

    def test_patch_pinned_without_capability(self):
        entry = next(p for p in lock()['fork']['patches'] if p['file'] == PATCH)
        self.assertEqual(entry['sha256'], sha256(PATCHES / PATCH))
        self.assertEqual(entry['capabilities'], [])
        self.assertIn('LGPL-2.1-or-later', entry['origin'])
        caps = lock()['fork']['capabilities']
        self.assertIn('child_processes', caps)
        self.assertEqual(len(caps), len(set(caps)))

    def test_series_order(self):
        # .25 is fork 0001-0095 (no 0009): 0095 is the last patch while .25 is current; a later release appends after it.
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        self.assertEqual([p['file'] for p in lock()['fork']['patches']], names)
        self.assertEqual(names.index(PATCH), 93)
        self.assertTrue(all(n > PATCH for n in names[94:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_unchanged(self):
        wine = lock()['wine_ps5']
        series = series_of(wine, VERSION)   # current, or kept by a later release (.29)
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertNotIn(PREVIOUS, wine['wine_series']['previous'])       # .24's series is .25's
        self.assertNotIn(PREVIOUS, wine['previous_modules_sha256'])       # no module changes from .24
        pins, old = modules_of(wine, VERSION), modules_of(wine, PREVIOUS)
        self.assertEqual(pins, old)
        self.assertEqual(pins['x86_64-unix/ntdll.prx'], NTDLL)


class Patch0095(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), FILES)
        for path in ('native/pw_children_fault.c', 'native/pw_children_fault.h', 'tests/test_pw_children_fault.c'):
            self.assertIn('new file mode', parts(text)[path])
            self.assertIn('SPDX-License-Identifier: LGPL-2.1-or-later', parts(text)[path])
        self.assertNotIn('wine/patches/', text)                            # title side only

    def test_checkpoints_say_numbers_only(self):
        lines = added('native/child/pw_child.c')
        points = [l for l in lines if re.search(r'\bAT\(\d+,', l)]
        self.assertEqual([int(re.search(r'AT\((\d+),', l).group(1)) for l in points], list(range(1, 12)))
        steps = [l for l in lines if 'say("at %d: ntdll step' in l]
        self.assertEqual(len(steps), 2)
        for line in points + steps:                                       # never a path, name or value of the environment
            self.assertNotIn('%s', line, line)
        self.assertIn('    const int at = 100 + stage * 2 + done;', lines)
        # The loader's start ops carry the progress callback.
        self.assertIn('                                              load_progress };', lines)

    def test_fault_handler(self):
        lines = '\n'.join(added('native/child/pw_child.c'))
        self.assertIn('static const int signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGSYS };', lines)
        self.assertIn('sigaltstack(&stack, NULL)', lines)
        self.assertIn('SA_SIGINFO | SA_RESETHAND | (on_stack ? SA_ONSTACK : 0)', lines)
        self.assertIn('_exit(128 + sig);', lines)
        self.assertIn('UCONTEXT_RIP = 224', lines)
        handler = lines[lines.index('static void fault(int sig'):lines.index('static int fault_report(void)')]
        for call in ('snprintf', 'say(', 'malloc', 'pthread_mutex', 'printf'):
            self.assertNotIn(call, handler, call)                         # async-signal-safe: write(2) only
        self.assertIn('(void)!write(1, line, n);', handler)
        fault = '\n'.join(added('native/pw_children_fault.c'))
        self.assertNotIn('printf', fault)
        self.assertIn('" module=none"', fault)
        self.assertIn('" ntdll_segment="', fault)
        test = '\n'.join(added('tests/test_pw_children_fault.c'))
        self.assertIn('pw_child ffffffff: fault signal=-2147483648 addr=0xffffffffffffffff pc=0xffffffffffffffff ', test)
        makefile = '\n'.join(added('Makefile'))
        self.assertIn('test_rule,test_pw_children_fault,tests/test_pw_children_fault.c native/pw_children_fault.c,', makefile)
        self.assertIn('"$root/native/pw_children_fault.c"', '\n'.join(added('tools/build_native.sh')))

    def test_progress_op(self):
        header = '\n'.join(added('src/pw_wine_start.h'))
        self.assertIn('    void (*progress)(int stage, int done, long long value);', header)
        start = added('src/pw_wine_start.c')
        self.assertIn('    if (ops->progress) ops->progress(stage, done, value);', start)
        self.assertIn('    progress(ops, PW_WINE_START_MODULE_START, 0, module_start != NULL);', start)
        # The title passes no callback: its start is as before.
        self.assertIn('        sceKernelLoadStartModule, sceKernelGetModuleInfo, set_env, start_thread, NULL };',
                      added('native/wine64_main.c'))
        self.assertEqual(len(added('native/wine64_main.c')), 1)
        self.assertIn('1.0=0;1.1=68;2.0=0;2.1=0;3.0=2;3.1=0;4.1=1;5.0=1;5.1=0;6.0=1;6.1=1;',
                      '\n'.join(added('tests/test_pw_wine_start.c')))

    def test_children_lines_in_the_session_log(self):
        lines = added('native/pw_children_ps5.c')
        self.assertIn('#include "pw_diagnostics.h"', lines)
        self.assertIn('#define PS5LOG_LOG(...) pw_diagnostics_log(__VA_ARGS__)', lines)
        self.assertEqual(removed('native/pw_children_ps5.c'), [])

    def test_message(self):
        text = patch_text().replace('\n', ' ').replace('  ', ' ')
        for needle in ('PW_CHILDREN=1', 'Antstream Arcade', 'how=output-closed after_s=0 lines=1', 'step=ready errno=54',
                       'HELD', 'session-N.log', 'SIGKILL'):
            self.assertIn(needle, text, needle)

    def test_title_build_runs_the_new_host_tests(self):
        script = (ROOT / 'docker/runtime/build-title.sh').read_text()
        self.assertIn('build/host/test_pw_children_fault build/host/test_pw_wine_start', script)
        self.assertIn('test_pw_children_fault test_pw_wine_start', script.split('for test in', 1)[1])


class Runtime25Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_25.md', 'docs/en/RUNTIME_25.md'):
            text = (ROOT / path).read_text()
            for needle in ('0095', EBOOT_SHA256[:16], CHILD_LOADER_SHA256, 'PW_CHILDREN', 'UPSTREAM-0.2.0-ps5steam.24.json',
                           'errno=54', 'module=none', 'ntdll_segment'):
                self.assertIn(needle, text, (path, needle))


PACKAGE = OUT / f'package/{VERSION}'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.25 not built')
class Runtime25Package(unittest.TestCase):
    def test_lock_copy_title_and_modules(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        fork = lock()['fork']
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['eboot_sha256'], EBOOT_SHA256)
        self.assertEqual(copy['fork']['eboot_sha256'], current_or_previous(fork, 'eboot_sha256'))
        self.assertEqual(copy['fork']['child_loader_sha256'], CHILD_LOADER_SHA256)
        self.assertEqual(copy['fork']['patches'][-1]['file'], PATCH)
        self.assertEqual(copy['wine_ps5']['modules_sha256'], modules_of(lock()['wine_ps5'], VERSION))
        package = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual(package['eboot_sha256'], EBOOT_SHA256)
        self.assertIn('child_processes', package['capabilities'])


if __name__ == '__main__':
    unittest.main()
