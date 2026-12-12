# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.33 (docs/RUNTIME_33.md): fork 0103 with Wine patch 1234, the PS5 user driver's shown view follows
the window a Vulkan surface was made for. On the console (app 1.2.9, runtime .32) Call of Juarez's pointer stayed in the
top-left corner and mouse look stopped at that box's edge: its Java front window was the last GDI frame before DXVK took
the screen, and the driver recomputes its view (the box it keeps the pointer in, Wine 0670) only for GDI frames. Only
win32u.prx changes among the Wine modules; the title is rebuilt (fork 0084's host test vectors were rewritten to
documentation addresses, so the series' commit ids and the eboot build id change); pw_child.elf, RADV, DXVK, VKD3D-Proton and
the prefix are unchanged."""
import hashlib
import json
import re
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
OUT = ROOT / '.toolchain/runtime'
VERSION, PREVIOUS = '0.2.0-ps5steam.33', '0.2.0-ps5steam.32'
PATCH = '0103-ps5steam-the-shown-view-follows-the-window-a-Vulkan-.patch'
WINE_PATCH = 'wine/patches/1234-win32u-ps5-the-shown-view-follows-the-vulkan-window.patch'
# .32's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('e7b1e84bf9508bda56e6cf47ddf80ccaaff2e9cdd8a9a79ac160a5234d0967a9', 'c02a3e74fb37bf257e97a8ac786c0334facb8fc7')
PREVIOUS_TEMPLATE = '0dd86dbd57b638659563fb34098ce5e49b5d475096106cf4a01ddeb22d19fef4'
PREVIOUS_SERIES = {'patches': 276, 'sha256': '10526efbdb59d07fcf068e3bb2d133079826cacae7a65bf13b9373a56c9b52ec'}
PREVIOUS_MODULES = {'x86_64-unix/win32u.prx': 'a0fc21d1b51f74066a742299ff2c80a3c1d14cf904056cf03c1137a74f2b12a3'}
# .33's pins (one build each, docs/RUNTIME_33.md section 4).
SERIES = {'patches': 277, 'sha256': 'fac272379087e2aa483e7ef12be7e57aeb04d8c75854365bfc5a23caf63eedae'}
MODULES = {'x86_64-unix/win32u.prx': '54706779602c8bb6007c31cbf2ab26cd333c5c80c7f74c6d2f656cc9031e8099'}
EBOOT = ('6ab4703105cd49717fa4001e2dbd122415b5a44835b9cab63596a17ef3ad092e', 'fe369c6cc385972d8c844a0ef11fedcc369ba1af')
CHILD_LOADER = 'd9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5'   # unchanged since .32
TEMPLATE = '289e8120ed9a42f9e4f724f458334b5d95897f446368f92ee1950dcb16247a9d'
ZIP = '490e49f85c09d87cf61622fa37529f7539ac34a6f467b936da0abd0d01780a66'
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
    return [line[1:] for line in parts(text or patch_text())[path].split('\n')
            if line.startswith('+') and not line.startswith('+++')]


def wine_patch() -> str:
    return '\n'.join(added(WINE_PATCH))


class Runtime33Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], CHILD_LOADER)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_own_pins(self):
        """Current, or fork.previous[.33] / previous_zip_sha256[.33] once a later release exists."""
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
        self.assertEqual(names.index(PATCH), 101)
        self.assertTrue(all(n > PATCH for n in names[102:]))
        if is_current():
            self.assertEqual(names[-1], PATCH)

    def test_wine_series_and_modules(self):
        """277 patches (+1234); only win32u.prx changes, .32's pin kept for the way back."""
        wine = lock()['wine_ps5']
        series = wine['wine_series']['previous'].get(VERSION, wine['wine_series'])
        self.assertEqual({k: series[k] for k in ('patches', 'sha256')}, SERIES)
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS], PREVIOUS_SERIES)
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS], PREVIOUS_MODULES)
        self.assertTrue(any(a.startswith("1234 (the fork's 0103") for a in wine['wine_series']['added']))
        if is_current():
            for name, digest in MODULES.items():
                self.assertEqual(wine['modules_sha256'][name], digest, name)


class Patch0103(unittest.TestCase):
    def test_author_and_files(self):
        text = patch_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', text, re.M), [WINE_PATCH])

    def test_wine_1234(self):
        """The Vulkan surface's top-level window is remembered; view_rect and move_cursor follow it while it is shown."""
        wine = wine_patch()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', wine)
        self.assertIn('Subject: [PATCH] win32u: PS5: The shown view follows the window a Vulkan', wine)
        self.assertEqual(re.findall(r'^diff --git a/(\S+) ', wine, re.M), ['dlls/win32u/ps5drv.c'])
        code = '\n'.join(added('dlls/win32u/ps5drv.c', wine))
        for needle in ('static HWND vulkan_window;',
                       'struct ps5_window *shown = find_window( vulkan_window );',
                       'if (shown && shown->shown && intersect_rect( &box, &shown->visible, &content )) return box;',
                       'shown = vulkan_window ? view_rect() : view;',
                       'HWND root = NtUserGetAncestor( client->hwnd, GA_ROOT );',
                       'if (!vulkan_window) ERR( "wine-ps5: the shown view follows the Vulkan window\\n" );',
                       'vulkan_window = root ? root : client->hwnd;'):
            self.assertIn(needle, code, needle)
        removed = [l[1:] for l in parts(wine)['dlls/win32u/ps5drv.c'].split('\n') if l.startswith('-') and not l.startswith('---')]
        self.assertEqual(removed, ['    shown = view;'])   # the GDI path is untouched


class Runtime33Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_33.md', 'docs/en/RUNTIME_33.md'):
            text = (ROOT / path).read_text()
            for needle in ('0103', '1234', '0084', EBOOT[0], EBOOT[1], CHILD_LOADER, ZIP, TEMPLATE, MODULES['x86_64-unix/win32u.prx'],
                           'UPSTREAM-0.2.0-ps5steam.32.json', 'wine-ps5: the shown view follows the Vulkan window', 'Call of Juarez'):
                self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_33.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_33.md').read_text())


PACKAGE = OUT / f'package/{VERSION}'
RUNTIME_ZIP = PACKAGE / f'ps5steam-runtime-{VERSION}.zip'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.33 not built')
class Runtime33Package(unittest.TestCase):
    def test_lock_copy_and_module(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['patches'][-1]['file'], PATCH)
        self.assertEqual((copy['fork']['eboot_sha256'], copy['fork']['eboot_build_id']), EBOOT)
        self.assertEqual(sha256(RUNTIME_ZIP), ZIP)
        with zipfile.ZipFile(RUNTIME_ZIP) as archive:
            self.assertEqual(hashlib.sha256(archive.read(APP + 'pw_child.elf')).hexdigest(), CHILD_LOADER)
            win32u = archive.read(UNIX + 'win32u.prx')
        self.assertEqual(hashlib.sha256(win32u).hexdigest(), MODULES['x86_64-unix/win32u.prx'])
        self.assertIn(b'wine-ps5: the shown view follows the Vulkan window', win32u)


if __name__ == '__main__':
    unittest.main()
