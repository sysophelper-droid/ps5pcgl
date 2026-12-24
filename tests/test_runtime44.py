# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime .44 (docs/RUNTIME_44.md): fork 0161 (a game's own Vulkan driver), 0162 (Alan Wake 2's retry), 0163, the remedy component."""
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
import zipfile

VERSION, PREVIOUS = '0.2.0-ps5pcgl.44', '0.2.0-ps5pcgl.43'
ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / 'third_party/prospero-win/patches'
PACKAGE = ROOT / '.toolchain/runtime/package' / (VERSION + '-in-title')
DRIVER = '46feb8fd4674dd6229c57025c3828d4bd1b88bafe94dda4066f5de2c4e5e9b94'      # the bytes played on the console
CORE = '5bfe0f299e7eb440e87dfdc6bc79fb86d506b0c4e7cc9e265b6156faf79d7c1c'
SHARED = {'win/wine/lib/wine/x86_64-unix/libvulkan.prx': 'a080bcb011b707807a796198c695ee8627d4685dcdbd4b3a9bf33ae0ef01099c',
          'beamng-dxvk/x64/d3d11.dll': '7dbaf33109a81cbde29870202d5b126a30d1b26ec4e93440d7e2463bf5a7165a'}      # as in .43
UNIX = 'win/wine/lib/wine/x86_64-unix/'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class Runtime44(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lock = json.loads((PATCHES.parent / 'UPSTREAM.json').read_text())

    def test_fork_patch(self):
        fork = self.lock['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous'])
        self.assertIn(PREVIOUS, fork['previous'])
        entry = next(p for p in fork['patches'] if p['file'].startswith('0161-'))
        self.assertEqual(entry['sha256'], digest(PATCHES / entry['file']))
        text = (PATCHES / entry['file']).read_text()
        self.assertEqual(re.findall(r'^diff --git a/(\S+)', text, re.M),
                         ['tests/test_pw_wine_dl.c'] + [f'wine/ps5/pw_wine_dl{s}' for s in ('.c', '.h', '_libc.c')])
        self.assertIn('getenv("PW_VK_DRIVER")', text)

    def test_driver_variable_is_read_after_the_title_sets_it(self):
        """Fork 0163, whose own host test follows the title: the module starts first, the profile's variables come later."""
        entry = next(p for p in self.lock['fork']['patches'] if p['file'].startswith('0163-'))
        self.assertEqual(entry['sha256'], digest(PATCHES / entry['file']))
        text = (PATCHES / entry['file']).read_text()
        self.assertIn('-    (void)pw_wine_dl_vulkan_driver(getenv("PW_VK_DRIVER"));', text)               # not in the constructor
        self.assertIn('+    if(path)(void)pw_wine_dl_vulkan_driver(getenv("PW_VK_DRIVER"));', text)       # in dlopen
        self.assertIn('+++ b/tests/test_pw_wine_dl_env.c', text)

    def test_restart_patch(self):
        """Fork 0162: Alan Wake 2 alone, only with the driver the launcher names; its own host test from the patch."""
        entry = next(p for p in self.lock['fork']['patches'] if p['file'].startswith('0162-'))
        path = PATCHES / entry['file']
        self.assertEqual(entry['sha256'], digest(path))
        self.assertIn('"PW_VK_DRIVER") && !strcmp(debug_env[i].value, "remedy")', path.read_text())
        self.assertIn('PW_VK_DRIVER=remedy', (ROOT / 'src/game_launch.c').read_text())

    def test_component(self):
        spec = self.lock['components']['remedy']
        self.assertEqual({k: v['to'] for k, v in spec['files'].items()},
                         {'d3d12core.dll': 'remedy/d3d12core.dll', 'libvulkan-remedy.prx': UNIX + 'libvulkan-remedy.prx'})
        if self.lock['fork']['runtime_version'] == VERSION:
            self.assertEqual([v['sha256'] for v in spec['files'].values()], [CORE, DRIVER])
        for entry in spec['files_in_repo']:
            self.assertEqual(entry['sha256'], digest(ROOT / entry['path']), entry['path'])
        self.assertTrue((PATCHES / 'remedy/radv-0022-reclaim-idle-sparse-pieces.patch').read_text().startswith('From: Leonardo Lobato <'))
        header = (ROOT / 'src/remedy_games.h').read_text()               # the launcher looks for the same paths
        for entry in spec['files'].values():
            self.assertIn(f'"{entry["to"]}"', header)

    def test_the_windowed_draws(self):
        """The patch's own host test of the window size, from the patch text."""
        text = (PATCHES / 'remedy/vkd3d-0003-execute-indirect-root.patch').read_text()
        added = '\n'.join(l[1:] for l in text.splitlines() if l.startswith('+') and not l.startswith('+++'))
        start = added.index('#define VKD3D_IBV_MAX')
        end = added.index('    return shift;\n}\n', start) + len('    return shift;\n}\n')
        source = '#include <assert.h>\n#include <stdint.h>\n' + added[start:end] + r'''
int main(void)
{
    const uint32_t cap = VKD3D_IBV_WORDS(VKD3D_IBV_SHARED);
    uint32_t quiet = 0, shift = 0;
    assert(VKD3D_IBV_MAX >= 88269 && VKD3D_IBV_BATCH >> VKD3D_IBV_SHIFT_MAX == 256);
    assert(vkd3d_ibv_window_shift(0, &quiet, cap - cap / 8, 0) == 0);
    assert((shift = vkd3d_ibv_window_shift(0, &quiet, 1, 1)) == 1);
    for (uint32_t i = 1; i < VKD3D_IBV_QUIET; i++)
        assert(vkd3d_ibv_window_shift(shift, &quiet, 1, 0) == 1);
    assert(vkd3d_ibv_window_shift(shift, &quiet, 1, 0) == 0 && !quiet);
    assert(vkd3d_ibv_window_shift(3, &quiet, cap, 1) == 3);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(['clang', '-x', 'c', '-std=c11', '-Wall', '-Wextra', '-Werror', '-', '-o', tmp + '/t'], input=source, text=True, check=True)
            subprocess.run([tmp + '/t'], check=True)

    def test_docs(self):
        for path in ('docs/RUNTIME_44.md', 'docs/en/RUNTIME_44.md'):
            text = (ROOT / path).read_text()
            for word in ('0161', 'PW_VK_DRIVER', 'e9b8b93', 'Leonardo Lobato'):
                self.assertIn(word, text)

    @unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'in-title .44 not built')
    def test_package(self):
        package = json.loads((PACKAGE / 'package.json').read_text())
        with zipfile.ZipFile(PACKAGE / package['zip']) as archive:
            root = f'pw-{VERSION}/'
            manifest = {f['path']: f for f in json.loads(archive.read(root + 'ps5pcgl-runtime.json'))['files']}
            for name, sha in {**SHARED, 'remedy/d3d12core.dll': CORE, UNIX + 'libvulkan-remedy.prx': DRIVER}.items():
                self.assertEqual((hashlib.sha256(archive.read(root + name)).hexdigest(), manifest[name]['sha256']), (sha, sha), name)
            for name in ('libvulkan.prx', 'libvulkan-remedy.prx', 'ntdll.prx'):
                self.assertEqual(archive.getinfo(root + UNIX + name).external_attr >> 16 & 0o777, 0o755, name)
                self.assertTrue(manifest[UNIX + name]['exec'], name)
            self.assertIn(b'PW_VK_DRIVER', archive.read(root + UNIX + 'ntdll.prx'))
            self.assertIn(b'PW_WINE64 self_restart', archive.read(root + 'pw.bin'))
            sources = [n for n in archive.namelist() if n.startswith(root + 'ps5steam-source/remedy/')]
            self.assertEqual(len(sources), 4)


if __name__ == '__main__':
    unittest.main()
