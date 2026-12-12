# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.12 (since .13 the rollback pin) (docs/RUNTIME_12.md): Beyond: Two Souls takes no input. The game makes only Steam Input's
pads while its INI's EnableSteam is on (its default), which gbe_fork leaves without a controller: the title writes
runtime.ini ([INI] EnableSteam=0) beside it (fork patch 0038, native/pw_game_ini.c). It drops its keyboard while
GetRawInputDeviceList lists none, which the console's Wine never did: Wine patch 0997 lists the server's keyboard and
mouse (fork 0036). Wine patch 0998 and ntdll.prx's sink count a game's input calls and say where the foreground is
(fork 0037)."""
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
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.12'
VERSION, PREVIOUS = '0.2.0-ps5steam.12', '0.2.0-ps5steam.11'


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


class Runtime12Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_and_patches(self):
        fork = self.pw['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertTrue(rm.version_ok(VERSION))
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        # .11, on the console since 2026-11-01, is the rollback pin
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         'd150922a0ccd1a523c9a2c64e4ed9135e94f0c657bbf9a790579f342267a26b5')
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        for number in ('0036', '0037', '0038'):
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
            self.assertEqual(wine['wine_series']['patches'], 108)
            self.assertEqual(wine['wine_series']['previous'][PREVIOUS]['patches'], 106)
            # ntdll.prx (the sink's input counters) and win32u.prx (0997, 0998) change
            before = wine['previous_modules_sha256'][PREVIOUS]
            changed = sorted(name for name, digest in wine['modules_sha256'].items() if before.get(name) != digest)
            self.assertEqual(changed, ['x86_64-unix/ntdll.prx', 'x86_64-unix/win32u.prx'])

    def test_wine_0997(self):
        data = embedded(patch('0036'), '0997-win32u-ps5-a-keyboard-and-a-mouse-in-the-raw-input-device-list.patch')
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', data)
        for token in ('+    ps5_add_input_devices();', 'getenv( "PW_RAWINPUT_DEVICES" )',
                      'ps5_add_input_device( WINE_MOUSE_HANDLE, RIM_TYPEMOUSE,',
                      'ps5_add_input_device( WINE_KEYBOARD_HANDLE, RIM_TYPEKEYBOARD,',
                      # only when the device interfaces gave none of that type
                      'if (device->handle == handle || device->info.dwType == type) return;',
                      '{884b96c3-56ef-11d1-bc8c-00a0c91405dd}', '{378de44c-56ef-11d1-bc8c-00a0c91405dd}',
                      'wine-ps5: raw input keyboard and mouse: %s', '0x140bff3de'):
            self.assertIn(token, data)
        self.assertIn('#ifdef WINE_PS5_USER_DRIVER', data)

    def test_wine_0998_and_sink(self):
        text = patch('0037')
        data = embedded(text, '0998-win32u-ps5-count-a-game-s-input-calls-and-the-foreground.patch')
        for token in ('dlsym( RTLD_DEFAULT, "pw_wine_input_api" )', 'dlsym( RTLD_DEFAULT, "pw_wine_input_focus" )',
                      'ps5_note_input_api( PS5_INPUT_API_RAW_LIST );', 'ps5_note_input_api( PS5_INPUT_API_RAW_DATA );',
                      'ps5_note_input_api( PS5_INPUT_API_KEY_STATE );',
                      'if (status) ps5_note_input_api( PS5_INPUT_API_KEY_STATE_NONE );',
                      'ps5_note_input_api( PS5_INPUT_API_ASYNC_KEY );', 'ps5_note_input_api( PS5_INPUT_API_KEY );',
                      'report_focus( hwnd );', 'tick - last_tick < 250'):
            self.assertIn(token, data)
        for token in ('pw_wine_input_api pw_wine_input_focus pw_wine_input_stats',
                      'void pw_wine_input_stats(PwWineInputStats *out)', '__atomic_add_fetch(&pad_reads,1,',
                      'PW_WINE64 input %s raw_list=%llu', 'PW_WINE64 focus fg=%u newest=%u active=%u focus=%u',
                      '"pw_wine_input_stats"', 'input_api_line("summary", &in);'):
            self.assertIn(token, text)
        # win32u's counter indices and the sink's agree (PS5_INPUT_API_* = PwWineInputStats.api[])
        order = ['RAW_LIST', 'RAW_DATA', 'RAW_BUFFER', 'RAW_REGISTER', 'KEY_STATE', 'ASYNC_KEY', 'KEY', 'KEY_STATE_NONE']
        found = [line.split('PS5_INPUT_API_')[1].split(',')[0].strip() for line in data.split('\n')
                 if line.startswith('+    PS5_INPUT_API_')]
        self.assertEqual(found, order)

    def test_game_ini(self):
        text = patch('0038')
        source = new_file(text, 'native/pw_game_ini.c')
        self.assertIn('const char pw_game_ini_beyond[] = "[INI]\\nEnableSteam=0\\n";', source)
        self.assertIn('strcmp(profile_id, "steam-960990")', source)
        for token in ('getenv("PW_BEYOND_STEAM_INPUT")', 'PW_WINE64 game ini file=runtime.ini status=%s errno=%d',
                      'native/pw_game_ini.c'):
            self.assertIn(token, text)

    @unittest.skipUnless(shutil.which('clang') or shutil.which('cc'), 'no C compiler')
    def test_pw_game_ini_host(self):
        """The fork's own test of native/pw_game_ini.c, built from the patch."""
        text = patch('0038')
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            (work / 'native').mkdir()
            (work / 'tests').mkdir()
            for name in ('native/pw_game_ini.c', 'native/pw_game_ini.h', 'tests/test_pw_game_ini.c'):
                (work / name).write_text(new_file(text, name))
            cc = shutil.which('clang') or shutil.which('cc')
            subprocess.run([cc, '-std=c11', '-D_DEFAULT_SOURCE', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', str(work / 'tests/test_pw_game_ini.c'),
                            str(work / 'native/pw_game_ini.c'), '-o', str(work / 'test_pw_game_ini')], check=True)
            result = subprocess.run([str(work / 'test_pw_game_ini')], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('test_pw_game_ini: ok', result.stdout)

    def test_docs(self):
        for path in ('docs/RUNTIME_12.md', 'docs/en/RUNTIME_12.md'):
            doc = (ROOT / path).read_text()
            for word in ('PW_RAWINPUT_DEVICES=0', 'PW_BEYOND_STEAM_INPUT=1', 'EnableSteam', 'runtime.ini', '0x140bff3de',
                         '0x140bf7f7e', '0x1407ba05c', 'GetRawInputDeviceList', 'SteamController007', PREVIOUS,
                         'PW_WINE64 focus', 'PW_WINE64 input api'):
                self.assertIn(word, doc, path)
        for path in ('docs/GAME_COMPATIBILITY.md', 'docs/en/GAME_COMPATIBILITY.md'):
            self.assertIn(VERSION, (ROOT / path).read_text(), path)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.12 package in .toolchain/runtime')
class Runtime12Artifacts(unittest.TestCase):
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
            names = z.namelist()
            eboot = next((z.read(n) for n in names if n.endswith('PPSA99995/eboot.bin')), None)
            win32u = next((z.read(n) for n in names if n.endswith('x86_64-unix/win32u.prx')), None)
            ntdll = next((z.read(n) for n in names if n.endswith('x86_64-unix/ntdll.prx')), None)
        if eboot is not None:
            for word in (b'PW_WINE64 game ini file=runtime.ini', b'PW_WINE64 focus fg=', b'pw_wine_input_stats'):
                self.assertIn(word, eboot)
        if win32u is not None:
            for word in (b'PW_RAWINPUT_DEVICES', b'pw_wine_input_api', 'ROOT#PS5_'.encode('utf-16-le')):
                self.assertIn(word, win32u)
        if ntdll is not None:
            self.assertIn(b'pw_wine_input_stats', ntdll)


if __name__ == '__main__':
    unittest.main()
