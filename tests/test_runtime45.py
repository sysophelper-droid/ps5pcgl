# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime .45. Exercise exported sources before release pins and an installed package when present."""
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
import zipfile

VERSION, PREVIOUS = '0.2.0-ps5pcgl.45', '0.2.0-ps5pcgl.44'
ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / 'third_party/prospero-win/patches'
PACKAGE = ROOT / '.toolchain/runtime/package' / (VERSION + '-in-title')
RELEASE = ROOT / 'dist/release' / ('runtime-' + VERSION)
RELEASE_ZIP_SHA256 = 'e4da80cb2bbbeaa43fa125425ce3a31cf0839eb409f9f65874ed7584dc464224'
SOURCE = ROOT / 'steam_online/runtime'


def added(patch, name):
    lines = patch.split('+++ b/' + name + '\n', 1)[1].split('\ndiff --git ', 1)[0].splitlines()
    return ''.join(line[1:] + '\n' for line in lines if line.startswith('+'))


class Runtime45(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lock = json.loads((PATCHES.parent / 'UPSTREAM.json').read_text())
        cls.files = sorted(f for n in ('0164', '0165', '0166') for f in PATCHES.glob(n + '-*.patch'))
        cls.wine, cls.title, cls.logs = [p.read_text() for p in cls.files]

    def test_release_or_pending(self):
        fork = self.lock['fork']
        self.assertIn(PREVIOUS, [fork['runtime_version'], *fork['previous']])
        entries = {p['file']: p for p in fork['patches']}
        if fork['runtime_version'] == PREVIOUS:
            self.assertTrue(all(f.name not in entries for f in self.files))
            return
        self.assertIn(VERSION, [fork['runtime_version'], *fork['previous']])
        names = list(entries)
        self.assertEqual(names[names.index(self.files[0].name):][:3], [f.name for f in self.files])
        self.assertTrue({'steam_online', 'debug_registers', 'child_processes'} <= set(fork['capabilities']))
        for file in self.files:
            entry = entries[file.name]
            if entry.get('sha256'):
                self.assertEqual(entry['sha256'], hashlib.sha256(file.read_bytes()).hexdigest())

    def test_original_wine_patch_and_gating(self):
        p, = SOURCE.glob('1307-*.patch')
        self.assertEqual(added(self.wine, 'wine/patches/' + p.name), p.read_text())
        for s in ('From: prospero-win <prospero-win@invalid>', 'e15fc3af1137f73b37e7a31295a000df5733fd24',
                  '1059-ntdll', '1034-ntdll', 'LGPL-2.1-or-later', 'getenv( "PW_DEBUG_REGS" )'):
            self.assertIn(s, self.wine)
        for p in self.files:
            self.assertIn('From: sysophelper <sysophelper@gmail.com>', p.read_text().split('---\n')[0])

    def test_required_helper_cannot_fall_through(self):
        title = added(self.title, 'native/wine64_main.c')
        for s in ('PW_ONLINE_INIT', 'PW_HELPER_EXITED', 'pw_children_ps5_alive', '!children.hook_set',
                  '!children_helper_wanted', 'pw_online_poll', 'title_notify', 'ps5pcgl/steam-host.ready'):
            self.assertIn(s, self.title)
        steps = ['pw_online_begin(', 'pw_helper_start(', 'pw_online_ready(&online, status) == 1',
                 'pw_online_error(', 'pw_online_end(', 'exit(1)']
        self.assertEqual([title.index(s) for s in steps], sorted(title.index(s) for s in steps))
        self.assertIn('online_required ? pw_children_ps5_alive : NULL', title)
        self.assertIn('if (online_required &&', title)

    def test_unavailable_loader_and_unconfirmed_helper_abort(self):
        title = added(self.title, 'native/wine64_main.c')
        standalone = added((SOURCE / 'title-helper-exit.patch').read_text(), 'native/wine64_main.c')
        self.assertEqual(standalone, title)
        self.assertIn('if (online_required && !helper_ready)', title)
        setup = title[title.index('    if (online_required && (!children.hook_set'):].split('    }', 1)[0] + '    }'
        hook = title[title.index('    int status = PW_HELPER_NO_START;'):title.index('        exit(1);')] + '        exit(1);\n    }'
        source = r"""
#include <assert.h>
enum { PW_HELPER_READY, PW_HELPER_NO_START=7, PW_HELPER_BAD_PATH=8 };
struct { int hook_set; } children;
static int online_required, children_helper_wanted, children_helper, online, ready, result, closed, logged, calls;
static int pw_helper_required_failed(int *cfg,int status){return *cfg && status;}
#define pw_online_begin(s,path) channel_error
#define pw_helper_start(...) (++calls,result)
static int pw_online_ready(int *s,int status){assert(s==&online && !status);return ready;}
static int pw_online_error(int *s){assert(!closed);return 9;}
static void pw_online_end(int *s){assert(logged==9);closed=1;}
#define PS5LOG_LOG(fmt,code,stage) (logged=(stage))
#define leave_game(reason) ((void)0)
#define exit(status) return status
static int run(int channel_error) {
""" + setup.replace('PS5LOG_LOG("PW_ONLINE setup=0");','') + '\n' + hook + r"""
    return 0;
}
int main(void){
    online_required=1;
    for(int bits=0;bits<7;++bits){
        children.hook_set=bits&1;children_helper_wanted=bits&2;children_helper=bits&4;
        assert(run(0)==1 && calls==0);
    }
    children.hook_set=children_helper_wanted=children_helper=1;
    ready=1;assert(run(-1)==1 && closed && !calls);
    closed=0;children_helper_wanted=1;result=9;assert(run(0)==1 && closed);
    closed=0;children_helper_wanted=1;result=0;ready=0;assert(run(0)==1 && closed);
    closed=0;children_helper_wanted=1;ready=-1;assert(run(0)==1 && closed);
    closed=0;children_helper_wanted=1;ready=1;assert(!run(0) && !closed);
    online_required=0;children.hook_set=children_helper_wanted=0;assert(!run(0));
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(['clang','-x','c','-std=c11','-','-o',tmp+'/gate'],input=source,text=True,check=True)
            subprocess.run([tmp+'/gate'],check=True)

    def test_channel_from_the_export(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work).resolve()
            (folder / 'runtime').mkdir()
            (folder / 'drive_c/ps5pcgl').mkdir(parents=True)
            for path in sorted(SOURCE.glob('pw_*.[ch]')):
                text = added(self.title, 'native/' + path.name)
                # pw_online.[ch] in the working mirror now include .46's code-only trace.
                expected = added((SOURCE / 'title-helper-exit.patch').read_text(), 'native/' + path.name) if path.stem == 'pw_online' else path.read_text()
                self.assertEqual(expected, text)
                (folder / 'runtime' / path.name).write_text(text)
            subprocess.run(['clang', '-std=gnu11', '-pthread', '-Wall', '-Wextra', '-Werror', '-I', folder,
                            '-include', ROOT / 'steam_online/tests/title_libc.h', ROOT / 'steam_online/tests/channel_test.c', *sorted((folder / 'runtime').glob('*.c')),
                            '-o', 'channel'], cwd=folder, check=True)
            subprocess.run([folder / 'channel', folder], cwd=folder, check=True, timeout=30)

    def test_raw_game_and_child_output_never_becomes_a_diagnostic(self):
        self.assertIn('pw_diagnostics_private();', self.logs)
        text = added(self.logs, 'native/pw_diagnostics.c')
        gate = text[text.index('static int session_format'):].split('\n}\n')[0] + '\n}\n'
        src = '#include <string.h>\n#include <assert.h>\n' + gate + r'''
int main(void) {
    assert(session_format("PW_ONLINE status=%d stage=%d"));
    assert(session_format("PW_ONLINE begin=1"));
    assert(session_format("PW_ONLINE channel=%d"));
    assert(session_format("PW_ONLINE request=1"));
    assert(session_format("PW_ONLINE spawned=%d"));
    assert(session_format("PW_ONLINE helper=%d"));
    assert(session_format("PW_ONLINE wait=%d ms=%u"));
    assert(session_format("PW_ONLINE game=1"));
    assert(session_format("PW_ONLINE end=%d"));
    assert(!session_format("PW_ONLINE channel=%d path=%s"));
    assert(!session_format("PW_ONLINE wait=%d ms=%u id=%d"));
    assert(!session_format("PW_ONLINE helper=%s"));
    assert(session_format("PW_WINE64 session_end reason=%s"));
    assert(!session_format("WINE %s"));
    assert(!session_format("%s %s"));
    assert(!session_format("%s"));
    assert(!session_format("PW_ONLINE status=%s"));
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(['clang', '-std=c11', '-x', 'c', '-', '-o', tmp + '/check'], input=src, text=True, check=True)
            subprocess.run([tmp + '/check'], check=True)

    def test_milestones_are_fixed_and_the_writer_drains_before_the_next_step(self):
        main = added(self.logs, 'native/wine64_main.c')
        expected = ['begin=1','channel=%d','request=1','spawned=%d','helper=%d','wait=%d ms=%u','game=1','end=%d']
        for event in expected:
            self.assertIn('"PW_ONLINE '+event+'"',main)
        self.assertIn('if (restricted && !strncmp(format, "PW_ONLINE ", 10)) wait_for_writer();',self.logs)
        self.assertIn('pid > 0',main)
        self.assertIn('result.waited_ms',main)
        self.assertIn('pw_online_error(&online)',self.title)
        self.assertIn('PW_ONLINE status=%d stage=%d',self.logs)

    def test_docs(self):
        for path in ('docs/RUNTIME_45.md', 'docs/en/RUNTIME_45.md'):
            text = (ROOT / path).read_text()
            for word in (VERSION, '0164', '0165', '0166', '1307', 'debug_registers', 'steam_online', 'pw_online_ready'):
                self.assertIn(word, text)

    def test_release_zip_pin(self):
        pins = (ROOT / 'src/runtime_pin_data.h').read_text()
        if self.lock['fork']['runtime_version'] == VERSION:
            self.assertIn(f'#define RUNTIME_PIN_VERSION "{VERSION}"', pins)
            self.assertIn(f'#define RUNTIME_PIN_ZIP_SHA256 "{RELEASE_ZIP_SHA256}"', pins)

    @unittest.skipUnless((RELEASE / 'release.json').is_file(), 'no local .45 release')
    def test_release_zip_bytes_and_contents(self):
        # The intermediate package also includes pw.bin and has a different manifest.
        release = json.loads((RELEASE / 'release.json').read_text())
        self.assertEqual(release['zip_sha256'], RELEASE_ZIP_SHA256)
        binary = RELEASE / f'ps5pcgl-runtime-{VERSION}.zip'
        with binary.open('rb') as stream:
            self.assertEqual(hashlib.file_digest(stream, 'sha256').hexdigest(), RELEASE_ZIP_SHA256)
        with zipfile.ZipFile(binary) as z:
            names = {Path(p).name for p in z.namelist()}
            self.assertTrue({'lapy.elf', 'pw.bin'}.isdisjoint(names))
            self.assertIn('pw_child.elf', names)

    @unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'in-title .45 not built')
    def test_package(self):
        package = json.loads((PACKAGE / 'package.json').read_text())
        binary = PACKAGE / package['zip']
        if package.get('zip_sha256'):
            with binary.open('rb') as stream:
                self.assertEqual(hashlib.file_digest(stream, 'sha256').hexdigest(), package['zip_sha256'])
        with zipfile.ZipFile(binary) as z:
            root = 'pw-' + VERSION + '/'
            manifest = json.loads(z.read(root + 'ps5pcgl-runtime.json'))
            self.assertTrue({'steam_online', 'debug_registers', 'child_processes'} <= set(manifest['capabilities']))
            files = {f['path']: f for f in manifest['files']}
            for path, word in [('pw.bin', b'PW_ONLINE status='), ('win/wine/lib/wine/x86_64-unix/ntdll.prx', b'PW_DEBUG_REGS')]:
                data = z.read(root + path)
                self.assertIn(word, data)
                self.assertEqual(hashlib.sha256(data).hexdigest(), files[path]['sha256'])

    @unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'in-title .45 not built')
    def test_helper_imports_exist_in_packaged_wine(self):
        """Check static PE names only. Forwarder resolution and access need the console."""
        import shutil
        reader = shutil.which('llvm-readobj-18') or shutil.which('llvm-readobj')
        if not reader and Path('/opt/homebrew/opt/llvm@18/bin/llvm-readobj').is_file():
            reader = '/opt/homebrew/opt/llvm@18/bin/llvm-readobj'
        hosts = ROOT / 'build/steam-online'
        if not reader or not all((hosts / exe).is_file() for exe in ('steam.exe', 'steam-ceg.exe')):
            self.skipTest('requires llvm-readobj and existing helper images')
        package = json.loads((PACKAGE / 'package.json').read_text())
        with zipfile.ZipFile(PACKAGE / package['zip']) as archive, tempfile.TemporaryDirectory() as work:
            for exe, arch in [('steam.exe','x86_64-windows'), ('steam-ceg.exe','i386-windows')]:
                imports = subprocess.check_output([reader, '--coff-imports', hosts / exe], text=True)
                libraries = re.findall(r'Import \{\n(.*?)\n\}', imports, re.S)
                self.assertTrue(libraries)
                for section in libraries:
                    dll = re.search(r'Name: (\S+)', section)[1].lower()
                    symbols = set(re.findall(r'Symbol: (\S+)', section))
                    self.assertTrue(symbols)
                    path = Path(work) / 'module.dll'
                    path.write_bytes(archive.read(f'pw-{VERSION}/win/wine/lib/wine/{arch}/{dll}'))
                    exports = subprocess.check_output([reader, '--coff-exports', path], text=True)
                    self.assertEqual(symbols - set(re.findall(r'Name: (\S+)', exports)), set(), (exe,dll))
