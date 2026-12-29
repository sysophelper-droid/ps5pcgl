# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline replay of fork 0182 and Wine 1321. Only temporary trees are written."""
import errno
import hashlib
from ctypes import create_string_buffer
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.test_runtime47 import LOCK, OFFLINE, PATCHES, PREVIOUS, ROOT, fork_patches, function, replay

FILE = 'dlls/ntdll/unix/file.c'
SWITCH = 'PW_SHOW_PS5STEAM'


def listing_header(tree):
    """Use Wine's real cache builder, including DOS masks, aliases, layer merge and sort."""
    src = (tree / FILE).read_text()
    wide = (tree / 'include/wine/unixlib.h').read_text()
    env = (tree / 'dlls/ntdll/unix/env.c').read_text()

    def section(start, end):
        i = src.index(start)
        return src[i:src.index(end, i)]

    return ''.join([
        *(function(wide, sig) for sig in ('static inline size_t ntdll_wcslen(', 'static inline WCHAR *ntdll_wcscpy(',
                                          'static inline int ntdll_wcscmp(', 'static inline WCHAR *ntdll_wcschr(')),
        function(env, 'int ntdll_wcsicmp('), function(env, 'int ntdll_wcsnicmp('),
        function((tree / 'dlls/ntdll/unix/unix_private.h').read_text(), 'static inline WCHAR *ntdll_wcsupr('),
        function((tree / 'dlls/kernelbase/file.c').read_text(), 'static WCHAR *fixup_mask('),
        function((tree / 'server/fd.c').read_text(), 'static int is_dir_empty('),
        section('#define INVALID_NT_CHARS', '#define MAX_IGNORED_FILES'),
        section('struct file_identity\n', 'static struct file_identity ignored_files'),
        section('struct dir_data_buffer\n', 'static struct dir_data **dir_data_cache'),
        'static const BOOL is_case_sensitive = FALSE;\n',
        function(src, 'static inline BOOL is_invalid_dos_char('),
        section('static BOOL is_wildcard(', 'NTSTATUS errno_to_status('),
        section('static void *get_dir_data_space(', '/* support for a directory queue'),
        section('static ULONG hash_short_file_name(', 'static BOOL append_entry('),
        function(src, 'static BOOL append_entry('),
        section('static NTSTATUS read_directory_data_stat(', 'static unsigned int ps5_base_served'),
        section('static pthread_mutex_t ps5_base_mutex', 'static char *unix_name_from_nt_name('),
        'static char *unix_name_from_nt_name(HANDLE h) { assert(h); return NULL; }\n',
        function(src, 'static const pw_base_dirs *ps5_base_layers('),
        section('#include "pw_dir_name_index.h"', 'static NTSTATUS init_cached_dir_data('),
        function(src, 'static NTSTATUS init_cached_dir_data('),
        section('#ifdef __PROSPERO__\n/* wine/ps5/pw_wine_cwd.h: a directory', 'static NTSTATUS find_file_in_dir('),
        function(src, 'static NTSTATUS find_file_in_dir('),
    ])


class DirectoryListing(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.work = Path(temp.name).resolve()
        fork, wine = cls.work / 'fork', cls.work / 'wine'
        fork.mkdir()
        wine.mkdir()
        replay(fork, ROOT / '.local/fork', LOCK['revision'], [],
               [*(PATCHES.parent / 'upstream-patches' / p['file'] for p in LOCK['wine_ps5']['upstream_patches']),
                *fork_patches(182)])
        series = sorted((fork / 'wine/patches').glob('*.patch'))
        digest = hashlib.sha256(b''.join(p.read_bytes() for p in series[:-1]))
        if digest.hexdigest() != LOCK['wine_ps5']['wine_series']['previous'][PREVIOUS]['sha256'] or not series[-1].name.startswith('1321-'):
            raise AssertionError('expected the published .46 series followed by Wine 1321')
        paths = [FILE, 'dlls/ntdll/unix/env.c', 'dlls/ntdll/unix/unix_private.h',
                 'include/wine/unixlib.h', 'dlls/kernelbase/file.c', 'server/fd.c']
        replay(wine, ROOT / '.toolchain/runtime/src/wine', LOCK['build']['wine']['revision'], paths,
               ['--include=' + path for path in paths] + series[:-1])

        def compile_listing(name, *flags):
            (cls.work / 'listing.h').write_text(listing_header(wine))
            subprocess.run(['clang', '-std=gnu11', '-O2', '-Wall', '-Werror', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=undefined', '-pthread', *flags, '-I.', '-I', fork / 'wine/ps5/files',
                            ROOT / 'tests/runtime47_listing.c', '-o', name], cwd=cls.work, check=True)

        compile_listing('published', '-D__PROSPERO__')
        subprocess.run(['git', 'apply', '--whitespace=error', series[-1]], cwd=wine, check=True,
                       env=dict(OFFLINE, GIT_CEILING_DIRECTORIES=str(cls.work)))
        compile_listing('ps5', '-D__PROSPERO__')
        compile_listing('other')

    def setUp(self):
        self.game = self.work / self._testMethodName
        self.game.mkdir()
        self.env = OFFLINE.copy()
        for key in (SWITCH, 'PW_BASE_DIRS', 'WINEPREFIX', 'TEST_DLLS', 'TEST_NONEMPTY'):
            self.env.pop(key, None)

    def query(self, *args, folder=None, binary='ps5', **extra):
        return subprocess.check_output([self.work / binary, *args], cwd=folder or self.game,
                                       env=dict(self.env, **extra), text=True, timeout=5).splitlines()

    def test_exact_name_masks_and_rollback(self):
        names = ['.other', '.ps5steam-keep', '.ps5steam-steamclient', '.ps5steam.bak', 'a.ps5steam',
                 'steam_api.dll.orig', 'steam_appid.txt', 'steam_settings']
        for name in reversed(names + ['.ps5steam']):
            (self.game / name).mkdir()
        visible = ['.', '..', *names]
        self.assertEqual(self.query(), visible)
        self.assertEqual(self.query('*'), visible)
        self.assertEqual(self.query('.ps5steam*'), names[1:4])
        for mask in ('.ps5steam', 'PS5S~EKT', '*.', '*'):
            with self.subTest(mask=mask):
                self.assertNotIn('.ps5steam', self.query(mask))
                self.assertIn('.ps5steam', self.query(mask, PW_SHOW_PS5STEAM='1'))
                self.assertIn('.ps5steam', self.query(mask, binary='other'))
        for value in ('', '0', '01', '1x', 'true'):
            self.assertEqual(self.query('.ps5steam', PW_SHOW_PS5STEAM=value), [])
        # Separate parent for case-insensitive host volumes.
        (self.game / 'steam_settings/.PS5STEAM').mkdir()
        self.assertEqual(self.query('*', folder=self.game / 'steam_settings'), ['.', '..', '.PS5STEAM'])

    def test_open_contents_delete_and_rename(self):
        hidden = self.game / '.ps5steam'
        (hidden / 'physx/v2').mkdir(parents=True)
        (hidden / 'vcredist').mkdir()
        (hidden / 'install.rec').write_bytes(b'record')
        self.assertEqual(self.query('*', TEST_NONEMPTY='1'), ['.', '..'])
        for name in ('.ps5steam', '.PS5STEAM', 'PS5S~EKT'):
            path, = self.query(name, 'lookup')
            self.assertEqual((self.game / path / 'install.rec').read_bytes(), b'record')
        self.assertEqual(self.query('*', folder=hidden), ['.', '..', 'install.rec', 'physx', 'vcredist'])
        self.assertEqual(self.query('v*', folder=hidden / 'physx'), ['v2'])
        with self.assertRaises(OSError) as exc:
            self.game.rmdir()
        self.assertEqual(exc.exception.errno, errno.ENOTEMPTY)
        moved = self.game.rename(self.game.with_name('moved'))
        self.assertEqual((moved / '.ps5steam/install.rec').read_bytes(), b'record')
        self.assertEqual(self.query('*', folder=moved), ['.', '..'])

    def test_merged_listing(self):
        local = self.game / 'drive_c/windows/system32'
        base = self.game / 'base/system32'
        dlls = self.game / 'wine/x86_64-windows'
        for directory in (local, base, dlls):
            directory.mkdir(parents=True)
            (directory / '.ps5steam').touch()
        (local / 'local.dll').touch()
        (base / 'LOCAL.DLL').touch()
        (base / 'base.dll').touch()
        (dlls / 'BASE.dll').touch()
        (dlls / 'wine.dll').touch()
        self.env.update(WINEPREFIX=str(self.game), PW_BASE_DIRS=str(base.parent), TEST_DLLS=str(dlls.parent))
        expected = [str(base / 'base.dll'), 'local.dll', str(dlls / 'wine.dll')]
        self.assertEqual(self.query('*', folder=local), ['.', '..', *expected])
        self.assertEqual(self.query('*.dll', folder=local), expected)
        self.assertEqual(self.query('*', folder=local, PW_SHOW_PS5STEAM='1'), ['.', '..', '.ps5steam', *expected])

    def test_alan_wake_pack_walk(self):
        # Directory tree from the two searches per folder in .local/aw/scan.txt.
        # Deliberately create siblings out of order. Never sort in the model.
        for path in ('steam_settings', 'data/videos', 'data/config', 'bonus_material/videos',
                     'bonus_material/pdf', 'bonus_material/music/soundtrack AWN', 'bonus_material/images',
                     'bonus', 'alan_wake_files', '.ps5steam/vcredist', '.ps5steam/staging'):
            (self.game / path).mkdir(parents=True)
        for path in ('data/ep999-000.rmdp', 'steam_api.dll.orig', 'steam_appid.txt'):
            (self.game / path).touch()

        def walk(**env):
            slots = [create_string_buffer(2048) for _ in range(32)]
            calls = 0
            searches, packs = [], []

            def rstr(text):
                nonlocal calls
                slot = slots[calls % len(slots)]
                slot.value = text.encode('ascii')
                calls += 1
                return slot

            pattern = rstr('*.rmdp')  # retain the pointer, not a copy of the mask

            def find(text):
                searches.append(rstr(text).value.decode('ascii'))
                *parts, mask = searches[-1].split('\\')
                folder = self.game.joinpath(*parts)
                return self.query(mask, folder=folder, **env) if folder.is_dir() else []

            def scan(path):
                packs.extend(find(path + '\\' + pattern.value.decode('ascii')))
                for child in find(path + '\\*.'):
                    if child not in ('.', '..') and self.game.joinpath(*path.split('\\'), child).is_dir():
                        scan(rstr(path + '\\' + child).value.decode('ascii'))

            scan('.')
            return searches, packs

        old, missed = walk(binary='published')
        self.assertEqual(walk(PW_SHOW_PS5STEAM='1'), (old, missed))
        self.assertEqual(missed, [])
        self.assertEqual(old[22], r'.\bonus_material\videos\.\bonus_material\pdf\*.')
        self.assertEqual(old[24], r'.\data\.\bonus_material\pdf\*.')
        trace = ROOT / '.local/aw/scan.txt'
        if trace.is_file():
            self.assertEqual(old[:30], trace.read_text().splitlines()[:30])

        new, found = walk()
        self.assertEqual(new[:16], old[:2] + old[8:22])
        self.assertEqual(new[16], r'.\bonus_material\videos\*.rmdp')
        self.assertEqual(new[18], r'.\data\*.rmdp')
        self.assertEqual(new[22], r'.\data\videos\.\data\config\*.')
        self.assertEqual(found, ['ep999-000.rmdp'])
