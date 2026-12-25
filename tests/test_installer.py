"""Exercise the actual first-install C code against an isolated host directory."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import native_app


# libSceSystemService stub of the console language (console/console_lang.h): PS5PCGL_TEST_SCE_LANG = SCE index or "fail".
SYS_STUB = r'''
#include <stdlib.h>
#include <string.h>
int sceSystemServiceParamGetInt(int id,int *v){const char *e=getenv("PS5PCGL_TEST_SCE_LANG");if(id!=1)return -1;
 if(e&&!strcmp(e,"fail"))return -1;*v=e?atoi(e):16;return 0;}   /* 16 = Polish (SCE index), 1 = English (US) */
'''
MARKER = 'NOTIFY PS5 PC Game Launcher: ELF dziala! Build 0123456789ab\n'


class InstallerTests(unittest.TestCase):
    def compile_installer(self, work, entries, source='install_screen.c'):
        (work / "build_info.h").write_text(
            '#define PS5PCGL_BUILD_ID "0123456789ab"\n'
            '#define PS5PCGL_SDK_VERSION "v0.44"\n'
            '#define PS5PCGL_LOG_HOST ""\n#define PS5PCGL_LOG_PORT 9022\n')
        if entries is not None:  # None: keep a generated install_data.h
            (work / "install_data.h").write_text(
                'static const unsigned char data[] = {1,2,3,4};\n'
                'static const struct {const char *path; const unsigned char *data; size_t size;} '
                'install_files[] = {\n' +
                ''.join('{"' + name + '",data,sizeof(data)},\n' for name in entries) + '};\n')
        (work / "stub.c").write_text(
            '#include <stddef.h>\n#include <stdio.h>\nint sceKernelSendNotificationRequest(int a,void*b,size_t c,int d)'
            '{(void)a;(void)c;(void)d;printf("NOTIFY %s\\n",(char*)b+45);return 0;}\n' + SYS_STUB)
        subprocess.run(['/usr/bin/clang', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-I', str(work), '-I', str(ROOT / 'src'),
                        '-DINSTALL_ROOT="' + str(work / 'homebrew') + '"',
                        '-DCONSOLE_LANG_DIRS="' + str(work / 'private') + '"',
                        str(ROOT / 'console' / source), str(ROOT / 'src/diagnostics.c'), str(ROOT / 'src/i18n.c'),
                        str(ROOT / 'src/i18n_plural.c'), str(work / 'stub.c'), '-o', str(work / 'install')], check=True)
        return work / 'install'

    def test_first_install_readback_and_refusal_to_overwrite(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            executable = self.compile_installer(work, ['eboot.bin', 'sce_sys/param.json'])
            run = subprocess.run([executable], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            app = work / 'homebrew/PPSA99587'
            self.assertEqual((app / 'eboot.bin').read_bytes(), bytes([1, 2, 3, 4]))
            self.assertEqual((app / 'eboot.bin').stat().st_mode & 0o111, 0o111)
            self.assertTrue(any(json.loads(line)['event'] == 'install.ready' for line in run.stdout.splitlines()))
            (app / 'sentinel').write_text('user data')
            again = subprocess.run([executable], capture_output=True, text=True)
            self.assertEqual(again.returncode, 1)
            self.assertEqual((app / 'sentinel').read_text(), 'user data')
            self.assertEqual((app / 'eboot.bin').read_bytes(), bytes([1, 2, 3, 4]))
            self.assertNotIn('install.ready', again.stdout)

    def test_notification_language_follows_ui_lang_txt_then_the_console(self):
        """console/console_lang.h: ui-lang.txt of the app ("pl" / "en" / "auto"), else the PS5 language; marker untranslated."""
        pl, en = MARKER + 'Zainstalowano PS5 PC Game Launcher.', MARKER + 'PS5 PC Game Launcher installed.'
        cases = [(None, None, pl), (None, '1', en), (None, '16', pl), (None, 'fail', en), (None, '8', en),   # no file: the console
                 ('pl\n', '1', pl), ('en\n', '16', en), ('auto\n', '1', en), ('auto', '16', pl), ('de\n', '16', en),
                 ('garbage!\n', '16', pl), ('', '1', en), ('x' * 64, '16', pl), ('link', '1', en)]
        for content, system, expected in cases:
            with self.subTest(content=content, system=system), tempfile.TemporaryDirectory() as tmp:
                work = Path(tmp); executable = self.compile_installer(work, ['eboot.bin'])
                (work / 'private').mkdir()
                if content == 'link':   # a symlink is never followed: the console language decides
                    (work / 'target.txt').write_text('pl\n'); (work / 'private/ui-lang.txt').symlink_to(work / 'target.txt')
                elif content is not None: (work / 'private/ui-lang.txt').write_text(content)
                env = dict(__import__('os').environ); env.pop('PS5PCGL_TEST_SCE_LANG', None)
                if system: env['PS5PCGL_TEST_SCE_LANG'] = system
                run = subprocess.run([executable], capture_output=True, text=True, env=env)
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
                self.assertIn(expected + '\n', run.stdout)

    def test_partial_install_failure_removes_only_created_title(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            root = work / 'homebrew'
            root.mkdir()
            (root / 'other-title').mkdir()
            (root / 'other-title/save').write_text('keep')
            executable = self.compile_installer(work, ['eboot.bin', 'missing/data.bin'])
            run = subprocess.run([executable], capture_output=True, text=True)
            self.assertEqual(run.returncode, 1)
            self.assertFalse((root / 'PPSA99587').exists())
            self.assertEqual((root / 'other-title/save').read_text(), 'keep')
            self.assertIn('install.failed', run.stdout)
            self.assertNotIn('install.ready', run.stdout)

    def test_repair_requires_exact_contents_before_chmod(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            app = work / 'homebrew/PPSA99587'
            (app / 'sce_sys').mkdir(parents=True)
            (app / 'sce_module').mkdir()
            eboot = app / 'eboot.bin'
            param = app / 'sce_sys/param.json'
            eboot.write_bytes(bytes([1, 2, 3, 4]))
            eboot.chmod(0o644)
            param.write_bytes(b'wrong')
            executable = self.compile_installer(work, ['eboot.bin', 'sce_sys/param.json'], 'repair_screen.c')
            failed = subprocess.run([executable], capture_output=True, text=True)
            self.assertEqual(failed.returncode, 1)
            self.assertEqual(eboot.stat().st_mode & 0o777, 0o644)
            self.assertEqual(param.read_bytes(), b'wrong')
            param.write_bytes(bytes([1, 2, 3, 4]))
            repaired = subprocess.run([executable], capture_output=True, text=True)
            self.assertEqual(repaired.returncode, 0, repaired.stdout + repaired.stderr)
            self.assertEqual(eboot.stat().st_mode & 0o777, 0o755)
            self.assertIn('install.permissions_ready', repaired.stdout)
            self.assertIn(MARKER + 'Uprawnienia testu ekranu poprawione.\n', repaired.stdout)
            repaired = subprocess.run([executable], capture_output=True, text=True,
                                      env={**__import__('os').environ, 'PS5PCGL_TEST_SCE_LANG': '18'})   # en-GB
            self.assertIn(MARKER + 'Screen test permissions repaired.\n', repaired.stdout)

    def test_package_with_lapy_and_psfwd_template_installs_nested_folders(self):
        names = ['eboot.bin', 'sce_module/libc.prx', 'sce_sys/icon0.png', 'lapy.elf', 'psfwd/eboot.bin',
                 'psfwd/sce_module/libc.prx', 'psfwd/launcher.elf', 'steam-online/steam.exe', 'steam-online/steam-ceg.exe', 'sce_sys/param.json']
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            run = subprocess.run([self.compile_installer(work, names)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            app = work / 'homebrew/PPSA99587'
            for name in names:
                self.assertEqual((app / name).read_bytes(), bytes([1, 2, 3, 4]))
                self.assertEqual((app / name).stat().st_mode & 0o777, 0o755)
            ready = [json.loads(line) for line in run.stdout.splitlines() if 'install.ready' in line]
            self.assertEqual(ready[0]['result'], len(names))

    def test_failure_after_psfwd_files_removes_the_created_folders(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            executable = self.compile_installer(work, ['eboot.bin', 'psfwd/sce_module/libc.prx', 'psfwd/launcher.elf',
                                                       'missing/data.bin'])
            run = subprocess.run([executable], capture_output=True, text=True)
            self.assertEqual(run.returncode, 1)
            self.assertFalse((work / 'homebrew/PPSA99587').exists())

    def test_generated_install_data_embeds_identical_files_once(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            package = work / 'package'
            contents = {'eboot.bin': b'eboot', 'sce_module/libc.prx': b'shim', 'psfwd/sce_module/libc.prx': b'shim',
                        'sce_sys/param.json': b'{}'}
            for name, data in contents.items():
                (package / name).parent.mkdir(parents=True, exist_ok=True)
                (package / name).write_bytes(data)
            embedded = native_app.write_install_data(work / 'install_data.h', package, list(contents))
            self.assertEqual(embedded, len(b'eboot') + len(b'shim') + len(b'{}'))
            self.assertEqual((work / 'install_data.h').read_text().count('static const unsigned char'), 3)
            executable = self.compile_installer(work, None)
            run = subprocess.run([executable], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            for name, data in contents.items():
                self.assertEqual((work / 'homebrew/PPSA99587' / name).read_bytes(), data)


class CompanionTests(unittest.TestCase):
    """lapy.elf and the psfwd template are packaged only with their pinned sums."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        work = self.work = Path(self.tmp.name)
        self.lapy = work / 'lapy/PPSA99587/lapy.elf'
        self.lapy.parent.mkdir(parents=True)
        self.lapy.write_bytes(b'helper')
        digest = native_app.ps5.sha256(self.lapy)
        self.lock = work / 'pw.json'
        self.lock.write_text(json.dumps({'build': {'lapy': {'target_title': 'PPSA99587', 'helper_sha256': digest,
                                                            'helper_build_id': 'b' * 64}}}))
        self.psfwd = work / 'psfwd'
        sums = {}
        for name, data in [('eboot.bin', b'forwarder'), ('sce_module/libc.prx', b'shim'), ('launcher.elf', b'launcher')]:
            path = self.psfwd / 'template' / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            sums['template/' + name] = native_app.ps5.sha256(path)
        (self.psfwd / 'UPSTREAM.json').write_text(json.dumps({'revision': 'r', 'files_sha256': sums}))
        self.header = work / 'psfwd_tile.h'
        self.header.write_text(''.join(f'#define {macro} "{sums["template/" + name]}"\n'
                                       for name, macro in native_app.PSFWD_MACROS.items()))
        for name, value in [('PW_LOCK', self.lock), ('LAPY', self.lapy), ('PSFWD', self.psfwd), ('PSFWD_HEADER', self.header)]:
            patcher = patch.object(native_app, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_verified_companions_are_staged_at_their_package_paths(self):
        app = self.work / 'app'
        staged = native_app.stage_companions(app)
        self.assertEqual(sorted(staged), ['lapy.elf', 'psfwd/eboot.bin', 'psfwd/launcher.elf', 'psfwd/sce_module/libc.prx'])
        self.assertEqual((app / 'lapy.elf').read_bytes(), b'helper')
        self.assertEqual((app / 'psfwd/sce_module/libc.prx').read_bytes(), b'shim')
        self.assertTrue(set(staged) <= set(native_app.PACKAGE_FILES))

    def test_changed_or_missing_inputs_stop_the_build(self):
        cases = [
            ('changed helper', lambda: self.lapy.write_bytes(b'other'), 'lapy.elf: suma'),
            ('changed template', lambda: (self.psfwd / 'template/launcher.elf').write_bytes(b'x'), 'psfwd/launcher.elf: suma'),
            ('header drift', lambda: self.header.write_text(self.header.read_text().replace('PSFWD_LIBC', 'X')), 'psfwd_tile.h'),
            ('missing helper', lambda: self.lapy.unlink(), 'runtime_build.py lapy'),
            ('helper for another title', lambda: self.lock.write_text(self.lock.read_text().replace('PPSA99587', 'PPSA99995')), 'PPSA99587'),
            ('stale helper manifest', lambda: (self.lapy.parent / 'lapy-manifest.json').write_text(json.dumps(
                {'elf_sha256': '0' * 64, 'build_id': 'b' * 64, 'target_title': 'PPSA99587'})), 'lapy-manifest'),
        ]
        for label, damage, message in cases:
            with self.subTest(label):
                self.setUp()
                damage()
                with self.assertRaisesRegex(RuntimeError, message):
                    native_app.stage_companions(self.work / 'app')

    def test_repository_pins_agree(self):
        upstream = json.loads((ROOT / 'third_party/ps5-forwarder-format/UPSTREAM.json').read_text())['files_sha256']
        header = (ROOT / 'src/psfwd_tile.h').read_text()
        for name, macro in native_app.PSFWD_MACROS.items():
            self.assertIn(f'#define {macro} "{upstream["template/" + name]}"', header)
        lapy = json.loads((ROOT / 'third_party/prospero-win/UPSTREAM.json').read_text())['build']['lapy']
        self.assertEqual(lapy['target_title'], 'PPSA99587')
        self.assertEqual(upstream['template/sce_module/libc.prx'], native_app.SHIM_SHA)


if __name__ == '__main__':
    unittest.main()
