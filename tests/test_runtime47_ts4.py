# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline Wine 1322 replay. Compile patched source, never the developer's checkout."""
import hashlib
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.test_runtime47 import LOCK, OFFLINE, PATCHES, PREVIOUS, ROOT, VERSION, fork_patches, function, replay


def between(src, start, end):
    i = src.index(start)
    return src[i:src.index(end, i)]


def host_header(wine):
    vm = (wine / 'dlls/ntdll/unix/virtual.c').read_text()
    server = (wine / 'server/mapping.c').read_text()
    # Keep the actual request path. Exclude the unrelated PE loader and remote-process APCs.
    mapping = function(vm, 'static unsigned int virtual_map_section(')
    mapping = mapping.replace(between(mapping, '    if (pe_mapping)', '    base = *addr_ptr;'),
                              '    assert(!pe_mapping);\n')
    unmap = function(vm, 'static NTSTATUS unmap_view_of_section(')
    unmap = unmap.replace(between(unmap, '    if (process != NtCurrentProcess())', '    server_enter_uninterrupted_section'),
                          '    assert(process == NtCurrentProcess());\n')
    unmap = unmap.replace(between(unmap, '    if (view->protect & VPROT_SYSTEM)', '    if (rex_contains('),
                          '    assert(!(view->protect & VPROT_SYSTEM));\n#ifdef __PROSPERO__\n')
    high = between(vm, '        void *heap = NULL, *high = NULL;', '        /* The part of the high area')
    return ''.join([
        between(vm, 'struct file_view\n', '/* Conversion from VPROT'),
        between(vm, '#define ROUND_ADDR(', '#define VIRTUAL_DEBUG_DUMP_VIEW'),
        between(vm, 'static const size_t pages_vprot_shift', '#else'),
        between(vm, '#define PS5_MAP_FIXED', '/* Wine patch 1260'),
        function(vm, 'static int ps5_role('), function(vm, 'static BOOL rex_target('),
        function(vm, 'static void ps5_add_high('),
        'static void init_high(void) {\n', high, '    (void)heap; (void)bounded;\n}\n',
        between(vm, 'struct range_entry\n', 'static inline BOOL is_beyond_limit('),
        function(vm, 'static struct range_entry *free_ranges_lower_bound('),
        function(vm, 'static void *find_reserved_free_area('),
        function(vm, 'static inline BOOL is_vprot_exec_write('),
        function(vm, 'static inline int is_view_valloc('),
        function(vm, 'static BYTE get_page_vprot('), function(vm, 'static BYTE get_host_page_vprot('),
        between(vm, 'static struct { const char *page; unsigned int steps; BOOL whole;', 'static BOOL set_page_vprot_exec_write_protect('),
        function(vm, 'static BOOL alloc_pages_vprot('),
        function(vm, 'static int compare_view('), function(vm, 'static int get_unix_prot('),
        function(vm, 'static struct file_view *find_view('), function(vm, 'static inline BOOL is_write_watch_range('),
        function(vm, 'static struct file_view *find_view_range('),
        'static void rex_forget(struct file_view *);\nstatic int rex_protect(void *,size_t,int);\n',
        function(vm, 'static void unregister_view('), function(vm, 'static void delete_view('),
        function(vm, 'static void register_view('), function(vm, 'static NTSTATUS create_view('),
        function(vm, 'static NTSTATUS get_vprot_flags('),
        function(vm, 'static inline int counted_mprotect('),
        '#define mprotect counted_mprotect\n', function(vm, 'static inline int mprotect_exec('), '#undef mprotect\n',
        function(vm, 'static int get_host_page_unix_prot( const void *addr, const char *start, const char *end, BYTE set, BYTE clear )\n'),
        function(vm, 'static int mprotect_range( void *base, size_t size, BYTE set, BYTE clear )\n'),
        function(vm, 'static BOOL set_vprot('), '#include "ps5_rex.h"\n',
        function(vm, 'static NTSTATUS set_protection('),
        function(vm, 'static NTSTATUS map_fixed_area('),
        function(vm, 'static unsigned int get_mapping_info('), mapping, unmap,
        function(vm, 'static unsigned int subpage_step_slot('),
        function(vm, 'NTSTATUS virtual_handle_fault('), function(vm, 'BOOL virtual_subpage_step_done('),
        function(vm, 'static NTSTATUS check_write_access('),
        function(vm, 'static void update_write_watches('), function(vm, 'static void reset_write_watches('),
        '#define rex_open server_open\n#define rex_close server_close\n',
        function(server, 'static int ps5_title_process('), function(server, 'static int ps5_children_on('),
        between(server, 'static unsigned int (*rex_open)', '/* A section in direct memory needs'),
        function(server, 'static int ps5_transient_section('),
        'static bool init_mapping(struct mapping *mapping, const struct mapping_init_data *data) {\n',
        between(server, '        if (data->ps5_rex)', '#endif'), '    abort();\n}\n',
        '#undef rex_open\n#undef rex_close\n',
        'static int server_info(struct request *req,struct request *reply) {\n',
        between(server, '    reply->size    = mapping->size;', '    if (mapping->flags & SEC_IMAGE)\n    {\n        struct unicode_str').replace('return;', 'return error;'),
        '    abort();\n}\n',
        'static int server_accept(struct request *req) {\n',
        between(server, '    /* Close/reuse between', '#endif'),
        '    return 0;\ndone: return error;\n}\n',
    ])


class TopSpin(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name).resolve()
        fork, wine = cls.work / 'fork', cls.work / 'wine'
        fork.mkdir()
        wine.mkdir()
        replay(fork, ROOT / '.local/fork', LOCK['revision'], [],
               [*(PATCHES.parent / 'upstream-patches' / p['file'] for p in LOCK['wine_ps5']['upstream_patches']),
                *fork_patches(182)])
        env = dict(OFFLINE, GIT_CEILING_DIRECTORIES=str(cls.work))
        subprocess.run(['git', 'apply', '--whitespace=error', next(PATCHES.glob('0183-*'))], cwd=fork, env=env, check=True)
        subprocess.run(['git', 'apply', '--whitespace=error', next(PATCHES.glob('0184-*'))], cwd=fork, env=env, check=True)
        for number in ('0185', '0186'):
            subprocess.run(['git', 'apply', '--whitespace=error', next(PATCHES.glob(number + '-*'))],
                           cwd=fork, env=env, check=True)
        series = sorted((fork / 'wine/patches').glob('*.patch'))
        if (hashlib.sha256(b''.join(p.read_bytes() for p in series[:-3])).hexdigest() !=
                LOCK['wine_ps5']['wine_series']['previous'][PREVIOUS]['sha256'] or [p.name[:4] for p in series[-3:]] != ['1321', '1322', '1323']):
            raise AssertionError('expected .46 plus Wine 1321 to 1323')
        stats = LOCK['wine_ps5']['wine_series']
        actual = {'patches': len(series), 'sha256': hashlib.sha256(b''.join(p.read_bytes() for p in series)).hexdigest()}
        expected = stats['previous'].get(VERSION, stats)
        if actual != {k: expected[k] for k in actual} or actual['patches'] != 323:
            raise AssertionError('wrong .47 Wine series')
        series = series[:-1]  # 1323 only touches wintrust
        paths = ['include', 'server', 'dlls/ntdll']
        replay(wine, ROOT / '.toolchain/runtime/src/wine', LOCK['build']['wine']['revision'], paths,
               ['--include=' + p + '/*' for p in paths] + series[:-1])
        subprocess.run(['git', 'apply', '--whitespace=error', series[-1]], cwd=wine, env=env, check=True)
        cls.glue = fork / 'wine/ps5'
        cls.unix = wine / 'dlls/ntdll/unix'
        cls.wine = wine
        (cls.work / 'patched.h').write_text(host_header(wine))

    def test_existing_small_sections(self):
        for suite, units in [('small_sections', []), ('wine_sections', [self.glue / 'pw_wine_sections.c'])]:
            with self.subTest(suite=suite):
                subprocess.run(['clang', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
                                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                'fork/tests/test_pw_' + suite + '.c', *units, '-o', suite],
                               cwd=self.work, check=True)
                subprocess.run([self.work / suite], cwd=self.work, check=True, timeout=10)

    def test_translation_units(self):
        script = self.work / 'fork/tools/build_wine_ps5.sh'
        subprocess.run(['bash', '-n', script], check=True)
        self.assertIn('pw_wineserver_rex', between(script.read_text(), 'wineserver_desc.c', 'wowprospero_desc.c'))
        sdk = list((ROOT / '.toolchain').glob('payload-sdk-*/ps5-payload-sdk/target/include'))
        if not sdk:
            self.skipTest('needs local payload SDK headers')
        # Syntax check whole TUs with the cached SDK and a minimal FreeBSD feature configuration.
        features = ('SYS_PARAM_H SYS_SYSCTL_H SYS_USER_H SYS_QUEUE_H PTHREAD_NP_H SYS_SOCKET_H SYS_UN_H '
                    'SYS_TIME_H SYS_STAT_H PWD_H UNISTD_H GETPAGESIZE GETUID GETPWUID SYS_MMAN_H POLL_H SETENV '
                    'SYS_POLL_H SYS_RESOURCE_H SYS_WAIT_H SYS_UIO_H STRUCT_MSGHDR_MSG_CONTROL MPROTECT SYS_THR_H')
        (self.work / 'config.h').write_text('#define __WINE_CONFIG_H\n' +
                                            ''.join(f'#define HAVE_{f} 1\n' for f in features.split()))
        flags = ['clang', '-fsyntax-only', '-target', 'x86_64-unknown-freebsd11', '-isystem', sdk[0], '-D__PROSPERO__']
        subprocess.run([*flags, '-I.', '-Iwine/include', '-Iwine/dlls/ntdll', '-I', self.glue / 'files',
                        '-I', self.glue / 'children', '-I', self.glue / 'memory', '-D__WINESRC__', '-DWINE_UNIX_LIB',
                        '-D_WIN64', '-Wno-ignored-attributes', '-Wno-format', self.unix / 'virtual.c',
                        self.unix / 'server.c', self.wine / 'server/mapping.c'], cwd=self.work, check=True)
        subprocess.run([*flags, '-std=c11', '-Wall', '-Wextra', '-Werror', self.glue / 'pw_wine_dmem_ps5.c'],
                       cwd=self.work, check=True)

    def test_arena(self):
        # Keep sanitizer shadow memory clear of the host reservation.
        subprocess.run(['clang', '-std=gnu11', '-O2', '-Wall', '-Werror', '-Wno-unused-variable',
                        '-fsanitize=undefined', '-fno-sanitize-recover=all', '-pthread', '-I.', '-I', self.unix,
                        '-I', self.wine / 'include', '-I', self.glue / 'children', '-I', self.glue / 'memory',
                        ROOT / 'tests/runtime47_ts4.c', *(self.glue / ('pw_wine_' + part + '.c')
                        for part in ('dmem_ps5', 'dmem', 'heap', 'sections')), '-o', 'arena'],
                       cwd=self.work, check=True)
        for scenario in ('scope', 'collision', 'reserve', 'commit', 'errors', 'rollback', 'exit'):
            with self.subTest(scenario=scenario):
                subprocess.run([self.work / 'arena', scenario], cwd=self.work, env={'PATH': OFFLINE['PATH']},
                               check=True, timeout=15)
