# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.11 (docs/RUNTIME_11.md): a game that shows nothing for 10 s gets an overlay (fork patch
0033, native/pw_stall.c: "Przygotowywanie gry… M:SS" / "Gra nie odpowiada od M:SS"), at 20 s the session log gets where
Wine's threads are (0034 = Wine patch 0995, __wine_ps5_thread_dump), and occlusion query pools that never complete are
read partially after PW_VK_OCCLUSION_TIMEOUT_MS (0035 = Wine patch 0996; Beyond: Two Souls spins on GetData)."""
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'docker/runtime'))
import runtime_manifest as rm  # noqa: E402
from tests.leak_terms import leak_terms

LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.11'
VERSION, PREVIOUS = '0.2.0-ps5steam.11', '0.2.0-ps5steam.10'


def patch(number: str) -> str:
    return next(PATCHES.glob(number + '-*.patch')).read_text()


def new_file(text: str, path: str) -> str:
    """A file the patch creates, from its + lines."""
    lines = text.split('\n')
    start = lines.index(f'+++ b/{path}')
    out = []
    for line in lines[start + 2:]:
        if not line.startswith('+'):
            break
        out.append(line[1:])
    return '\n'.join(out) + '\n'


def embedded(text: str, name: str) -> str:
    return new_file(text, f'wine/patches/{name}')


class Runtime11Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_and_patches(self):
        fork = self.pw['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertTrue(rm.version_ok(VERSION))
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         '91e1eb746ae124853b5536a1d8d9afbf5b9bc8702dcb1a4350f567670cbcc033')
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        for number in ('0033', '0034', '0035'):
            self.assertIn(number, [n[:4] for n in listed])
            text = patch(number)
            self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
            [self.assertNotIn(term, text.lower()) for term in leak_terms()]
            self.assertNotIn('Claude', text)
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])
        wine = self.pw['wine_ps5']
        if fork['runtime_version'] == VERSION:
            self.assertEqual(wine['wine_series']['patches'], 106)
            self.assertEqual(wine['wine_series']['previous'][PREVIOUS]['patches'], 104)
            # only ntdll.prx (0995) and win32u.prx (0996) change
            before = wine['previous_modules_sha256'][PREVIOUS]
            changed = sorted(name for name, digest in wine['modules_sha256'].items() if before.get(name) != digest)
            self.assertEqual(changed, ['x86_64-unix/ntdll.prx', 'x86_64-unix/win32u.prx'])

    def test_overlay_and_log(self):
        text = patch('0033')
        main = text  # the title's lines are in the patch's wine64_main.c hunks
        for token in ('PW_WINE64 stall start kind=%s after_ms=%llu', 'PW_WINE64 stall end kind=%s after_ms=%llu',
                      'PW_WINE64 stall threads n=%d total=%u answered=%u round=%d status=%u',
                      'PW_WINE64 vk presenting=%d at_ms=%llu', 'getenv("PW_STALL_OVERLAY")', 'getenv("PW_STALL_DUMP")',
                      '"__wine_ps5_thread_dump"', 'pw_stall_draw(loading->pixels', 'vulkan_frames_flip(&vulkan_frames, &image'):
            self.assertIn(token, main)
        source = new_file(text, 'native/pw_stall.c')
        for token in ('Przygotowywanie gry\\xe2\\x80\\xa6 %llu:%02llu', 'Gra nie odpowiada od %llu:%02llu',
                      '"Options + Create (1 s) \\xe2\\x80\\x94 zamknij gr\\xc4\\x99"',
                      'potrwa\\xc4\\x87 kilka minut)'):
            self.assertIn(token, source)

    @unittest.skipUnless(shutil.which('clang') or shutil.which('cc'), 'no C compiler')
    def test_pw_stall_host(self):
        """The fork's own test of native/pw_stall.c, built from the patch."""
        text = patch('0033')
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            (work / 'native').mkdir()
            (work / 'tests').mkdir()
            for name in ('native/pw_stall.c', 'native/pw_stall.h', 'tests/test_pw_stall.c'):
                (work / name).write_text(new_file(text, name))
            cc = shutil.which('clang') or shutil.which('cc')
            subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                            str(work / 'tests/test_pw_stall.c'), str(work / 'native/pw_stall.c'), '-o',
                            str(work / 'test_pw_stall')], check=True)
            result = subprocess.run([str(work / 'test_pw_stall')], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('test_pw_stall: ok', result.stdout)

    def test_wine_0995(self):
        data = embedded(patch('0034'), '0995-ntdll-ps5-where-each-thread-is-for-the-title.patch')
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', data)
        for token in ('PW_NATIVE_SIGNAL_ENTRY( pw_sample )', 'pw_native_sigaction( SIGUSR2, &action, NULL )',
                      'action.sa_mask = server_block_set;', 'CLOCK_THREAD_CPUTIME_ID',
                      'pthread_mutex_trylock( &virtual_mutex )',
                      'DECLSPEC_EXPORT int __wine_ps5_thread_dump( struct pw_thread_dump *dump, unsigned int size, unsigned int wait_ms )',
                      'if (wait_ms > 100) wait_ms = 100;', '#define PW_DUMP_MAGIC   0x50574454'):
            self.assertIn(token, data)
        # the handler reads only the thread's own Windows stack, below its base
        self.assertIn('sample->win_rsp < (ULONG_PTR)teb->Tib.StackBase', data)
        self.assertIn('__wine_ps5_thread_dump', patch('0034').split('wine/patches/0995')[0])

    def test_wine_0996(self):
        data = embedded(patch('0035'), '0996-win32u-ps5-occlusion-queries-that-never-complete.patch')
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', data)
        for token in ('getenv( "PW_VK_OCCLUSION_TIMEOUT_MS" )', ': 500;', 'info->queryType != VK_QUERY_TYPE_OCCLUSION',
                      '(flags & (VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_PARTIAL_BIT))) return res;',
                      'flags | VK_QUERY_RESULT_PARTIAL_BIT', 'VK_QUERY_RESULT_WITH_AVAILABILITY_BIT',
                      '    ps5_occlusion_hook( device );', 'wine-ps5: occlusion queries partial=%llu'):
            self.assertIn(token, data)

    def test_docs(self):
        for path in ('docs/RUNTIME_11.md', 'docs/en/RUNTIME_11.md'):
            doc = (ROOT / path).read_text()
            for word in ('PW_STALL_OVERLAY=0', 'PW_STALL_DUMP=0', 'PW_VK_OCCLUSION_TIMEOUT_MS', 'Beyond', '0x140c7c420',
                         '0x1406750e8', 'libScePad', PREVIOUS, 'stall threads', 'SIGUSR2'):
                self.assertIn(word, doc, path)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.11 package in .toolchain/runtime')
class Runtime11Artifacts(unittest.TestCase):
    def test_package(self):
        own = PACKAGE / f'UPSTREAM-{VERSION}.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version'], manifest['template']), (VERSION,) * 3)
        self.assertEqual(package['eboot_sha256'], pw['fork']['eboot_sha256'])
        self.assertEqual(rm.check_document(manifest), [])
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(package['wine_modules']['win/wine/lib/wine/' + name], digest, name)
        self.assertEqual((PACKAGE / 'SHA256SUMS').read_text().split()[0], package['zip_sha256'])
        with zipfile.ZipFile(next(PACKAGE.glob('*.zip'))) as z:
            eboot = z.read('PPSA99995/eboot.bin') if 'PPSA99995/eboot.bin' in z.namelist() else None
        if eboot is not None:
            for word in (b'PW_WINE64 stall start', b'__wine_ps5_thread_dump'):
                self.assertIn(word, eboot)


if __name__ == '__main__':
    unittest.main()
