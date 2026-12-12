# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.7 (docs/RUNTIME_07.md): fork patches 0025 (Wine 0923: mciavi32 plays, seeks and steps to the
length MCI reports; A.D. 2044's intro) and 0026 (libSceShare and libSceScreenShot preloaded before the /data grant, for
0024's capture prohibition). The MCI check under the host Wine (scripts/mcitest) runs with MCITEST_WINE=1."""
import hashlib
import json
import os
import struct
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'docker/runtime'))
sys.path.insert(0, str(ROOT / 'scripts/mcitest'))
import runtime_manifest as rm  # noqa: E402
import make_avi  # noqa: E402
from tests.leak_terms import leak_terms

LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.7'
PROBES = ROOT / '.toolchain/runtime/probes-0.2.0-ps5steam.7'
NEW = ['0025', '0026']
WINE_0923 = '0923-mciavi32-play-and-seek-to-the-length-mci-reports.patch'


def patch(number: str) -> Path:
    return next(PATCHES.glob(number + '-*.patch'))


def embedded(text: str, name: str) -> str:
    lines = text.split('\n')
    start = lines.index(f'+++ b/wine/patches/{name}')
    out = []
    for line in lines[start + 2:]:
        if not line.startswith('+'):
            break
        out.append(line[1:])
    return '\n'.join(out) + '\n'


class Runtime07Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_and_patches(self):
        fork = self.pw['fork']
        # .7 is current or (since 0.2.0-ps5steam.8, docs/RUNTIME_08.md) the rollback pin.
        self.assertTrue(fork['runtime_version'] == '0.2.0-ps5steam.7' or '0.2.0-ps5steam.7' in fork['previous_runtime_versions'])
        self.assertIn('0.2.0-ps5steam.6', fork['previous_runtime_versions'])
        self.assertEqual(fork['previous']['0.2.0-ps5steam.6']['eboot_sha256'],
                         'af0595773ca559c3ee942aa56aaba12407494fec7bdfc7c379298211695a0ef1')
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        self.assertEqual([n[:4] for n in listed if n[:4] in NEW], NEW)
        self.assertEqual(sorted(fork['capabilities']), sorted({c for p in fork['patches'] for c in p['capabilities']} |
                         {c for s in self.pw['components'].values() for c in s.get('capabilities', [])}))
        self.assertTrue(set(fork['capabilities']) <= set(rm.CAPABILITIES))
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])
        for number in NEW:
            text = patch(number).read_text()
            self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
            [self.assertNotIn(term, text.lower()) for term in leak_terms()]
            self.assertNotIn('Claude', text)

    def test_wine_0923(self):
        text = patch('0025').read_text()
        data = embedded(text, WINE_0923)
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', data)
        self.assertIn('static DWORD MCIAVI_ClampToPlayable(const WINE_MCIAVI *wma, DWORD frame)', data)
        self.assertIn('frame > wma->dwPlayableVideoFrames && frame <= wma->mah.dwTotalFrames', data)
        self.assertEqual(sum(1 for line in data.splitlines()
                             if line.startswith('+') and 'MCIAVI_ClampToPlayable(wma,' in line), 3)   # play, seek, step
        self.assertIn('PE_MODULES="$PE_MODULES mciavi32"', text)
        self.assertIn(f'wine/patches/{WINE_0923}', text)
        wine = self.pw['wine_ps5']
        self.assertEqual(wine['wine_series']['previous'].get('0.2.0-ps5steam.7', wine['wine_series'])['patches'], 101)
        self.assertEqual(wine['wine_series']['previous']['0.2.0-ps5steam.6']['patches'], 100)
        for arch in ('x86_64', 'i386'):
            self.assertRegex(wine['modules_sha256'][f'{arch}-windows/mciavi32.dll'], r'^[0-9a-f]{64}$')
        six = wine['previous_modules_sha256']['0.2.0-ps5steam.6']
        seven = wine['previous_modules_sha256'].get('0.2.0-ps5steam.7', wine['modules_sha256'])
        changed = {n for n in seven if six.get(n) != seven[n]}
        self.assertEqual(changed, {'x86_64-windows/mciavi32.dll', 'i386-windows/mciavi32.dll'})   # nothing else moves

    def test_capture_modules_preloaded(self):
        text = patch('0026').read_text()
        self.assertIn('for (size_t i = 0; i < sizeof(sysmodules) / sizeof(sysmodules[0]); i++) {', text)
        self.assertIn('-    for (size_t i = 0; i < 2; i++) {        /* the keyboard and the mouse only */', text)
        self.assertNotIn('Initialize', ''.join(l for l in text.splitlines(True) if l.startswith('+') and 'sce' in l))
        # 0024's table carries both modules the preload now loads.
        self.assertIn('{ "libSceShare", 0x010f }, { "libSceScreenShot", 0x009c },', patch('0024').read_text())

    def test_docs(self):
        for path in ('docs/RUNTIME_07.md', 'docs/en/RUNTIME_07.md'):
            doc = (ROOT / path).read_text()
            for word in ('0923', 'dwTotalFrames', 'preload', 'INTRO0.AVI', 'mcitest', 'Z1', 'Z6', '0.2.0-ps5steam.6'):
                self.assertIn(word, doc, path)


class MismatchedAvi(unittest.TestCase):
    def test_headers_disagree_as_intro0(self):
        data = make_avi.avi(10, 12)
        self.assertEqual(data[:4] + data[8:12], b'RIFFAVI ')
        avih = data.index(b'avih')
        self.assertEqual(struct.unpack_from('<I', data, avih + 8 + 16)[0], 12)          # dwTotalFrames
        strh = data.index(b'strh')
        self.assertEqual(struct.unpack_from('<I', data, strh + 8 + 32)[0], 10)          # dwLength
        idx = data.index(b'idx1')
        self.assertEqual(struct.unpack_from('<I', data, idx + 4)[0] // 16, 10)          # index entries
        self.assertEqual(len(data), struct.unpack_from('<I', data, 4)[0] + 8)


@unittest.skipUnless(os.environ.get('MCITEST_WINE') == '1', 'MCITEST_WINE=1 runs mcitest.exe under the host Wine')
class McitestUnderHostWine(unittest.TestCase):
    """The control (the host Wine's own mciavi32: 0x11a for the length) and the patched build (all checks pass)."""

    def run_check(self, out: Path, dll: Path | None) -> str:
        out.mkdir(parents=True, exist_ok=True)
        mounts = ['-v', 'ps5steam-runtime-work:/work:ro', '-v', f'{PROBES}:/in:ro', '-v', f'{out}:/out',
                  '-v', f'{ROOT}/scripts/mcitest/wine-check.sh:/run.sh:ro']
        if dll:
            mounts += ['-v', f'{dll}:/work/wine-cross/install/usr/lib/wine/x86_64-windows/mciavi32.dll:ro']
        subprocess.run(['docker', 'run', '--rm', '--platform', 'linux/amd64', *mounts, 'ps5steam-runtime-wine:1',
                        'bash', '/run.sh'], check=True, capture_output=True)
        return (out / 'mcitest.txt').read_text()

    def test_control_and_patched(self):
        self.assertTrue((PROBES / 'mcitest.exe').is_file(), 'scripts/mcitest/build.sh first')
        control = self.run_check(PROBES / 'control', None)
        self.assertIn('play 0 to length (the game\'s call)       0x11a', control)
        patched = self.run_check(PROBES / 'patched', ROOT / '.toolchain/runtime/wine-ps5/patched/pe/x86_64-windows/mciavi32.dll')
        self.assertIn('mcitest ok', patched)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.7 package in .toolchain/runtime')
class Runtime07Artifacts(unittest.TestCase):
    def test_package(self):
        own = PACKAGE / 'UPSTREAM-0.2.0-ps5steam.7.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version'], manifest['template']), ('0.2.0-ps5steam.7',) * 3)
        self.assertEqual(package['eboot_sha256'], pw['fork']['eboot_sha256'])
        self.assertEqual(rm.check_document(manifest), [])
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(package['wine_modules']['win/wine/lib/wine/' + name], digest, name)
        self.assertEqual((PACKAGE / 'SHA256SUMS').read_text().split()[0], package['zip_sha256'])


if __name__ == '__main__':
    unittest.main()
