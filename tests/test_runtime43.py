# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime .43 changes the PS5 Wine server only. See test_beamng_watch for the event replay."""
import hashlib
import json
from pathlib import Path
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
FORK = ROOT / 'third_party/prospero-win'
VERSION = '0.2.0-ps5pcgl.43'
PREVIOUS = '0.2.0-ps5pcgl.42'
SERVER = 'x86_64-unix/wineserver.prx'
DIGEST = '7980040e42d5a7214c8e16d130b671ed6c351cab9d3bf896fc5797296201ceb9'
PACKAGE = ROOT / '.toolchain/runtime/package' / (VERSION + '-in-title')


class Runtime43(unittest.TestCase):
    def test_patches_and_rollback(self):
        lock = json.loads((FORK / 'UPSTREAM.json').read_text())
        fork, wine = lock['fork'], lock['wine_ps5']
        entries = fork['patches']
        first = next(i for i, p in enumerate(entries) if p['file'].startswith('0134-'))
        self.assertEqual([p['file'][:4] for p in entries[first-1:first+2]], ['0133', '0134', '0135'])
        for item in entries[first:first+2]:
            patch = FORK / 'patches' / item['file']
            self.assertEqual(item['sha256'], hashlib.sha256(patch.read_bytes()).hexdigest())
            self.assertEqual(item['capabilities'], [])
        self.assertEqual(wine['previous_modules_sha256'][PREVIOUS],
                         {SERVER: 'aa27f657d870d49adfd30a04ab5b2b81d946cd3b74758f8bd0d6ffea5930c3d6'})
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS]['patches'], 292)
        self.assertIn('294 patches, c2934970', wine['checks']['runtime_' + VERSION]['wine_series'])
        current = fork if fork['runtime_version'] == VERSION else fork['previous'][VERSION]
        self.assertEqual(current['child_loader_sha256'], fork['previous'][PREVIOUS]['child_loader_sha256'])
        self.assertTrue(current['eboot_sha256'].startswith('eea19ecf47eb'))
        if fork['runtime_version'] == VERSION:
            self.assertEqual(wine['modules_sha256'][SERVER], DIGEST)
            self.assertEqual(wine['modules_size'][SERVER], 802971)

    @unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'in-title .43 not built')
    def test_package_server_matches_the_lock(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        pkg = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['wine_ps5']['modules_sha256'][SERVER], DIGEST)
        self.assertEqual(pkg['template_version'], VERSION)
        self.assertEqual(pkg['wine_modules']['win/wine/lib/wine/' + SERVER], DIGEST)
        with zipfile.ZipFile(PACKAGE / pkg['zip']) as archive:
            host = archive.read(f'pw-{VERSION}/pw.bin')
            self.assertEqual(hashlib.sha256(host).hexdigest(), pkg['eboot_sha256'])
            module = archive.read(f'pw-{VERSION}/win/wine/lib/wine/{SERVER}')
            self.assertEqual(hashlib.sha256(module).hexdigest(), DIGEST)
