# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.24 (docs/RUNTIME_24.md): fork 0094 = Wine patch 1163 - with PW_CHILDREN=1 the start of
wineboot.exe --init during the process's setup (run_wineboot, before the PEB has its process parameters) is refused again,
as in .22 and in .23 without the switch, instead of reading peb->ProcessParameters (NULL) in ps5_spawn_class (Wine 1160):
on the console Antstream Arcade died at startup (PW_WINE64 fault signal=0xb addr=0x68, ntdll offset 0x26027 =
NtCreateUserProcess+0x1317). Only ntdll.prx changes; the title only by its fork patch count. The guard lives inside Wine's
NtCreateUserProcess path (no pure header), so no fork host test covers it: the patch text is checked here."""
import hashlib
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
FORK_WINE = ROOT / '.local/fork/wine/patches'
OUT = ROOT / '.toolchain/runtime'
VERSION, PREVIOUS = '0.2.0-ps5steam.24', '0.2.0-ps5steam.23'
PATCH = '0094-ps5steam-wineboot-at-a-game-s-start-is-refused-again.patch'
WINE_PATCH = 'wine/patches/1163-ntdll-ps5-refuse-a-program-started-before-the-process-has-its-parameters.patch'
GUARD = '    if (!peb->ProcessParameters) return PW_CHILDREN_CLASS_NONE;'
# .23's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('8ca0db2706f48c697115ba37a67a77a07ba6f814b1c77eed5a2797fa4253c9b1', '585542196a2ef7b4cb69a4d68926d016cc85d89d')
PREVIOUS_CHILD_LOADER = '63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b'
PREVIOUS_TEMPLATE = '76411a1450cc1551eabf659f17bbc54d78b8765dc32d5a1464d845170eb9e89f'
PREVIOUS_SERIES = {'patches': 271, 'sha256': '8bdad88492b2b424258e63b194e6b4e3e92e5d7ac08b14fb1b9a514ebe0a0bb8'}
PREVIOUS_NTDLL = 'b2860244d7c9ff67222405c724d4e9fa239134fb2da35adc57ffc05adf10459b'
# .24's pins (two builds each, identical; docs/RUNTIME_24.md section 4).
EBOOT_SHA256 = '8f4d5c23cc830afce594d88f4b6230cce36f675875a1da0a46c319f061bac13b'
EBOOT_BUILD_ID = 'a8d3624ee6d89393554f72e81babce9a4add10c6'
CHILD_LOADER_SHA256 = '63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b'
TEMPLATE_SHA256 = '2601d4f6bd1b9bfeb3d7fbf3c5383eef2946ca5f51c4b6e6de14d332e8a156f3'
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
    """The shipped modules' pins as runtime `version` had them: the current pins with previous_modules_sha256 of
    `version` and of every later runtime laid over them, newest first (null: not shipped then); test_runtime19's rule."""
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
    """The diff of each file in a (format-patch) patch, by path."""
    return {part.split()[2][2:]: part for part in re.split(r'(?m)^(?=diff --git )', text)[1:]}


def wine_patch() -> str:
    """Wine patch 1163 as fork 0094 creates it (its + lines)."""
    part = parts(patch_text())[WINE_PATCH]
    return '\n'.join(line[1:] for line in part.split('\n')[1:] if line.startswith('+') and not line.startswith('+++'))


def current_or_previous(block: dict, key: str):
    return block[key] if is_current() else block['previous'][VERSION][key]


class Runtime24Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD_LOADER)
        template = lock()['build']['template']
        self.assertEqual(template['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_title_and_template_pins(self):
        fork = lock()['fork']
        title = fork if is_current() else fork['previous'][VERSION]
        if not title['eboot_sha256']:
            self.skipTest('the title of .24 is not pinned yet (runtime_build.py pin)')
        self.assertEqual((title['eboot_sha256'], title['eboot_build_id']), (EBOOT_SHA256, EBOOT_BUILD_ID))
        self.assertEqual(title['child_loader_sha256'], CHILD_LOADER_SHA256)
        template = lock()['build']['template']
        self.assertEqual(template['zip_sha256'] if is_current() else template['previous_zip_sha256'][VERSION], TEMPLATE_SHA256)

    def test_patch_pinned_without_capability(self):
        entry = next(p for p in lock()['fork']['patches'] if p['file'] == PATCH)
        self.assertEqual(entry['sha256'], sha256(PATCHES / PATCH))
        self.assertEqual(entry['capabilities'], [])
        self.assertIn('Wine patch 1163', entry['origin'])
        self.assertIn('LGPL-2.1-or-later', entry['origin'])
        caps = lock()['fork']['capabilities']
        self.assertIn('child_processes', caps)
        self.assertEqual(len(caps), len(set(caps)))

    def test_series_order(self):
        # .24 is fork 0001-0094 (no 0009): 0094 is the last patch while .24 is current; a later release appends after it.
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        self.assertEqual([p['file'] for p in lock()['fork']['patches']], names)
        self.assertEqual(names.index(PATCH), 92)
        self.assertTrue(all(n > PATCH for n in names[93:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_series_and_modules(self):
        wine = lock()['wine_ps5']
        series = series_of(wine, VERSION)   # current, or kept by a later release (.29)
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertEqual({k: wine['wine_series']['previous'][PREVIOUS][k] for k in ('patches', 'sha256')}, PREVIOUS_SERIES)
        # Only ntdll.prx changes: .23's is kept for the way back.
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS], {'x86_64-unix/ntdll.prx': PREVIOUS_NTDLL})
        pins, old = modules_of(wine, VERSION), modules_of(wine, PREVIOUS)
        self.assertEqual(pins['x86_64-unix/ntdll.prx'], NTDLL)
        self.assertEqual(old['x86_64-unix/ntdll.prx'], PREVIOUS_NTDLL)
        self.assertEqual({k for k in pins if pins[k] != old.get(k)}, {'x86_64-unix/ntdll.prx'})
        self.assertEqual(set(pins), set(old))
        self.assertTrue(any('1163' in entry for entry in wine['wine_series']['added']))


class Patch0094(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), [WINE_PATCH])
        self.assertIn('new file mode', parts(text)[WINE_PATCH])
        wine = wine_patch()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', wine)
        self.assertIn('Subject: [PATCH] ntdll: PS5: Refuse a program started before the process has', wine)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', wine, re.M), ['dlls/ntdll/unix/process.c'])

    def test_wine_1163_adds_the_null_guard(self):
        wine = wine_patch()
        body = wine[wine.index('diff --git'):]
        new = [line[1:] for line in body.split('\n') if line.startswith('+') and not line.startswith('+++')]
        gone = [line for line in body.split('\n') if line.startswith('-') and not line.startswith('---')]
        self.assertIn(GUARD, new)
        self.assertEqual(gone, [])                                   # only added lines
        self.assertEqual([l for l in new if not l.lstrip().startswith(('/*', '*'))], [GUARD])
        # The guard comes after the switch's early return and before anything is allocated or read.
        hunk = body[body.index('@@'):]
        lines = [l[1:] for l in hunk.split('\n')[1:]]
        self.assertLess(lines.index('    if (!ps5_spawn || role == PW_CHILDREN_OFF) return PW_CHILDREN_CLASS_NONE;'), lines.index(GUARD))
        self.assertLess(lines.index(GUARD), next(i for i, l in enumerate(lines) if 'malloc( PW_CHILDREN_IMAGE_MAX )' in l))
        self.assertIn('static unsigned int ps5_spawn_class(', hunk.split('\n')[0])

    def test_the_read_it_guards_is_1160s(self):
        source = next(FORK_WINE.glob('1160-*.patch'), None) if FORK_WINE.is_dir() else None
        if source is None:
            self.skipTest('no fork checkout (.local/fork)')
        text = source.read_text()
        self.assertIn('+    ps5_utf8( &peb->ProcessParameters->ImagePathName, self, PW_CHILDREN_IMAGE_MAX );', text)
        self.assertIn('+    if (!ps5_spawn || role == PW_CHILDREN_OFF) return PW_CHILDREN_CLASS_NONE;', text)

    def test_message(self):
        wine, fork = wine_patch(), patch_text()
        for text in (wine, fork):
            for needle in ('PW_CHILDREN=1', 'Antstream Arcade', '0x26027', 'NtCreateUserProcess+0x1317', 'run_wineboot',
                           'wineboot.exe --init', 'c00000bb'):
                self.assertIn(needle, text.replace('\n', ' ').replace('  ', ' '), needle)
        self.assertIn('Nothing changes off the console.', wine)


class Runtime24Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_24.md', 'docs/en/RUNTIME_24.md'):
            text = (ROOT / path).read_text()
            for needle in ('0094', '1163', EBOOT_SHA256[:16], 'PW_CHILDREN', 'UPSTREAM-0.2.0-ps5steam.23.json', '0x26027'):
                self.assertIn(needle, text, (path, needle))


PACKAGE = OUT / f'package/{VERSION}'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.24 not built')
class Runtime24Package(unittest.TestCase):
    def test_lock_copy_title_and_modules(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        fork = lock()['fork']
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['eboot_sha256'], EBOOT_SHA256)
        self.assertEqual(copy['fork']['eboot_sha256'], current_or_previous(fork, 'eboot_sha256'))
        self.assertEqual(copy['fork']['patches'][-1]['file'], PATCH)
        self.assertEqual(copy['wine_ps5']['modules_sha256'], modules_of(lock()['wine_ps5'], VERSION))
        self.assertEqual(copy['wine_ps5']['modules_sha256']['x86_64-unix/ntdll.prx'], NTDLL)
        package = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual(package['eboot_sha256'], EBOOT_SHA256)
        self.assertIn('child_processes', package['capabilities'])


if __name__ == '__main__':
    unittest.main()
