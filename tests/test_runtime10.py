# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.10 (docs/RUNTIME_10.md): Batman: Arkham Origins ran out of files outside the Wine server on .9
(281 regular-file descriptors, the server 38). Fork patch 0031 maps every descriptor of the title from the kernel
(sysctl kern.proc.filedesc, "PW_WINE64 fdmap ..."), 0032 sets MESA_DISK_CACHE_DATABASE_NUM_PARTS=1: RADV's built-in
shader cache is a Mesa cache database of 50 parts by default whose missing lookup opens every part, two files each."""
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
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.10'
RELEASE = ROOT / '.toolchain/runtime/downloads/prospero-win-v0.2.0.zip'


def patch(number: str) -> str:
    return next(PATCHES.glob(number + '-*.patch')).read_text()


class Runtime10Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_and_patches(self):
        fork = self.pw['fork']
        # .10 is current or (since 0.2.0-ps5steam.11, docs/RUNTIME_11.md) the rollback pin.
        self.assertTrue(fork['runtime_version'] == '0.2.0-ps5steam.10' or
                        '0.2.0-ps5steam.10' in fork['previous_runtime_versions'])
        self.assertTrue(rm.version_ok(fork['runtime_version']))
        self.assertIn('0.2.0-ps5steam.9', fork['previous_runtime_versions'])
        self.assertEqual(fork['previous']['0.2.0-ps5steam.9']['eboot_sha256'],
                         '7c2350ae2b256f221f7e6d97fd7846331dec3d7fbf1b04b27cb79c91bb37e07e')
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        self.assertIn('0031', [n[:4] for n in listed])
        self.assertIn('0032', [n[:4] for n in listed])
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])
        for number in ('0031', '0032'):
            text = patch(number)
            self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
            [self.assertNotIn(term, text.lower()) for term in leak_terms()]
            self.assertNotIn('Claude', text)
        # Only the title changes: the Wine series and every shipped module are .9's.
        wine = self.pw['wine_ps5']
        series = wine['wine_series'] if fork['runtime_version'] == '0.2.0-ps5steam.10' else \
            wine['wine_series']['previous']['0.2.0-ps5steam.10']
        self.assertEqual(series['patches'], 104)
        modules = wine['modules_sha256'] if fork['runtime_version'] == '0.2.0-ps5steam.10' else \
            wine['previous_modules_sha256']['0.2.0-ps5steam.10']
        self.assertEqual(modules, wine['previous_modules_sha256']['0.2.0-ps5steam.9'])

    def test_fdmap(self):
        text = patch('0031')
        for token in ('int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_FILEDESC, (int)getpid() };',
                      'PW_WINE64 fdmap why=%s total=%u vreg=%u vdir=%u vother=%u shm=%u socket=%u pipe=%u fifo=%u kqueue=%u ',
                      'PW_WINE64 fdmap why=%s unavailable errno=%d', 'PW_WINE64 fdmap groups%s',
                      'fdmap_log("emfile")', 'fdmap_log("exit")', '#define PW_WINE64_FDMAP_EVERY 30',
                      'void pw_fdmap_key(const char *path, char *key, size_t size);', 'test_fdmap();'):
            self.assertIn(token, text)
        # full paths never reach the log: only pw_fdmap_key's last two directory names and the extension
        self.assertNotIn('kf->kf_path);', text)

    def test_mesa_parts(self):
        text = patch('0032')
        self.assertIn('+        { "MESA_DISK_CACHE_DATABASE_NUM_PARTS", "1" },', text)
        self.assertIn('-    enum { WINE64_FIXED_ENV_COUNT = 7,', text)
        self.assertIn('+    enum { WINE64_FIXED_ENV_COUNT = 8,', text)
        if not RELEASE.is_file():
            self.skipTest('no prospero-win release zip')
        with zipfile.ZipFile(RELEASE) as z:
            radv = z.read('PPSA99995/win/wine/lib/wine/x86_64-unix/libvulkan.prx')
        # the release's RADV has the built-in shader database and the multipart Mesa cache it is built on
        for word in (b'radv_builtin_shaders', b'MESA_DISK_CACHE_DATABASE_NUM_PARTS', b'%s/part%u', b'mesa_cache.db',
                     b'mesa_cache.idx'):
            self.assertIn(word, radv)

    def test_docs(self):
        for path in ('docs/RUNTIME_10.md', 'docs/en/RUNTIME_10.md'):
            doc = (ROOT / path).read_text()
            for word in ('fdmap', 'MESA_DISK_CACHE_DATABASE_NUM_PARTS', 'radv_builtin_shaders', 'Arkham',
                         '0.2.0-ps5steam.9', 'kern.proc.filedesc'):
                self.assertIn(word, doc, path)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.10 package in .toolchain/runtime')
class Runtime10Artifacts(unittest.TestCase):
    def test_package(self):
        own = PACKAGE / 'UPSTREAM-0.2.0-ps5steam.10.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version'], manifest['template']), ('0.2.0-ps5steam.10',) * 3)
        self.assertEqual(package['eboot_sha256'], pw['fork']['eboot_sha256'])
        self.assertEqual(rm.check_document(manifest), [])
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(package['wine_modules']['win/wine/lib/wine/' + name], digest, name)
        self.assertEqual((PACKAGE / 'SHA256SUMS').read_text().split()[0], package['zip_sha256'])


if __name__ == '__main__':
    unittest.main()
