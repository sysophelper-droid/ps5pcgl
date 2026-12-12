# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.8 (docs/RUNTIME_08.md): the file-descriptor budget of a PS5 title. Fork patches 0027 (upstream
#697, larryliu985: Wine 0871, directory descriptors parked), 0028 (leolobato/prospero-win 3926b27, Leonardo Lobato: Wine
0993, read-only files parked past a budget, RLIMIT_NOFILE raised and logged) and 0029 (ours: files=/fds= in the alive
line, a census on "Too many open files", the peaks at the game's end). Batman: Arkham Origins (UE3) ran out of files."""
import hashlib
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'docker/runtime'))
import runtime_manifest as rm  # noqa: E402
from tests.leak_terms import leak_terms

LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.8'
NEW = ['0027', '0028', '0029']
# The upstream Wine patches, byte for byte as their authors' repositories have them.
WINE_0871 = ('0871-server-ps5-park-directory-descriptors.patch', 'd9d21ccffaf2c3412b05f11317a0fc99d69aeb6aa48aedff87739f8509cb4209')
WINE_0993 = ('0993-server-ps5-park-read-only-file-descriptors.patch', '41d1319bd6663543eb69c2c404edef7e90c5f2d472b29d4b02ed10db8388d0c9')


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


class Runtime08Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_and_patches(self):
        fork = self.pw['fork']
        # .8 is current or (since 0.2.0-ps5steam.9, docs/RUNTIME_09.md) the rollback pin.
        self.assertTrue(fork['runtime_version'] == '0.2.0-ps5steam.8' or '0.2.0-ps5steam.8' in fork['previous_runtime_versions'])
        self.assertIn('0.2.0-ps5steam.7', fork['previous_runtime_versions'])
        self.assertEqual(fork['previous']['0.2.0-ps5steam.7']['eboot_sha256'],
                         '40a64f0446e48f157ccec92407ae69cf3faf93547d6c81180ccaa48a7313dffb')
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        self.assertEqual([n[:4] for n in listed if n[:4] in NEW], NEW)
        self.assertTrue(set(fork['capabilities']) <= set(rm.CAPABILITIES))
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])

    def test_authors_and_provenance(self):
        upstream = patch('0027').read_text()
        self.assertIn('From: larryliu985 <156041621+larryliu985@users.noreply.github.com>', upstream)
        self.assertIn('(cherry picked from commit 60ca2f7402daa8e38e03831d43f2ab02f4fd793e)', upstream)
        lobato = patch('0028').read_text()
        self.assertIn('From: Leonardo Lobato <leo@lobato.org>', lobato)
        self.assertIn('(cherry picked from commit 3926b275004661f6c8c0dadcb35278eef37d1fc3)', lobato)
        ours = patch('0029').read_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', ours)
        for text in (upstream, lobato, ours):
            [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        origins = {e['file'][:4]: e['origin'] for e in self.pw['fork']['patches']}
        self.assertIn('60ca2f7402daa8e38e03831d43f2ab02f4fd793e', origins['0027'])
        self.assertIn('3926b275004661f6c8c0dadcb35278eef37d1fc3', origins['0028'])

    def test_wine_patches(self):
        d871 = embedded(patch('0027').read_text(), WINE_0871[0])
        self.assertEqual(hashlib.sha256(d871).hexdigest(), WINE_0871[1])
        self.assertIn(b'Subject: [PATCH] server: Park directory descriptors past a threshold on PS5.', d871)
        self.assertIn(b'#define PS5_PARK_THRESHOLD 64', d871)
        d993 = embedded(patch('0028').read_text(), WINE_0993[0])
        self.assertEqual(hashlib.sha256(d993).hexdigest(), WINE_0993[1])
        self.assertIn(b'Subject: [PATCH] server: Park read-only file descriptors past a budget on PS5.', d993)
        self.assertIn(b'WINE_PS5_PARK_FILES', d993)
        self.assertIn(b'open() of the same file fails with EMFILE after 249 opens', d993)
        wine = self.pw['wine_ps5']
        self.assertEqual(wine['wine_series']['previous'].get('0.2.0-ps5steam.8', wine['wine_series'])['patches'], 103)
        self.assertEqual(wine['wine_series']['previous']['0.2.0-ps5steam.7']['patches'], 101)
        self.assertIn('x86_64-unix/wineserver.prx', wine['ship'])
        seven = wine['previous_modules_sha256']['0.2.0-ps5steam.7']
        eight = wine['previous_modules_sha256'].get('0.2.0-ps5steam.8', wine['modules_sha256'])
        changed = {n for n in eight if seven.get(n) != eight[n]}
        self.assertEqual(changed, {'x86_64-unix/wineserver.prx'})   # the server is all that moves

    def test_title_lines(self):
        text = patch('0028').read_text() + patch('0029').read_text()
        for line in ('PW_WINE64 files nofile_soft=%lld nofile_hard=%lld after_soft=%lld after_hard=%lld',
                     'cpu_ms=%llu audio=%lu audible=%lu files=%u fds=%u',
                     'PW_WINE64 files emfile=%u open=%u dirs=%u fds=%u fifos=%u sockets=%u other=%u highest=%d',
                     'PW_WINE64 files peak=%u fds_peak=%u emfile=%u', 'void pw_file_census(PwFileCensus *census, int gap);'):
            self.assertIn(line, text)
        # The app reads only shown= of the alive line: the new fields go at its end.
        launch = (ROOT / 'src/runtime_launch.c').read_text()
        self.assertIn('"PW_WINE64 alive "', launch)
        self.assertIn('"shown="', launch)

    def test_docs(self):
        for path in ('docs/RUNTIME_08.md', 'docs/en/RUNTIME_08.md'):
            doc = (ROOT / path).read_text()
            for word in ('0871', '0993', '3926b27', '60ca2f7', 'files=', 'Arkham', '0.2.0-ps5steam.7', 'nofile_soft'):
                self.assertIn(word, doc, path)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.8 package in .toolchain/runtime')
class Runtime08Artifacts(unittest.TestCase):
    def test_package(self):
        own = PACKAGE / 'UPSTREAM-0.2.0-ps5steam.8.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version'], manifest['template']), ('0.2.0-ps5steam.8',) * 3)
        self.assertEqual(package['eboot_sha256'], pw['fork']['eboot_sha256'])
        self.assertEqual(rm.check_document(manifest), [])
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(package['wine_modules']['win/wine/lib/wine/' + name], digest, name)
        self.assertEqual((PACKAGE / 'SHA256SUMS').read_text().split()[0], package['zip_sha256'])


if __name__ == '__main__':
    unittest.main()
