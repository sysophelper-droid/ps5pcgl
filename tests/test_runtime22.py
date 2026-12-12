# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.22 (docs/RUNTIME_22.md): fork 0073 - in xinput mode (the game's Xbox controller) the touchpad's
click is XInput Back and Create is no XInput button (the console's capture menu, the title's combinations Options + Create
and Create + Triangle); dualsense and playstation (DualShock 4) modes unchanged. Only the title changes: every Wine module,
RADV and the components are .21's. The fork's own host test (tests/test_pw_wine_display.c, run by the title build in its
container) asserts the new table; here the patch, the mapping it leaves and the lock are checked."""
import hashlib
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
OUT = ROOT / '.toolchain/runtime'
VERSION, PREVIOUS = '0.2.0-ps5steam.22', '0.2.0-ps5steam.21'
PATCH = '0073-ps5steam-the-touchpad-is-the-Xbox-controller-s-Back-.patch'
CREATE, TOUCHPAD, OPTIONS, TRIANGLE = 0x1, 0x100000, 0x8, 0x1000
XI_BACK, XI_GUIDE, XI_START, XI_Y = 0x0020, 0x0400, 0x0010, 0x8000


def lock() -> dict:
    return json.loads(LOCK.read_text())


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


def table(lines) -> dict:
    """The pad_buttons pairs { dualsense, xinput } in lines, as a dict."""
    pairs = re.findall(r'\{ (0x[0-9a-f]+)u, (0x[0-9a-f]+)u \}', '\n'.join(lines))
    return {int(a, 16): int(b, 16) for a, b in pairs}


def tables() -> tuple:
    """The table before (context and removed lines) and after (context and added lines) fork 0073."""
    text = patch_text()
    hunk = text[text.index('pad_buttons[] = {'):text.index('};', text.index('pad_buttons[] = {'))]
    lines = hunk.splitlines()[1:]
    before = [l[1:] for l in lines if l[:1] in (' ', '-')]
    after = [l[1:] for l in lines if l[:1] in (' ', '+')]
    return table(before), table(after)


def xinput(mapping: dict, held: int) -> int:
    out = 0
    for dualsense, bit in mapping.items():
        if held & dualsense:
            out |= bit
    return out


class Runtime22Lock(unittest.TestCase):
    def test_version_and_rollback_pin(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         '6014da6d6ccd9f156dd9d006ef8984115c4d9c444f2131f937eb34c36814a0b5')
        # .22's title: the current pins, or (after runtime_build.py bump) its rollback pin.
        title = fork if fork['runtime_version'] == VERSION else fork['previous'][VERSION]
        self.assertEqual((title['eboot_sha256'], title['eboot_build_id']),
                         ('1ef231826749855823c04e62ed75f20ce0d7c37ea0977a5f62c09edfc8861839',
                          'e6e31c38c0fb53e19b91f4b1fc3b01f2d7340074'))
        template = lock()['build']['template']
        self.assertEqual(template['zip_sha256'] if fork['runtime_version'] == VERSION else template['previous_zip_sha256'][VERSION],
                         'd55bd8f6f11be7e2acc444c4eabe210949e740a964a08ff7a6f6e4c0b4d49701')
        self.assertEqual(template[f'files_{VERSION}'], 1932)

    def test_patch_pinned_without_capability(self):
        entry = next(p for p in lock()['fork']['patches'] if p['file'] == PATCH)
        self.assertEqual(entry['sha256'], hashlib.sha256((PATCHES / PATCH).read_bytes()).hexdigest())
        self.assertEqual(entry['capabilities'], [])
        caps = lock()['fork']['capabilities']
        self.assertIn('chromium_memory', caps)
        self.assertIn('game_locale', caps)
        self.assertEqual(len(caps), len(set(caps)))

    def test_series_order(self):
        # .22 is fork 0001-0073: 0073 is the last patch while .22 is current; a later release appends after it.
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        listed = [p['file'] for p in lock()['fork']['patches']]
        self.assertEqual(listed, names)
        self.assertEqual(names.index(PATCH), 71)                                   # 0001-0073 without 0009
        self.assertTrue(all(n > PATCH for n in names[72:]))
        if lock()['fork']['runtime_version'] == VERSION:
            self.assertEqual(names[-1], PATCH)


class Patch0073(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        files = re.findall(r'^diff --git a/(\S+) ', text, re.M)
        self.assertEqual(files, ['native/pw_wine_display.c', 'native/pw_wine_display.h', 'tests/test_pw_wine_display.c'])
        self.assertIn('Runtime 0.2.0-ps5steam.22', text)

    def test_mapping(self):
        before, after = tables()
        # .21 (upstream v0.2.0): Create Back, the touchpad Guide.
        self.assertEqual(before[CREATE], XI_BACK)
        self.assertEqual(before[TOUCHPAD], XI_GUIDE)
        # .22: the touchpad Back, Create nothing, nothing Guide.
        self.assertNotIn(CREATE, after)
        self.assertEqual(after[TOUCHPAD], XI_BACK)
        self.assertNotIn(XI_GUIDE, after.values())
        self.assertEqual(xinput(after, CREATE), 0)
        # Every other button as before.
        for button, bit in before.items():
            if button not in (CREATE, TOUCHPAD):
                self.assertEqual(after[button], bit, hex(button))
        self.assertEqual(len(after), len(before) - 1)
        self.assertEqual(len(set(after.values())), len(after))

    def test_combinations_reach_the_game_without_create(self):
        _, after = tables()
        # Options + Create (menu, quit) and Create + Triangle (input switch): the game never sees Back from Create, even
        # before the title withholds the combination.
        self.assertEqual(xinput(after, OPTIONS | CREATE), XI_START)
        self.assertEqual(xinput(after, TRIANGLE | CREATE), XI_Y)
        self.assertEqual(xinput(after, CREATE | TOUCHPAD), XI_BACK)

    def test_host_test_asserts_the_new_table(self):
        text = patch_text()
        test = text[text.index('diff --git a/tests/test_pw_wine_display.c'):]
        self.assertIn('+        { 0x8u, 0x0010u /* options: start */ }, { 0x100000u, 0x0020u /* touchpad: back */ },', test)
        self.assertIn('+    pad.core.previous_buttons = 0x1u;', test)
        self.assertIn("+        assert(pw_wine_game_pad(&pad, &xinput) == 1 && !(xinput.buttons & 0x0400u));", test)
        self.assertIn('-        { 0x100000u, 0x0400u /* touchpad: guide */ },', test)

    def test_other_modes_untouched(self):
        text = patch_text()
        for name in ('pw_wine_dualsense_state', 'pw_dualsense.h', 'pw_dualshock4', 'PW_DS_PAD_CREATE'):
            self.assertNotIn('+' + name, text.replace(' ', ''))
        self.assertNotIn('wine/patches/', text)


class Runtime22Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_22.md', 'docs/en/RUNTIME_22.md'):
            text = (ROOT / path).read_text()
            self.assertIn('0073', text, path)
            self.assertIn('1ef23182', text, path)
        self.assertIn('Back', (ROOT / 'docs/RUNTIME_22.md').read_text())
        for path in ('docs/GAME_PROFILES.md', 'docs/en/GAME_PROFILES.md'):
            self.assertIn('0.2.0-ps5steam.22', (ROOT / path).read_text(), path)


PACKAGE = OUT / f'package/{VERSION}'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.22 not built')
class Runtime22Package(unittest.TestCase):
    def test_lock_copy_and_title(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['eboot_sha256'], lock()['fork']['eboot_sha256'] if lock()['fork']['runtime_version'] == VERSION
                         else lock()['fork']['previous'][VERSION]['eboot_sha256'])
        self.assertEqual(copy['fork']['eboot_sha256'], '1ef231826749855823c04e62ed75f20ce0d7c37ea0977a5f62c09edfc8861839')
        self.assertEqual(copy['fork']['patches'][-1]['file'], PATCH)
        # .22's Wine modules: the current pins, or those kept for .22 once a later release changes them.
        self.assertEqual(copy['wine_ps5']['modules_sha256'], modules_of(lock()['wine_ps5'], VERSION))
        self.assertEqual(json.loads((PACKAGE / 'package.json').read_text())['eboot_sha256'], copy['fork']['eboot_sha256'])


if __name__ == '__main__':
    unittest.main()
