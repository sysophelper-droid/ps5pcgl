# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.14 (docs/RUNTIME_14.md): Horizon Zero Dawn drew its first ten frames and then a black screen, its
loop still running: it shows its window without activating it, and the PS5 driver gave a window the foreground only in
ProcessEvents, which runs when the title posts keyboard or mouse input; played with a pad (DualSense -> libScePad) the game
never had the foreground ("input api ... focus=0 focus_changes=0"). Wine patch 1000 (fork 0041) gives the foreground to a
top-level window shown while no window has it; PW_FOREGROUND_ON_SHOW=0 leaves it as it was. tools/build_wine_ps5.sh accepts
patch numbers up to 9999 (0999 was the last free one)."""
import hashlib
import json
import sys
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'docker/runtime'))
import runtime_manifest as rm  # noqa: E402
from tests.leak_terms import leak_terms

LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.14'
VERSION, PREVIOUS = '0.2.0-ps5steam.14', '0.2.0-ps5steam.13'
WINE_1000 = 'wine/patches/1000-win32u-ps5-a-window-shown-while-none-has-the-foreground-takes-it.patch'


def patch(number: str) -> str:
    return next(PATCHES.glob(number + '-*.patch')).read_text()


def new_file(text: str, path: str) -> str:
    """A file the patch creates (the + lines of its hunk)."""
    lines = text.split('\n')
    start = lines.index(f'+++ b/{path}')
    out = []
    for line in lines[start + 2:]:
        if not line.startswith('+'):
            break
        out.append(line[1:])
    return '\n'.join(out) + '\n'


class Runtime14Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_and_patches(self):
        fork = self.pw['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertTrue(rm.version_ok(VERSION))
        # .13, on the console since 2026-11-02, is the rollback pin
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         '7c0bd922104473b7bf666f4e0cd6df4c2a501dea587384bbf741421730e18fd0')
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        text = patch('0041')
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        self.assertNotIn('Claude', text)
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])
        wine = self.pw['wine_ps5']
        if fork['runtime_version'] == VERSION:
            self.assertEqual(wine['wine_series']['patches'], 110)
            self.assertEqual(wine['wine_series']['previous'][PREVIOUS]['patches'], 109)
            before = wine['previous_modules_sha256'][PREVIOUS]
            changed = sorted(name for name, digest in wine['modules_sha256'].items() if before.get(name) != digest)
            self.assertEqual(changed, ['x86_64-unix/win32u.prx'])   # only the PS5 driver (ps5drv.c)

    def test_wine_1000(self):
        text = patch('0041')
        data = new_file(text, WINE_1000)
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', data)
        for token in ('static void take_foreground( HWND hwnd, UINT swp_flags )', 'getenv( "PW_FOREGROUND_ON_SHOW" )',
                      'take = !foreground && enabled;', 'if (take) NtUserSetForegroundWindow( hwnd );',
                      'report_focus( NtUserGetForegroundWindow() );', 'if (repaint) take_foreground( hwnd, swp_flags );',
                      '"wine-ps5: window shown: foreground %s, flags %#x, %s\\n"', 'if (logged < 8)'):
            self.assertIn(token, data)
        # the series check takes numbers up to 9999 (fork 0041 changes the script, not Wine's tools/)
        self.assertIn('+        [ "$number" -ge 100 ] && [ "$number" -le 9999 ] ||', text)
        self.assertIn('+            fail "patch number outside 0100-9999: $patch"', text)

    def test_docs(self):
        for path in ('docs/RUNTIME_14.md', 'docs/en/RUNTIME_14.md'):
            doc = (ROOT / path).read_text()
            for word in ('PW_FOREGROUND_ON_SHOW=0', 'Horizon Zero Dawn', '1151640', 'focus=0 focus_changes=0', 'window shown',
                         'take_foreground', PREVIOUS, '1000'):
                self.assertIn(word, doc, path)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.14 package in .toolchain/runtime')
class Runtime14Artifacts(unittest.TestCase):
    def test_package(self):
        own = PACKAGE / f'UPSTREAM-{VERSION}.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version'], manifest['template']), (VERSION,) * 3)
        self.assertEqual(package['eboot_sha256'], pw['fork']['eboot_sha256'])
        self.assertEqual(rm.check_document(manifest), [])
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(package['wine_modules']['win/wine/lib/wine/' + name], digest, name)
        with zipfile.ZipFile(next(PACKAGE.glob('*.zip'))) as z:
            win32u = next((z.read(n) for n in z.namelist() if n.endswith('x86_64-unix/win32u.prx')), None)
        if win32u is not None:
            self.assertIn(b'PW_FOREGROUND_ON_SHOW', win32u)
            self.assertIn(b'wine-ps5: window shown', win32u)


if __name__ == '__main__':
    unittest.main()
