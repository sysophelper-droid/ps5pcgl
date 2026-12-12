# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.15 (docs/RUNTIME_15.md): game fixes ported from PC5 (bornaradusin/PC5 v2.2.2) and Playden's
runtime (leolobato/prospero-win 7cccb5d). Fork 0042: Wine patches 1001-1060, unchanged but for 1012's default (4 GiB only
for large-address-aware images unless PW_LARGE_ADDRESS_AWARE=1), each naming where it came from; the PE modules they change
are rebuilt. Fork 0043: OPENSSL_ia32cap for every game (as Proton). Fork 0044: the title runs from the newest sandbox."""
import hashlib
import json
import re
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
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.15'
VERSION, PREVIOUS = '0.2.0-ps5steam.15', '0.2.0-ps5steam.14'
NEW_PE = ('kernelbase', 'd3d9', 'dxcore', 'nsi', 'd3dx11_43', 'gdi32', 'wined3d', 'rtworkq', 'amd_ags_x64', 'xlive',
          'crtdll', 'msvcr70', 'msvcr71', 'msvcr80', 'msvcr90', 'msvcr100', 'msvcr110', 'msvcr120', 'msvcrt', 'msvcrtd', 'ucrtbase')


def patch(number: str) -> str:
    return next(PATCHES.glob(number + '-*.patch')).read_text(errors='replace')


def nested(text: str) -> dict:
    """The Wine patches a fork patch creates: {file name: its text}."""
    out, lines = {}, text.split('\n')
    for i, line in enumerate(lines):
        m = re.match(r'^\+\+\+ b/wine/patches/(\d{4}-[a-z0-9-]+\.patch)$', line)
        if m:
            body = []
            for l in lines[i + 2:]:
                if not l.startswith('+'):
                    break
                body.append(l[1:])
            out[m.group(1)] = '\n'.join(body)
    return out


class Runtime15Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_patches_and_provenance(self):
        fork = self.pw['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         'b14c212ce293db3cef8446662210b15ea74c1e85a5701a1d50cd6ced473eba15')
        self.assertEqual([p['file'] for p in fork['patches']], sorted(p.name for p in PATCHES.glob('*.patch')))
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])
        self.assertIn('amd_ags', fork['capabilities'])
        wine = nested(patch('0042'))
        self.assertEqual(sorted(int(n[:4]) for n in wine), list(range(1001, 1061)))
        for name, text in wine.items():
            with self.subTest(wine=name):
                self.assertRegex(text, r'Ported to PS5 PC Game Launcher as Wine patch %s from (PC5|Playden) ' % name[:4])
                self.assertIn('Subject: ', text)
        laa = wine['1012-ntdll-ps5-4-gib-for-32-bit-programs.patch']
        self.assertIn('BOOL on = value && !strcmp( value, "1" );', laa)       # Windows' rule unless asked
        text = patch('0042')
        listed = ' '.join(l for l in text.split('\n') if l.startswith('+PE_MODULES="$PE_MODULES ')).replace('"', ' ').split()
        for module in NEW_PE:
            self.assertIn(module, listed)
        self.assertIn('{ "OPENSSL_ia32cap", ":~0x20000000" },', patch('0043'))
        sandbox = patch('0044')
        self.assertIn('pw_title_sandbox_find(PW_TITLE_ID, sandbox_probe, NULL, sandbox_app0, sizeof(sandbox_app0))', sandbox)
        self.assertIn('PW_WINE64 sandbox app0=%s found=%u', sandbox)
        wine45 = nested(patch('0045'))
        self.assertEqual(sorted(wine45), ['1061-server-ps5-a-parked-file-or-folder-renumbered-by-its-file-system-is-taken.patch',
                                          '1062-win32u-ps5-dialog-keys-for-a-game-s-pop-up-and-launch-window.patch'])
        self.assertIn('case 5:', wine45['1062-win32u-ps5-dialog-keys-for-a-game-s-pop-up-and-launch-window.patch'])
        self.assertIn('PW_WINE_INPUT_DIALOG_KEY,           /* PS5 PC Game Launcher', patch('0045'))
        oal = self.pw['components']['openal_soft']
        self.assertEqual((oal['version'], sorted(oal['dlls'])), ('1.25.2', ['x64/OpenAL32.dll', 'x86/OpenAL32.dll']))
        wine46 = nested(patch('0046'))
        self.assertEqual(list(wine46), ['1063-win32u-ps5-tell-windows-when-the-controller-comes-or-goes.patch'])
        self.assertIn('NtUserPostMessage( HWND_BROADCAST, WM_DEVICECHANGE, DBT_DEVNODES_CHANGED, 0 );', ''.join(wine46.values()))
        self.assertIn('pw_wine_input_api pw_wine_input_focus pw_wine_input_stats pw_wine_pad_changes', patch('0046'))
        # Fork 0047: sub-page protection (PC5 0974/0975, Playden 0987-0989); 0048: sound over 8 channels (PC5 0039/0063);
        # 0049: a launcher hands its game over (PC5 0923/0931/0995) + 1072 (PW_HANDOFF_DIR as a Unix path, our app's).
        self.assertEqual(sorted(int(n[:4]) for n in nested(patch('0047'))), list(range(1064, 1069)))
        self.assertIn('+++ b/src/pw_audio_mix.c', patch('0048'))
        self.assertIn('+++ b/wine/wineps5/unix.c', patch('0048'))
        wine49 = nested(patch('0049'))
        self.assertEqual(sorted(int(n[:4]) for n in wine49), list(range(1069, 1073)))
        self.assertIn('getenv( "PW_HANDOFF" )', ''.join(wine49.values()))
        dxvk = self.pw['components']['dxvk']
        self.assertEqual((dxvk['version'], dxvk['commit']), ('2.6.2-prospero3', '4228f2e06b410df7ea3f552f07c2fd7c9d368df6'))
        self.assertEqual(sorted(dxvk['dlls']), sorted(f'{a}/{d}.dll' for a in ('x64', 'x86') for d in ('d3d8', 'd3d9', 'd3d10core', 'd3d11', 'dxgi')))
        self.assertEqual([e['file'][5:9] for e in dxvk['patches']][:6], ['0001', '0002', '0003', '0004', '0005', '0006'])   # .21: + 0007
        for entry in dxvk['patches']:
            self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])
        wine50 = nested(patch('0050'))
        self.assertEqual(sorted(int(n[:4]) for n in wine50), list(range(1073, 1077)))
        self.assertIn('+PE_MODULES="$PE_MODULES dinput dinput8 windows.gaming.input"', patch('0050'))
        radv = self.pw['wine_ps5']['radv']
        self.assertEqual((radv['ps5_vulkan']['revision'][:7], radv['ps5_mesa']['revision'][:7]), ('8aee3af', '01d7057'))
        self.assertEqual([e['file'][5:9] for e in radv['patches']][:8], ['%04d' % i for i in range(1, 9)])
        for entry in radv['patches']:
            self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])
        self.assertIn('x86_64-unix/libvulkan.prx', self.pw['wine_ps5']['ship'])
        for number in ('0042', '0043', '0044', '0045', '0046', '0047', '0048', '0049', '0050'):
            [self.assertNotIn(term, patch(number).lower()) for term in leak_terms()]
        w = self.pw['wine_ps5']
        if fork['runtime_version'] == VERSION:
            self.assertEqual((w['wine_series']['patches'], w['wine_series']['previous'][PREVIOUS]['patches']), (186, 110))
            for module in NEW_PE:
                for arch in ('i386', 'x86_64'):
                    self.assertIn('%s-windows/%s.dll' % (arch, module), w['ship'])
            self.assertIn('x86_64-windows/wow64.dll', w['ship'])
            for module in ('amd_ags_x64', 'xlive'):
                self.assertIn('x86_64-windows/%s.dll' % module, w['added'])

    def test_docs(self):
        for path in ('docs/RUNTIME_15.md', 'docs/en/RUNTIME_15.md'):
            doc = (ROOT / path).read_text()
            for word in ('1001', '1060', 'PW_LARGE_ADDRESS_AWARE=1', 'amd_ags', 'OPENSSL_ia32cap', 'sandbox', 'DXVK_CONFIG',
                         'HeapHardLimit', 'PW_HANDOFF', '1064', '1072', 'prospero3', '1073', '1076', 'RADV', '4778ff0', PREVIOUS, 'bornaradusin/PC5', 'leolobato/prospero-win'):
                self.assertIn(word, doc, path)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.15 package in .toolchain/runtime')
class Runtime15Artifacts(unittest.TestCase):
    def test_package(self):
        own = PACKAGE / f'UPSTREAM-{VERSION}.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version'], manifest['template']), (VERSION,) * 3)
        self.assertIn('amd_ags', manifest['capabilities'])
        self.assertEqual(rm.check_document(manifest), [])
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(package['wine_modules']['win/wine/lib/wine/' + name], digest, name)
        with zipfile.ZipFile(next(PACKAGE.glob('*.zip'))) as z:
            names = z.namelist()
        for module in ('amd_ags_x64', 'xlive'):
            self.assertTrue(any(n.endswith('x86_64-windows/%s.dll' % module) for n in names), module)
        self.assertTrue(any(n.endswith('licenses/openal-soft/COPYING') for n in names))
        self.assertTrue(any(n.endswith('licenses/dxvk/dxvk-LICENSE') for n in names))
        with zipfile.ZipFile(next(PACKAGE.glob('*.zip'))) as z:   # Playden's Zink in place of the release's
            for rel, digest in pw['components']['zink']['dlls'].items():
                member = next(n for n in names if n.endswith('win/mesa-zink/' + rel))
                self.assertEqual(hashlib.sha256(z.read(member)).hexdigest(), digest, rel)


if __name__ == '__main__':
    unittest.main()
