# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime .43 (docs/RUNTIME_43.md): fork 0144-0159, RADV 0017-0021, BeamNG's own DXVK, Spyro's sound."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
import zipfile

from tests.beamng_patches import PATCHES, replay_beamng

VERSION = '0.2.0-ps5pcgl.43'
ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / '.toolchain/runtime/package' / (VERSION + '-in-title')
TITLE = 'a3acb44c05bef90364bd0fd4375a3ccdcfb2c94438bbf912c0cd1ebd976d3ca7'
HOST = 'c6637c8b419c588720582e33e93f54ccc859ec251af6202140d30f24f4a3f96e'
CHILD = '88f60b244d36ae1384a5ee134612461ea03c84e4adadc6d3022dc04ebc956f05'
BEAM_DXVK = '7dbaf33109a81cbde29870202d5b126a30d1b26ec4e93440d7e2463bf5a7165a'
MODULES = {
    'x86_64-unix/ntdll.prx': ('1a2a885faec7c48491e65d6fbd2dfd86abf58fe4ce04744f95b060822d526bda', 919090),
    'x86_64-unix/ntdll.prx.elf': ('63f4297bb813330e277a1d94928778e795a555527c5a5988c452132c64a923f7', 1046716),
    'x86_64-unix/wineserver.prx': ('eb74c9b62f744f88ee965b30c2a34158f72bc2b9905c6b813853b603d4472ccc', 805515),
    'x86_64-unix/wineps5.prx': ('fb0811205f6c06ef12eab6a672467d0d2d568d70e807ea7a6ecd03ba0d6d76af', 49331),
    'x86_64-unix/libvulkan.prx': ('a080bcb011b707807a796198c695ee8627d4685dcdbd4b3a9bf33ae0ef01099c', 24730172),
    'x86_64-windows/mf.dll': ('ea40c70f56d758c92bb9320ab95298b350dcf2544aaa12d8e045186851efcf40', 3420016),
    'x86_64-windows/resampledmo.dll': ('ca3e454ceea05736eb3427fb890088761893367b20504a698678b7b3c5b5ef76', 2672013),
    'i386-windows/mf.dll': ('cc3c7c3b70e778903f62a1663876e3ad9bd980ceb26d4c94f7e65bd2a70a3ad7', 2775986),
    'i386-windows/resampledmo.dll': ('bcbbe2a513e894087cb3cf698c600692e98373b764c2562ce90471aa0d2a7628', 2230314),
}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class Runtime43(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lock = json.loads((PATCHES.parent / 'UPSTREAM.json').read_text())

    def test_pins(self):
        fork, wine = self.lock['fork'], self.lock['wine_ps5']
        current = fork['runtime_version'] == VERSION
        pinned = fork if current else fork['previous'][VERSION]
        self.assertEqual((pinned['eboot_sha256'], pinned['child_loader_sha256']), (TITLE, CHILD))
        entries = [p for p in fork['patches'] if '0144' <= p['file'][:4] <= '0159']
        self.assertEqual([p['file'][:4] for p in entries], [f'{n:04d}' for n in range(144, 160)])
        for entry in entries:
            self.assertEqual(entry['sha256'], digest(PATCHES / entry['file']))
        self.assertIn('305 patches, 98fb7363', wine['checks']['runtime_' + VERSION]['wine_series'])
        if current:
            for name, (sha, size) in MODULES.items():
                self.assertEqual((wine['modules_sha256'][name], wine['modules_size'][name]), (sha, size), name)

    def test_driver_patches_keep_their_authors(self):
        radv = {p['file'][5:9]: p for p in self.lock['wine_ps5']['radv']['patches']}
        for number in ('0017', '0018', '0019', '0020', '0021'):
            path = PATCHES / radv[number]['file']
            self.assertEqual(radv[number]['sha256'], digest(path))
            author = 'Mihawk' if number < '0020' else 'sysophelper'
            self.assertIn('\nFrom: ' + author + ' <', path.read_text())

    def test_beamng_dxvk_component(self):
        spec = self.lock['components']['beamng_dxvk']
        self.assertEqual(spec['dlls'], {'x64/d3d11.dll': BEAM_DXVK})
        for entry in spec['files_in_repo']:
            self.assertEqual(entry['sha256'], digest(ROOT / entry['path']))

    @unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'in-title .43 not built')
    def test_package(self):
        package = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual(package['eboot_sha256'], HOST)
        files = {'pw.bin': HOST, 'pw_child.elf': CHILD, 'beamng-dxvk/x64/d3d11.dll': BEAM_DXVK}
        files |= {'win/wine/lib/wine/' + name: sha for name, (sha, _size) in MODULES.items()}
        marks = {'pw.bin': (b'PW_CEF pieces usable_mib=', b'PW_WINE64 audio_queue played='),
                 'win/wine/lib/wine/x86_64-unix/ntdll.prx': (b'images on demand',),
                 'win/wine/lib/wine/x86_64-unix/wineserver.prx': (b'tick_peak_us=%lld long_lists=%u',),
                 'win/wine/lib/wine/x86_64-unix/wineps5.prx': (b'audio mixer grains=%u',)}
        with zipfile.ZipFile(PACKAGE / package['zip']) as archive:
            for name, sha in files.items():
                data = archive.read(f'pw-{VERSION}/{name}')
                self.assertEqual(hashlib.sha256(data).hexdigest(), sha, name)
                for mark in marks.get(name, ()):
                    self.assertIn(mark, data)

    def test_sound_queue_and_images_on_first_use(self):
        """The fork's own host tests, from the exported series."""
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            subprocess.run(['git', 'init', '-q'], cwd=work, check=True)
            replay_beamng(work, 'native/pw_audio_queue.h', 'tests/test_pw_audio_queue.c', last='0159')
            subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=all', 'tests/test_pw_audio_queue.c', '-o', 'queue'], cwd=work, check=True)
            self.assertRegex(subprocess.check_output([work / 'queue'], text=True, timeout=120), r'queued [01], .* OK')


if __name__ == '__main__':
    unittest.main()
