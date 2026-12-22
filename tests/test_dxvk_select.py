"""DXVK 3.1.1 for one game (src/dxvk_select.c, C37, capability dxvk3): the runtime's dxvk3/{x64,x86} DLLs into a thick or a thin
prefix and back, idempotent, never over a foreign DLL, a missing source writes nothing, and the way back under a runtime without
dxvk3 (rollback) through the marker. ASan/UBSan build. O10 (partly): a start that changes nothing writes nothing (the marker is
not rewritten with the same bytes); a stamp line of a 1.4.4 test build is ignored and dropped at a real rewrite."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
DLLS = ('d3d8', 'd3d9', 'd3d10core', 'd3d11', 'dxgi')
ARCH = {'x64': 'system32', 'x86': 'syswow64'}
ZERO = {'rc': 0, 'errno': 0, 'copied': 0, 'removed': 0, 'kept': 0, 'foreign': 0}
MARKER = 'drive_c/windows/.ps5pcgl-dxvk3'


class DxvkSelectTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.exe = Path(cls.tmp.name) / 'dxvk_select'
        # Interpose only in the selector translation unit, never in the app.
        instrumented = Path(cls.tmp.name) / 'instrumented.c'
        instrumented.write_text(r'''#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
static int tracked_open(const char *path,int flags,...) {
    int mode=0;
    if(flags&O_CREAT){va_list ap;va_start(ap,flags);mode=va_arg(ap,int);va_end(ap);}
    static int sources;
    if(strstr(path,"/dxvk3/") && ++sources>10 && getenv("COUNT_SOURCES")){errno=EIO;return -1;}
    return open(path,flags,mode);
}
static int tracked_sync(int fd) {
    struct stat s;
    static int dirs;
    const char *fault=getenv("FAIL_DIR_SYNC");
    if(fault && !fstat(fd,&s) && S_ISDIR(s.st_mode) && ++dirs==atoi(fault)){errno=EIO;return -1;}
    return fsync(fd);
}
#define open tracked_open
#define fsync tracked_sync
#include "dxvk_select.c"
''')
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'), str(ROOT / 'tests/dxvk_select_harness.c'),
                        str(instrumented), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.w = Path(tempfile.mkdtemp(dir=self.tmp.name))
        self.rt, self.tp = self.w / 'rt', self.w / 'template'
        for arch, folder in ARCH.items():
            for i, dll in enumerate(DLLS):
                three = self.rt / 'dxvk3' / arch / f'{dll}.dll'; three.parent.mkdir(parents=True, exist_ok=True)
                three.write_bytes(b'MZ three ' + dll.encode() + arch.encode() * (100 + i) + b'\0' * 70000)   # > one chunk
                tmpl = self.tp / 'drive_c/windows' / folder / f'{dll}.dll'; tmpl.parent.mkdir(parents=True, exist_ok=True)
                tmpl.write_bytes(b'MZ two ' + dll.encode() + arch.encode() * (50 + i))

    def prefix(self, thin):
        p = self.w / ('thin' if thin else 'thick')
        for folder in ARCH.values():
            (p / 'drive_c/windows' / folder).mkdir(parents=True, exist_ok=True)
            if not thin:
                for dll in DLLS:
                    (p / 'drive_c/windows' / folder / f'{dll}.dll').write_bytes((self.tp / 'drive_c/windows' / folder / f'{dll}.dll').read_bytes())
        return p

    def apply(self, prefix, thin, want, rt=None, **options):
        r = subprocess.run([str(self.exe), 'apply', str(rt or self.rt), str(self.tp), str(prefix), str(thin), str(want)],
                           capture_output=True, text=True, env={**ENV, **options}, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:]); return json.loads(r.stdout)

    def has(self, prefix, kind):
        """kind: 'three', 'two' or None (missing) for every one of the ten files"""
        for arch, folder in ARCH.items():
            for dll in DLLS:
                f = prefix / 'drive_c/windows' / folder / f'{dll}.dll'
                want = {'three': self.rt / 'dxvk3' / arch / f'{dll}.dll', 'two': self.tp / 'drive_c/windows' / folder / f'{dll}.dll'}.get(kind)
                if kind is None: self.assertFalse(f.exists(), f)
                else: self.assertEqual(f.read_bytes(), want.read_bytes(), f)
        self.assertFalse(list(prefix.rglob('*.ps5pcgl-new')))

    def beam_module(self):
        dll = self.rt / 'beamng-dxvk/x64/d3d11.dll'
        dll.parent.mkdir(parents=True, exist_ok=True)
        dll.write_bytes(b'MZ BeamNG test' * 8192)
        return dll

    def test_beam_only_x64_and_rollback(self):
        src = self.beam_module()
        for thin in (0, 1):
            p = self.prefix(thin)
            dst = p / 'drive_c/windows/system32/d3d11.dll'
            self.assertEqual(self.apply(p, thin, 154)['copied'], 1)
            self.assertEqual(dst.read_bytes(), src.read_bytes())
            self.assertEqual((p / MARKER).read_text().count('.dll '), 1)
            for arch,folder in ARCH.items():
                for name in DLLS:
                    rel = f'drive_c/windows/{folder}/{name}.dll'
                    if p / rel != dst:
                        if thin: self.assertFalse((p / rel).exists())
                        else: self.assertEqual((p / rel).read_bytes(), (self.tp / rel).read_bytes())
            self.assertEqual(self.apply(p, thin, 154)['kept'], 10)
            src.write_bytes(src.read_bytes()+b'2')
            self.assertEqual(self.apply(p, thin, 154)['copied'], 1)
            self.assertEqual(dst.read_bytes(), src.read_bytes())
            self.assertEqual(self.apply(p, thin, 3)['copied'], 10)
            self.has(p, 'three')
            self.assertEqual(self.apply(p, thin, 154)['rc'], 0)
            self.assertEqual(dst.read_bytes(), src.read_bytes())
            src.unlink()
            self.assertEqual(self.apply(p, thin, 154)['rc'], 0)
            self.has(p, None if thin else 'two')
            self.assertFalse((p / MARKER).exists())
            src = self.beam_module()

    def test_beam_ignores_foreign_and_absent(self):
        p = self.prefix(1)
        self.assertEqual(self.apply(p, 1, 154), ZERO)
        self.beam_module()
        dst = p / 'drive_c/windows/system32/d3d11.dll'
        dst.write_bytes(b'MZ user')
        self.assertEqual(self.apply(p, 1, 154)['foreign'], 1)
        self.assertEqual(dst.read_bytes(), b'MZ user')
        self.assertFalse((p / MARKER).exists())

    def test_thick_prefix_there_and_back(self):
        p = self.prefix(0)
        self.assertEqual(self.apply(p, 0, 3), {'rc': 0, 'errno': 0, 'copied': 10, 'removed': 0, 'kept': 0, 'foreign': 0})
        self.has(p, 'three'); self.assertTrue((p / 'drive_c/windows/.ps5pcgl-dxvk3').read_text().startswith('ps5pcgl-dxvk3/1\n'))
        self.assertEqual(self.apply(p, 0, 3)['kept'], 10)           # idempotent: nothing written again
        self.assertEqual(self.apply(p, 0, 0), {'rc': 0, 'errno': 0, 'copied': 10, 'removed': 0, 'kept': 0, 'foreign': 0})
        self.has(p, 'two'); self.assertFalse((p / 'drive_c/windows/.ps5pcgl-dxvk3').exists())
        self.assertEqual(self.apply(p, 0, 0), ZERO)                 # no marker: nothing read, nothing written

    def test_thin_prefix_copies_and_removes(self):
        p = self.prefix(1)
        self.assertEqual(self.apply(p, 1, 3)['copied'], 10); self.has(p, 'three')
        r = self.apply(p, 1, 0); self.assertEqual((r['rc'], r['removed']), (0, 10)); self.has(p, None)
        self.assertEqual(self.apply(p, 1, 0), ZERO)                  # the base layer serves the template's

    def test_a_foreign_dll_stops_everything(self):
        p = self.prefix(0); (p / 'drive_c/windows/syswow64/d3d9.dll').write_bytes(b'MZ reshade')
        r = self.apply(p, 0, 3); self.assertEqual((r['rc'], r['foreign'], r['copied']), (1, 1, 0))
        self.assertEqual((p / 'drive_c/windows/syswow64/d3d9.dll').read_bytes(), b'MZ reshade')
        self.assertEqual((p / 'drive_c/windows/system32/d3d11.dll').read_bytes(), (self.tp / 'drive_c/windows/system32/d3d11.dll').read_bytes())

    def test_a_missing_source_writes_nothing(self):
        p = self.prefix(0); (self.rt / 'dxvk3/x86/dxgi.dll').unlink()
        r = self.apply(p, 0, 3); self.assertEqual((r['rc'], r['errno'], r['copied']), (-1, 2, 0)); self.has(p, 'two')

    def test_rollback_runtime_without_dxvk3_goes_back_by_the_marker(self):
        for thin in (0, 1):
            with self.subTest(thin=thin):
                p = self.prefix(thin); self.assertEqual(self.apply(p, thin, 3)['rc'], 0)
                old = self.w / f'old{thin}'; old.mkdir()                 # a runtime folder without dxvk3/
                r = self.apply(p, thin, 0, rt=old); self.assertEqual(r['rc'], 0)
                self.has(p, None if thin else 'two'); self.assertFalse((p / 'drive_c/windows/.ps5pcgl-dxvk3').exists())
                self.assertEqual(self.apply(p, thin, 3, rt=old)['rc'], -1)   # DXVK 3 cannot be chosen there

    def test_default_without_marker_leaves_every_prefix_alone(self):
        # the default for a game that never asked for DXVK 3: a thick prefix missing a DLL, or holding a foreign one, is not touched
        p = self.prefix(0); (p / 'drive_c/windows/system32/d3d11.dll').unlink()
        (p / 'drive_c/windows/syswow64/d3d9.dll').write_bytes(b'MZ reshade')
        self.assertEqual(self.apply(p, 0, 0), ZERO)
        self.assertFalse((p / 'drive_c/windows/system32/d3d11.dll').exists())
        self.assertEqual((p / 'drive_c/windows/syswow64/d3d9.dll').read_bytes(), b'MZ reshade')
        old = self.w / 'old'; old.mkdir()                                 # also under a runtime without dxvk3
        self.assertEqual(self.apply(p, 0, 0, rt=old), ZERO)
        q = self.prefix(1); self.assertEqual(self.apply(q, 1, 0), ZERO); self.assertFalse((q / MARKER).exists())

    def rebuild(self):
        """the runtime's dxvk3 is replaced by another build (a runtime update): new bytes and new sizes"""
        for arch in ARCH:
            for dll in DLLS:
                f = self.rt / 'dxvk3' / arch / f'{dll}.dll'; f.write_bytes(f.read_bytes() + b'build 2')

    def test_an_update_to_another_dxvk3_build_replaces_our_copies(self):
        for thin in (0, 1):
            with self.subTest(thin=thin):
                self.setUp(); p = self.prefix(thin); self.assertEqual(self.apply(p, thin, 3)['copied'], 10)
                self.rebuild()
                self.assertEqual(self.apply(p, thin, 3), {'rc': 0, 'errno': 0, 'copied': 10, 'removed': 0, 'kept': 0, 'foreign': 0})
                self.has(p, 'three')
                text = (p / MARKER).read_text().splitlines(); self.assertEqual(len(text), 11)   # header + the new build only
                self.rebuild()                                               # and back to the default from an older copy
                r = self.apply(p, thin, 0); self.assertEqual((r['rc'], r['foreign']), (0, 0))
                self.has(p, None if thin else 'two'); self.assertFalse((p / MARKER).exists())

    def test_the_marker_comes_before_the_copies(self):
        # a start that stops halfway (here: syswow64 cannot be written) leaves copies that are ours by the marker
        p = self.prefix(1); wow = p / 'drive_c/windows/syswow64'; wow.chmod(0o555)
        try:
            r = self.apply(p, 1, 3); self.assertEqual((r['rc'], r['errno'], r['copied']), (-1, 13, 5))
        finally:
            wow.chmod(0o755)
        self.assertTrue((p / MARKER).exists())
        self.rebuild()                                                       # even after the runtime's build changed
        r = self.apply(p, 1, 0); self.assertEqual((r['rc'], r['removed'], r['foreign']), (0, 5, 0)); self.has(p, None)

    def test_same_size_is_not_ours(self):
        # under a runtime without dxvk3 a file is ours only by size and digest: a foreign file of the same size stays
        p = self.prefix(1); self.assertEqual(self.apply(p, 1, 3)['rc'], 0)
        f = p / 'drive_c/windows/system32/d3d11.dll'; f.write_bytes(bytes(len(f.read_bytes())))
        old = self.w / 'old'; old.mkdir()
        r = self.apply(p, 1, 0, rt=old); self.assertEqual((r['rc'], r['foreign'], r['removed']), (1, 1, 0))
        self.assertEqual(f.read_bytes(), bytes(f.stat().st_size)); self.assertTrue((p / MARKER).exists())

    def test_a_bad_marker_is_read_safely(self):
        p = self.prefix(1); self.assertEqual(self.apply(p, 1, 3)['rc'], 0)
        for text in ('ps5pcgl-dxvk3/1\n' + 'x64/d3d11.dll 99999999999999999999 zz\n' * 200, 'garbage', '', 'ps5pcgl-dxvk3/1\nx64/d3d11.dll 5'):
            with self.subTest(text=text[:20]):
                (p / MARKER).write_text(text)
                r = self.apply(p, 1, 3); self.assertEqual((r['rc'], r['foreign']), (0, 0))   # the runtime's files are still known
                self.assertEqual(len((p / MARKER).read_text().splitlines()), 11)
        r = self.apply(p, 1, 0); self.assertEqual((r['rc'], r['removed']), (0, 10)); self.has(p, None)

    def marker_state(self, prefix):
        st = (prefix / MARKER).stat(); return st.st_ino, st.st_mtime_ns, (prefix / MARKER).read_bytes()

    def test_an_unchanged_prefix_writes_nothing(self):
        for thin in (0, 1):
            with self.subTest(thin=thin):
                self.setUp(); p = self.prefix(thin); self.assertEqual(self.apply(p, thin, 3)['copied'], 10)
                before = self.marker_state(p); files = {f: f.stat().st_mtime_ns for f in p.rglob('*.dll')}
                time.sleep(0.02)
                for _ in range(2):
                    self.assertEqual(self.apply(p, thin, 3), {**ZERO, 'kept': 10})
                    self.assertEqual(self.marker_state(p), before)              # same inode and mtime: not rewritten
                    self.assertEqual({f: f.stat().st_mtime_ns for f in p.rglob('*.dll')}, files)
                    self.assertFalse(list(p.rglob('*.new')))

    def test_unchanged_sources_are_opened_once_each_and_same_size_change_is_detected(self):
        p = self.prefix(1)
        self.assertEqual(self.apply(p, 1, 3)['copied'], 10)
        self.assertEqual(self.apply(p, 1, 3, COUNT_SOURCES='1'), {**ZERO, 'kept': 10})
        dll = p / 'drive_c/windows/syswow64/d3d11.dll'
        original = dll.stat()
        data = dll.read_bytes()[:-1] + b'x'
        dll.write_bytes(data)
        os.utime(dll, ns=(original.st_atime_ns, original.st_mtime_ns))
        self.assertEqual(self.apply(p, 1, 3)['foreign'], 1)
        self.assertEqual(dll.read_bytes(), data)

    def test_first_install_and_repair_sync_dll_directories_even_when_marker_is_final(self):
        p = self.prefix(1)
        first = self.apply(p, 1, 3, FAIL_DIR_SYNC='4')
        self.assertEqual((first['rc'], first['copied']), (-1, 10))
        self.has(p, 'three')
        (p / 'drive_c/windows/system32/d3d9.dll').unlink()
        repair = self.apply(p, 1, 3, FAIL_DIR_SYNC='2')
        self.assertEqual((repair['rc'], repair['copied']), (-1, 1))
        self.assertEqual(self.apply(p, 1, 3, FAIL_DIR_SYNC='1'), {**ZERO, 'kept': 10})

    def test_directory_sync_error_retries_before_forgetting_previous_build(self):
        p = self.prefix(1)
        self.assertEqual(self.apply(p, 1, 3)['copied'], 10)
        previous = (p / MARKER).read_text().splitlines()[1:]
        self.rebuild()
        failed = self.apply(p, 1, 3, FAIL_DIR_SYNC='4')
        self.assertEqual((failed['rc'], failed['copied']), (-1, 10))
        for line in previous:
            self.assertIn(line, (p / MARKER).read_text())
        self.assertEqual(self.apply(p, 1, 3, FAIL_DIR_SYNC='1')['rc'], -1)
        self.assertEqual(self.apply(p, 1, 3), {**ZERO, 'kept': 10})
        self.assertEqual(len((p / MARKER).read_text().splitlines()), 11)

    def test_one_missing_copy_keeps_the_marker(self):
        p = self.prefix(1); self.assertEqual(self.apply(p, 1, 3)['copied'], 10); before = self.marker_state(p)
        (p / 'drive_c/windows/system32/d3d9.dll').unlink(); time.sleep(0.02)
        self.assertEqual(self.apply(p, 1, 3)['copied'], 1); self.has(p, 'three'); self.assertEqual(self.marker_state(p), before)

    def test_an_older_digest_is_still_dropped_when_everything_is_current(self):
        # a start that stopped after its copies leaves the older build's digest: the next start drops it (as before)
        p = self.prefix(1); self.assertEqual(self.apply(p, 1, 3)['copied'], 10); clean = (p / MARKER).read_text()
        with open(p / MARKER, 'a') as h: h.write('x64/d3d11.dll 1234 00000000deadbeef\n')
        self.assertEqual(self.apply(p, 1, 3), {**ZERO, 'kept': 10}); self.assertEqual((p / MARKER).read_text(), clean)

    def test_a_stamp_line_of_a_test_build_is_ignored_and_dropped(self):
        p = self.prefix(1); self.assertEqual(self.apply(p, 1, 3)['copied'], 10); clean = (p / MARKER).read_text()
        (p / MARKER).write_text(clean + 'stamp 0123456789abcdef\n')
        self.assertEqual(self.apply(p, 1, 3), {**ZERO, 'kept': 10}); self.assertEqual((p / MARKER).read_text(), clean)
        before = self.marker_state(p); time.sleep(0.02); self.apply(p, 1, 3); self.assertEqual(self.marker_state(p), before)
        r = self.apply(p, 1, 0); self.assertEqual((r['rc'], r['removed']), (0, 10)); self.has(p, None)

    def test_a_failed_marker_rewrite_keeps_nothing(self):
        # as before: every file current, the marker must change (an older digest) but cannot be written -> -1 and kept 0
        p = self.prefix(1); self.assertEqual(self.apply(p, 1, 3)['copied'], 10)
        with open(p / MARKER, 'a') as h: h.write('x64/d3d11.dll 1234 00000000deadbeef\n')
        win = p / 'drive_c/windows'; win.chmod(0o555)
        try:
            r = self.apply(p, 1, 3); self.assertEqual((r['rc'], r['errno'], r['kept'], r['copied']), (-1, 13, 0, 0))
        finally:
            win.chmod(0o755)

    def test_an_identical_marker_still_removes_a_stranded_temporary_file(self):
        p = self.prefix(1); self.assertEqual(self.apply(p, 1, 3)['copied'], 10); before = self.marker_state(p)
        stranded = p / (MARKER + '.new'); stranded.write_text('half')
        self.assertEqual(self.apply(p, 1, 3), {**ZERO, 'kept': 10})
        self.assertFalse(stranded.exists()); self.assertEqual(self.marker_state(p), before)

    def test_bad_arguments(self):
        self.assertEqual(self.apply(self.prefix(0), 0, 2)['errno'], 22)


if __name__ == '__main__':
    unittest.main()
