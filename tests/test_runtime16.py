# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.16 (docs/RUNTIME_16.md): Horizon Zero Dawn stayed black on .15 with its swapchain busy. Fork 0051:
the stall watch counts a Vulkan frame only when RADV flipped (pw_videoout_stats, RADV patch 0009), so a present stuck on
its fence dumps the threads; the alive line logs vk_flips, vk_queued and vk_wait_ms; [debug] env takes VKD3D_ variables
(capability vkd3d_env), which the app uses for VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait."""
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
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.16'
VERSION, PREVIOUS = '0.2.0-ps5steam.16', '0.2.0-ps5steam.15'


def patch(number: str) -> str:
    return next(PATCHES.glob(number + '-*.patch')).read_text(errors='replace')


class Runtime16Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_patches_and_capability(self):
        fork = self.pw['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         '01c0d640fa59751e8dae508f9affeecce429c348345e6483593cf0b0b7dfe475')
        self.assertIn('vkd3d_env', fork['capabilities'])
        text = patch('0051')
        self.assertIn('vulkan_frames.stats(&flips, &queued, &waiting);', text)
        self.assertIn('vk_flips=%lld vk_queued=%u vk_wait_ms=%llu', text)
        self.assertIn('"VK_", "VKD3D_" };', text)
        self.assertIn('pw_videoout_cursor pw_videoout_stats', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        radv = self.pw['wine_ps5']['radv']
        self.assertGreaterEqual(len(radv['patches']), 9)   # .19 adds 0010 (docs/RUNTIME_19.md)
        nine = (PATCHES / radv['patches'][8]['file'])
        self.assertEqual(hashlib.sha256(nine.read_bytes()).hexdigest(), radv['patches'][8]['sha256'])
        self.assertIn('wsi_videoout_stats(int64_t *flips, uint32_t *queued, uint64_t *waiting_ns)', nine.read_text())
        self.assertEqual(radv['previous'][PREVIOUS]['patches'], 8)
        self.assertIn('"vkd3d_env"', (ROOT / 'docker/runtime/runtime_manifest.py').read_text())

    def test_app_and_docs(self):
        launch = (ROOT / 'src/game_launch.c').read_text()
        self.assertIn('appid==1151640u', launch)
        render = (ROOT / 'src/runtime_prospero.c').read_text()
        self.assertIn('env = VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait,VK_EXT_descriptor_buffer', render)
        for path in ('docs/RUNTIME_16.md', 'docs/en/RUNTIME_16.md'):
            doc = (ROOT / path).read_text()
            for word in ('0051', 'vk_flips', 'VK_KHR_present_wait', 'vkd3d_env', 'RADV', '0009', PREVIOUS):
                self.assertIn(word, doc, path)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.16 package in .toolchain/runtime')
class Runtime16Artifacts(unittest.TestCase):
    def test_package(self):
        own = PACKAGE / f'UPSTREAM-{VERSION}.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version'], manifest['template']), (VERSION,) * 3)
        self.assertIn('vkd3d_env', manifest['capabilities'])
        self.assertEqual(rm.check_document(manifest), [])
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(package['wine_modules']['win/wine/lib/wine/' + name], digest, name)
        with zipfile.ZipFile(next(PACKAGE.glob('*.zip'))) as z:
            self.assertTrue(any(n.endswith('x86_64-unix/libvulkan.prx') for n in z.namelist()))


if __name__ == '__main__':
    unittest.main()
