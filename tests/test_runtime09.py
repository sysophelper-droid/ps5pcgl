# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.9 (docs/RUNTIME_09.md): fork patch 0030, Wine patch 0994 on top of 0993 - files opened with
write access, bound to a completion port, or kept as a data section's copy are parked too, and the server writes a
census of its files. Batman: Arkham Origins (UE3) still ran out of files on .8. With FILETEST_WINE=1 the host check runs:
the template's host Wine with a server built from this series' server/fd.c (0871 + 0993, then + 0994) and 512
descriptors keeps 800 files open in every way of scripts/filetest/wine_file_modes.c."""
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'docker/runtime'))
import runtime_manifest as rm  # noqa: E402
from tests.leak_terms import leak_terms

LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.9'
FILETEST = ROOT / 'scripts/filetest'
WINE_0994 = '0994-server-ps5-park-written-port-bound-and-mapped-files.patch'
MODES = ['sync', 'ovl', 'ovlnb', 'iocp', 'rw', 'rwwrite', 'ovlwrite', 'wattr', 'delete', 'map']
NOT_PARKED_BY_0993 = {'iocp', 'rw', 'rwwrite', 'ovlwrite', 'wattr', 'map'}


def patch(number: str) -> Path:
    return next(PATCHES.glob(number + '-*.patch'))


def embedded(text: str, name: str) -> bytes:
    lines = text.split('\n')
    start = lines.index(f'+++ b/wine/patches/{name}')
    out = []
    for line in lines[start + 2:]:
        if not line.startswith('+'):
            break
        out.append(line[1:])
    return ('\n'.join(out) + '\n').encode()


class Runtime09Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_and_patch(self):
        fork = self.pw['fork']
        # .9 is current or (since 0.2.0-ps5steam.10, docs/RUNTIME_10.md) the rollback pin.
        self.assertTrue(fork['runtime_version'] == '0.2.0-ps5steam.9' or '0.2.0-ps5steam.9' in fork['previous_runtime_versions'])
        self.assertIn('0.2.0-ps5steam.8', fork['previous_runtime_versions'])
        self.assertEqual(fork['previous']['0.2.0-ps5steam.8']['eboot_sha256'],
                         'bcd2ef76ba9fb850200c96ff2424f5a7a5df54e186a125943f6df07cd270c9a0')
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        self.assertIn('0030', [n[:4] for n in listed])
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])
        text = patch('0030').read_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        self.assertNotIn('Claude', text)

    def test_wine_0994(self):
        data = embedded(patch('0030').read_text(), WINE_0994).decode()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', data)
        for token in ('static void ps5_track_file( struct fd *fd, int flags, int rw_mode )',
                      '-    else if (S_ISREG( st.st_mode ) && rw_mode == O_RDONLY) ps5_track_file( fd, flags );',
                      '+    else if (S_ISREG( st.st_mode )) ps5_track_file( fd, flags, rw_mode );',
                      '-        fd->completion || ps5_inode_deleting( fd->inode ))',
                      '(access & FILE_MAPPING_ACCESS) &&', '!(access & FILE_MAPPING_IMAGE)',
                      '"wine-ps5: files %s open=%u pinned=%u live=%u parked=%u blocked=%u image=%u section=%u "'):
            self.assertIn(token, data)
        self.assertNotIn('O_CREAT', ''.join(l for l in data.splitlines() if l.startswith('+') and 'park_flags =' in l
                                           and 'O_ACCMODE' not in l))
        # 0994 must come after 0993 in the series (it patches 0993's code)
        wine = self.pw['wine_ps5']
        self.assertEqual(wine['wine_series']['previous'].get('0.2.0-ps5steam.9', wine['wine_series'])['patches'], 104)
        self.assertEqual(wine['wine_series']['previous']['0.2.0-ps5steam.8']['patches'], 103)
        eight = wine['previous_modules_sha256']['0.2.0-ps5steam.8']
        nine = wine['previous_modules_sha256'].get('0.2.0-ps5steam.9', wine['modules_sha256'])
        changed = {n for n in nine if eight.get(n) != nine[n]}
        self.assertEqual(changed, {'x86_64-unix/wineserver.prx'})

    def test_docs(self):
        for path in ('docs/RUNTIME_09.md', 'docs/en/RUNTIME_09.md'):
            doc = (ROOT / path).read_text()
            for word in ('0994', 'wine_file_modes', 'iocp', 'map', 'wine-ps5: files', 'Arkham', '0.2.0-ps5steam.8'):
                self.assertIn(word, doc, path)


def docker(*args, **kw):
    return subprocess.run(['docker', *args], **kw)


@unittest.skipUnless(os.environ.get('FILETEST_WINE') == '1', 'FILETEST_WINE=1 runs wine_file_modes.exe under the host Wine')
class FileModesUnderHostWine(unittest.TestCase):
    """0993 alone leaves written, port-bound and mapped files open (each mode fails at about 250 of 800 files); with
    0994 every mode passes and the census counts the files it parked."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp())
        out, patches = cls.tmp / 'out', cls.tmp / 'patches'
        out.mkdir()
        docker('run', '--rm', '-v', f'{FILETEST}:/src:ro', '-v', f'{out}:/out', 'ps5steam-ds5probe:1', 'sh',
               '/src/build.sh', check=True, capture_output=True)
        texts = {n: patch(n).read_text() for n in ('0027', '0028', '0030')}
        names = {'0027': '0871-server-ps5-park-directory-descriptors.patch',
                 '0028': '0993-server-ps5-park-read-only-file-descriptors.patch', '0030': WINE_0994}
        for variant, numbers in (('0993', ('0027', '0028')), ('0994', ('0027', '0028', '0030'))):
            directory = patches / variant
            directory.mkdir(parents=True)
            for n in numbers:
                (directory / names[n]).write_bytes(embedded(texts[n], names[n]))
            docker('run', '--rm', '--platform', 'linux/amd64', '-v', 'ps5steam-runtime-work:/work:ro',
                   '-v', f'{directory}:/patches:ro', '-v', f'{out}:/out', '-v', f'{FILETEST}:/scripts:ro',
                   'ps5steam-runtime-wine:1', 'bash', '/scripts/build-server.sh', f'wineserver-{variant}',
                   '-DPS5_PARK_DIRECTORIES', '-DPS5_PARK_FILES', check=True, capture_output=True)
        cls.out = out

    def run_modes(self, variant: str) -> str:
        done = docker('run', '--rm', '--platform', 'linux/amd64', '-v', 'ps5steam-runtime-work:/work:ro',
                      '-v', f'{self.out}/wineserver-{variant}:/work/wine-cross/install/usr/bin/wineserver:ro',
                      '-v', f'{self.out}:/in:ro', '-v', f'{FILETEST}:/scripts:ro', 'ps5steam-runtime-wine:1',
                      'bash', '/scripts/run.sh', capture_output=True, text=True)
        return done.stdout

    def verdicts(self, text: str) -> dict:
        return {m.group(1): m.group(2) for m in re.finditer(r'file-modes mode=(\w+) opened=\d+ read=\d+ verdict=(\w+)', text)}

    def test_0993_and_0994(self):
        before = self.verdicts(self.run_modes('0993'))
        self.assertEqual(set(before), set(MODES))
        self.assertEqual({m for m, v in before.items() if v == 'fail'}, NOT_PARKED_BY_0993)
        after_text = self.run_modes('0994')
        after = self.verdicts(after_text)
        self.assertEqual(after, {m: 'pass' for m in MODES}, after_text)
        self.assertRegex(after_text, r'map wine-ps5: files open open=\d+ pinned=\d+ live=\d+ parked=[1-9]\d*')


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.9 package in .toolchain/runtime')
class Runtime09Artifacts(unittest.TestCase):
    def test_package(self):
        own = PACKAGE / 'UPSTREAM-0.2.0-ps5steam.9.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version'], manifest['template']), ('0.2.0-ps5steam.9',) * 3)
        self.assertEqual(package['eboot_sha256'], pw['fork']['eboot_sha256'])
        self.assertEqual(rm.check_document(manifest), [])
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(package['wine_modules']['win/wine/lib/wine/' + name], digest, name)
        self.assertEqual((PACKAGE / 'SHA256SUMS').read_text().split()[0], package['zip_sha256'])


if __name__ == '__main__':
    unittest.main()
