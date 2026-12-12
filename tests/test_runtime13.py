# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.13 (docs/RUNTIME_13.md): .12's runtime.ini did nothing for Beyond: Two Souls' pads - the game's
Steam build never loads it (its loader at 0x1407ad4f0 has no caller). Wine patch 0999 (fork 0039) has the PE loader turn
the default of Quantic Dream's EnableSteam setting off in memory, found by the executable's contents (RTTI of the engine's
INPUT_API_STEAM class + "lea reg,[rip+"EnableSteam"]" + "mov r9b,1"), so the game takes libpad's XInput pad and
libScePad's DualSense; PW_QD_STEAM_INPUT=1 keeps Steam Input, for which the app maps gbe_fork's controller
(steam_settings/controller/GamepadSetting.txt). The title removes .12's runtime.ini (fork 0040)."""
import hashlib
import json
import os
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
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.13'
VERSION, PREVIOUS = '0.2.0-ps5steam.13', '0.2.0-ps5steam.12'


def patch(number: str) -> str:
    return next(PATCHES.glob(number + '-*.patch')).read_text()


def new_file(text: str, path: str) -> str:
    """A file the patch creates (or the + lines of its first hunk for it)."""
    lines = text.split('\n')
    start = lines.index(f'+++ b/{path}')
    out = []
    for line in lines[start + 2:]:
        if not line.startswith('+'):
            break
        out.append(line[1:])
    return '\n'.join(out) + '\n'


class Runtime13Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_and_patches(self):
        fork = self.pw['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertTrue(rm.version_ok(VERSION))
        # .12, on the console since 2026-11-01 (keyboard and mouse work), is the rollback pin
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         'e479c96a72e2254f0c7f4938449ed005dd6d8d712702fb385f301d45d59c0826')
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        for number in ('0039', '0040'):
            text = patch(number)
            self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
            [self.assertNotIn(term, text.lower()) for term in leak_terms()]
            self.assertNotIn('Claude', text)
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])
        wine = self.pw['wine_ps5']
        if fork['runtime_version'] == VERSION:
            self.assertEqual(wine['wine_series']['patches'], 109)
            self.assertEqual(wine['wine_series']['previous'][PREVIOUS]['patches'], 108)
            before = wine['previous_modules_sha256'][PREVIOUS]
            changed = sorted(name for name, digest in wine['modules_sha256'].items() if before.get(name) != digest)
            # only the PE ntdll (its loader); i386's is built from the same loader.c
            self.assertTrue(changed and set(changed) <= {'x86_64-windows/ntdll.dll', 'i386-windows/ntdll.dll'}, changed)
            self.assertIn('x86_64-windows/ntdll.dll', changed)

    def test_wine_0999(self):
        data = new_file(patch('0039'), 'wine/patches/0999-ntdll-ps5-quantic-dream-s-games-take-their-pads-without-steam-input.patch')
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', data)
        for token in ('".?AVINPUT_API_STEAM@KINPUT@QDT@@"', 'key[] = "EnableSteam"', 'L"PW_QD_STEAM_INPUT"',
                      'nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64', 'sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE',
                      "(p[0] != 0x48 && p[0] != 0x4c) || p[1] != 0x8d || (p[2] & 0xc7) != 0x05",
                      'q[0] == 0x41 && q[1] == 0xb1 && q[2] == 0x01', 'if (sites != 1)', '*(BYTE *)site = 0;',
                      'NtFlushInstructionCache', '+        quantic_input( wm->ldr.DllBase );',
                      'wine-ps5: Quantic Dream input: EnableSteam default off'):
            self.assertIn(token, data)

    def test_site_in_beyond(self):
        """The 0999 search, in Python, over Beyond: Two Souls' unwrapped executable when it is at hand (not in the repo)."""
        exe = Path(os.environ.get('BEYOND_EXE', '/nonexistent'))
        if not exe.is_file():
            self.skipTest('BEYOND_EXE: no unwrapped Beyond: Two Souls executable here')
        import struct
        data = exe.read_bytes()
        pe = struct.unpack_from('<I', data, 0x3c)[0]
        count, opt = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
        sections = []
        for i in range(count):
            o = pe + 24 + opt + 40 * i
            vs, va, rs, ra = struct.unpack_from('<IIII', data, o + 8)
            sections.append((va, vs, ra, rs, struct.unpack_from('<I', data, o + 36)[0]))
        image = bytearray(max(va + max(vs, rs) for va, vs, ra, rs, _ in sections))
        for va, vs, ra, rs, _ in sections:
            image[va:va + min(vs, rs)] = data[ra:ra + min(vs, rs)]
        keys, engine = [], False
        for va, vs, ra, rs, ch in sections:
            if ch & 0x20000000:
                continue
            blob = bytes(image[va:va + vs])
            engine |= b'.?AVINPUT_API_STEAM@KINPUT@QDT@@' in blob
            at = blob.find(b'EnableSteam\0')
            while at != -1:
                keys.append(va + at)
                at = blob.find(b'EnableSteam\0', at + 1)
        self.assertTrue(engine)
        sites = []
        for va, vs, ra, rs, ch in sections:
            if not ch & 0x20000000:
                continue
            for p in range(va, va + vs - 39):
                if image[p] not in (0x48, 0x4c) or image[p + 1] != 0x8d or image[p + 2] & 0xc7 != 5:
                    continue
                if p + 7 + struct.unpack_from('<i', image, p + 3)[0] not in keys:
                    continue
                window = bytes(image[p + 7:p + 7 + 32])
                if b'\x41\xb1\x01' in window:
                    sites.append(p + 7 + window.index(b'\x41\xb1\x01') + 2)
        self.assertEqual([hex(0x140000000 + s) for s in sites], ['0x1407ba04c'])

    @unittest.skipUnless(shutil.which('clang') or shutil.which('cc'), 'no C compiler')
    def test_pw_game_ini_cleanup_host(self):
        text = patch('0040')
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            (work / 'native').mkdir()
            (work / 'tests').mkdir()
            fork = ROOT / '.local/night-2026-10-30/rt6/prospero-win'
            if not (fork / 'native/pw_game_ini.c').is_file():
                self.skipTest('no fork checkout')
            for name in ('native/pw_game_ini.c', 'native/pw_game_ini.h', 'tests/test_pw_game_ini.c'):
                shutil.copy(fork / name, work / name)
            self.assertIn('pw_game_ini_cleanup', (work / 'native/pw_game_ini.h').read_text())
            cc = shutil.which('clang') or shutil.which('cc')
            subprocess.run([cc, '-std=c11', '-D_DEFAULT_SOURCE', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', str(work / 'tests/test_pw_game_ini.c'),
                            str(work / 'native/pw_game_ini.c'), '-o', str(work / 't')], check=True)
            result = subprocess.run([str(work / 't')], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('test_pw_game_ini: ok', result.stdout)
        self.assertIn('pw_game_ini_cleanup(game_host_dir, &ini_error)', text)

    def test_docs(self):
        for path in ('docs/RUNTIME_13.md', 'docs/en/RUNTIME_13.md'):
            doc = (ROOT / path).read_text()
            for word in ('PW_QD_STEAM_INPUT=1', 'EnableSteam', '0x1407ad4f0', '0x1407ba04a', 'GamepadSetting', 'Heavy Rain',
                         'Detroit', '960910', '1222140', PREVIOUS, 'xinput=', 'ds_reads='):
                self.assertIn(word, doc, path)
        for path in ('docs/GAME_COMPATIBILITY.md', 'docs/en/GAME_COMPATIBILITY.md'):
            text = (ROOT / path).read_text()
            for word in (VERSION, 'Heavy Rain', 'Detroit'):
                self.assertIn(word, text, path)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.13 package in .toolchain/runtime')
class Runtime13Artifacts(unittest.TestCase):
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
        with zipfile.ZipFile(next(PACKAGE.glob('*.zip'))) as z:
            ntdll = next((z.read(n) for n in z.namelist() if n.endswith('x86_64-windows/ntdll.dll')), None)
        if ntdll is not None:
            self.assertIn(b'.?AVINPUT_API_STEAM@KINPUT@QDT@@', ntdll)
            self.assertIn('PW_QD_STEAM_INPUT'.encode('utf-16-le'), ntdll)


if __name__ == '__main__':
    unittest.main()
