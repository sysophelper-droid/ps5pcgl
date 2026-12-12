# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.6 (docs/RUNTIME_06.md): the fork patches 0021-0024 against the app <-> runtime contract (§0):
the mouse wheel and side buttons (0021, Wine 0921), the 64-bit effects mask of the DualSense summary (0022), FAudio 26.10
in the XAudio2 modules (0023, Wine 0922 = Wine commit c23103d80838 verbatim), the gated capture experiment (0024)."""
import hashlib
import json
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'docker/runtime'))
import runtime_manifest as rm  # noqa: E402
from tests.leak_terms import leak_terms

LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.6'
NEW = ['0021', '0022', '0023', '0024']
# https://gitlab.winehq.org/wine/wine/-/commit/c23103d80838.patch (Alexandre Julliard, "faudio: Import upstream release 26.10.")
WINE_FAUDIO_PATCH_SHA256 = '61ff6864860ab23c944cd80cbc7db691893e13e29eb0993f4ad58d9ade1c7781'
XAUDIO = [f'{arch}-windows/xaudio2_{i}.dll' for arch in ('x86_64', 'i386') for i in range(10)]


def patch(number: str) -> Path:
    return next(PATCHES.glob(number + '-*.patch'))


def embedded(text: str, name: str) -> bytes:
    """The new file a fork patch adds at wine/patches/<name>, as the patch carries it."""
    lines = text.split('\n')
    start = lines.index(f'+++ b/wine/patches/{name}')
    out = []
    for line in lines[start + 2:]:          # after the @@ line
        if not line.startswith('+'):
            break
        out.append(line[1:])
    return ('\n'.join(out) + '\n').encode()


class Runtime06Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_and_capabilities(self):
        fork = self.pw['fork']
        # .6 is current or (since 0.2.0-ps5steam.7, docs/RUNTIME_07.md) the rollback pin.
        self.assertTrue(fork['runtime_version'] == '0.2.0-ps5steam.6' or '0.2.0-ps5steam.6' in fork['previous_runtime_versions'])
        self.assertIn('0.2.0-ps5steam.5', fork['previous_runtime_versions'])
        self.assertEqual(fork['previous']['0.2.0-ps5steam.5']['eboot_sha256'],
                         '702deecd366ac2741defada1145da0d169c7323e5c91b0eb2df79523a64210b7')
        self.assertIn('mouse_wheel', fork['capabilities'])
        self.assertIn('mouse_wheel', rm.CAPABILITIES)
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        self.assertEqual([n[:4] for n in listed if '0021' <= n[:4] <= '0024'], NEW)
        caps = {p['file'][:4]: p['capabilities'] for p in fork['patches']}
        self.assertEqual([caps[n] for n in NEW], [['mouse_wheel'], [], [], []])
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])

    def test_authors(self):
        for number in NEW:
            text = patch(number).read_text()
            with self.subTest(patch=number):
                self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
                [self.assertNotIn(term, text.lower()) for term in leak_terms()]
                self.assertNotIn('Claude', text)

    def test_wine_0922_is_wines_commit_unchanged(self):
        text = patch('0023').read_text()
        data = embedded(text, '0922-faudio-import-upstream-release-26-10.patch')
        self.assertEqual(hashlib.sha256(data).hexdigest(), WINE_FAUDIO_PATCH_SHA256)
        self.assertIn(b'From: Alexandre Julliard <julliard@winehq.org>', data)
        self.assertIn(b'voice->src.resampleOffset += (toResample << FIXED_PRECISION);', data)   # FAudio 2ead980
        for i in range(10):
            self.assertIn(f'xaudio2_{i}', text)
        wine = self.pw['wine_ps5']
        self.assertEqual(wine['wine_series']['previous'].get('0.2.0-ps5steam.6', wine['wine_series'])['patches'], 100)
        self.assertEqual(wine['wine_series']['previous']['0.2.0-ps5steam.5']['patches'], 98)

    def test_wine_0921_the_drivers_wheel(self):
        text = patch('0021').read_text()
        data = embedded(text, '0921-win32u-ps5-the-mouse-wheel-and-the-side-buttons.patch').decode()
        for token in ('MOUSEEVENTF_WHEEL', 'MOUSEEVENTF_HWHEEL', 'MOUSEEVENTF_XDOWN', 'MOUSEEVENTF_XUP', 'XBUTTON1',
                      'XBUTTON2', 'input.mi.mouseData = data;'):
            self.assertIn(token, data)
        self.assertIn('wine/patches/0921-win32u-ps5-the-mouse-wheel-and-the-side-buttons.patch', text)

    def test_shipped_modules(self):
        wine = self.pw['wine_ps5']
        six = wine['previous_modules_sha256'].get('0.2.0-ps5steam.6', wine['modules_sha256'])
        # unchanged from .6 through .14; .15 rebuilds XAudio2 with PC5's effect and voice fixes (Wine 1001/1002)
        fourteen = wine['previous_modules_sha256'].get('0.2.0-ps5steam.14', wine['modules_sha256'])
        for name in XAUDIO:
            self.assertEqual(six[name], fourteen[name])
        for name in ['x86_64-unix/win32u.prx'] + XAUDIO:
            self.assertIn(name, wine['ship'])
            self.assertRegex(wine['modules_sha256'][name], r'^[0-9a-f]{64}$')
        self.assertEqual(set(wine['modules_sha256']), set(wine['ship']))
        self.assertIn('0.2.0-ps5steam.5', wine['previous_modules_sha256'])
        self.assertEqual(wine['previous_modules_sha256']['0.2.0-ps5steam.5']['x86_64-unix/ntdll.prx'],
                         'a98e34f59455d55e8badde1365b0df3dd3c5b39f88616487e5be46b7ca766d4c')

    def test_contract_lines_in_the_title(self):
        text = ''.join(patch(n).read_text() for n in NEW)
        for line in ('PW_WINE64 hid mouse summary wheel=%llu tilt=%llu middle=%llu side=%llu buttons_seen=%#x',
                     'mouse buttons new=%#x seen=%#x', 'mouse wheel=%d tilt=%d', 'effects=0x%016llx',
                     'capture off share=%#x init=%#x prohibit=%#x screenshot=%#x disable=%#x active=%d',
                     'capture on permit=%#x terminate=%#x enable=%#x', 'PW_MOUSE_WHEEL_INVERT', 'PW_CAPTURE_OFF',
                     '"/capture-on"', 'capture unchanged gate=%s', 'capture on skipped=pending',
                     'PTHREAD_CREATE_DETACHED', '"mouse_wheel_up"', '"mouse_x1"'):
            self.assertIn(line, text)
        doc = (ROOT / 'docs/RUNTIME_06.md').read_text()
        # 0024 by default (the user's decision 2026-10-30): capture off unless PW_CAPTURE_OFF=0 or the capture-on file.
        self.assertNotIn('"/capture-off"', patch('0024').read_text())
        for word in ('effects=0x<16', 'mouse_wheel', 'PW_CAPTURE_OFF=0', 'capture-on', 'gate=<default|env|file>',
                     'hid mouse summary', 'capture off'):
            self.assertIn(word, doc)
        self.assertTrue((ROOT / 'docs/en/RUNTIME_06.md').is_file())


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.6 package in .toolchain/runtime')
class Runtime06Artifacts(unittest.TestCase):
    def test_package(self):
        # The package's own lock (the tree's moves on: 0.2.0-ps5steam.7, docs/RUNTIME_07.md).
        own = PACKAGE / 'UPSTREAM-0.2.0-ps5steam.6.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version'], manifest['template']), ('0.2.0-ps5steam.6',) * 3)
        self.assertEqual(manifest['capabilities'], [c for c in rm.CAPABILITIES if c in pw['fork']['capabilities']])
        self.assertEqual(package['eboot_sha256'], pw['fork']['eboot_sha256'])
        self.assertEqual(rm.check_document(manifest), [])
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(package['wine_modules']['win/wine/lib/wine/' + name], digest, name)
        self.assertEqual((PACKAGE / 'SHA256SUMS').read_text().split()[0], package['zip_sha256'])

    def test_eboot_and_modules(self):
        eboot = ROOT / '.toolchain/runtime/title-build/title/eboot.bin'
        if not eboot.is_file() or hashlib.sha256(eboot.read_bytes()).hexdigest() != json.loads(LOCK.read_text())['fork']['eboot_sha256']:
            self.skipTest('no 0.2.0-ps5steam.6 title build')
        data = eboot.read_bytes()
        for line in (b'hid mouse summary wheel=', b'effects=0x%016llx', b'capture off share=', b'libSceShare',
                     b'sceScreenShotDisable', b'/data/prospero-win/capture-on', b'capture unchanged gate=%s'):
            self.assertIn(line, data)
        built = ROOT / '.toolchain/runtime/wine-ps5/patched'
        win32u = built / 'prx/win32u.prx'
        if not win32u.is_file():
            self.skipTest('no wine-ps5 build')
        xa = (built / 'pe/x86_64-windows/xaudio2_7.dll').read_bytes()
        self.assertTrue(re.search(rb'XAudio2|xaudio', xa))


if __name__ == '__main__':
    unittest.main()
