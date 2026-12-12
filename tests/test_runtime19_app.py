"""Runtime .19 app side (docs/RUNTIME_INTEGRATION_19.md): the M2 session state file of the runtime title
(src/session_state.c, format ps5pcgl-session-state/1 of fork 0054) and the M1 redistributable pool (src/redist_pool.c)."""
import errno
import json
import os
from pathlib import Path
import stat
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
GOOD = ('format=ps5pcgl-session-state/1\nsession=6f1c2a9e-0000-4000-8000-000000000001\nstate=ended\nreason=memory_direct\n'
        'warning=memory_resident\nend=close-timeout\nmodel=pro\nresident_peak_mib=900\ndirect_free_min_mib=120\nflexible_free_min_mib=-\n'
        'warnings=2\nsuspensions=1\nlongest_frame_gap_s=3\nframes=12345\nuptime_s=1800\n')


def pe(machine, size=4096):
    b = bytearray(size)
    b[0:2] = b'MZ'
    struct.pack_into('<I', b, 0x3c, 0x80)
    b[0x80:0x84] = b'PE\0\0'
    struct.pack_into('<H', b, 0x84, machine)
    return bytes(b)


class Runtime19AppTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / 'runtime19_app'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'), str(ROOT / 'tests/runtime19_app_harness.c'),
                        str(ROOT / 'src/session_state.c'), str(ROOT / 'src/session_reason.c'), str(ROOT / 'src/redist_pool.c'),
                        str(ROOT / 'src/memory_budget.c'), str(ROOT / 'src/app_paths.c'), str(ROOT / 'src/runtime_prospero.c'),
                        '-DAPP_PATHS_TEST', '-o', str(cls.bin)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))

    def h(self, *args):
        out = subprocess.run([str(self.bin), *map(str, args)], capture_output=True, env=ENV, timeout=60)
        self.assertEqual(out.returncode, 0, out.stderr.decode(errors='replace'))
        return json.loads(out.stdout)

    def state(self, text):
        p = self.work / 'x.state'
        p.write_bytes(text if isinstance(text, bytes) else text.encode())
        return self.h('state', p)

    def test_state_file_is_parsed_in_the_titles_order(self):
        r = self.state(GOOD)
        self.assertEqual((r['rc'], r['state'], r['reason'], r['warning'], r['end'], r['model']), (0, 3, 2, 1, 2, 2))
        self.assertEqual((r['resident'], r['direct'], r['flexible'], r['warnings'], r['suspensions'], r['gap'], r['frames'], r['uptime']),
                         (900, 120, -1, 2, 1, 3, 12345, 1800))
        self.assertEqual((r['guard'], r['seconds'], r['diag']), (1, 0, 22))           # SESSION_GUARD_MEMORY; 2 + 10 x 2
        r = self.state(GOOD.replace('reason=memory_direct', 'reason=no_frame').replace('longest_frame_gap_s=3', 'longest_frame_gap_s=181'))
        self.assertEqual((r['guard'], r['seconds'], r['diag']), (2, 181, 24))
        r = self.state(GOOD.replace('reason=memory_direct', 'reason=none').replace('warnings=2', 'warnings=40'))
        self.assertEqual((r['guard'], r['diag']), (0, 90))                                # warnings capped at 9 in the code
        r = self.state(GOOD.replace('state=ended', 'state=running'))                      # ended without a word: no guard close
        self.assertEqual((r['state'], r['guard'], r['diag']), (1, 0, 122))
        self.assertEqual(self.state(GOOD.replace('\n', '\r\n'))['rc'], 0)                 # CRLF tolerated
        self.assertEqual(self.state(GOOD.replace('session=6f1c2a9e-0000-4000-8000-000000000001', 'session=-'))['rc'], 0)

    def test_damaged_or_foreign_state_files_are_refused_whole(self):
        lines = GOOD.splitlines(keepends=True)
        cases = {
            'format': GOOD.replace('ps5pcgl-session-state/1', 'ps5pcgl-session-state/2'),
            'order': ''.join([lines[0], lines[2], lines[1]] + lines[3:]),
            'repeat': ''.join(lines[:3] + [lines[2]] + lines[3:]),
            'missing': ''.join(lines[:-1]),
            'extra': GOOD + 'more=1\n',
            'reason': GOOD.replace('reason=memory_direct', 'reason=memory_page_tables'),
            'warning_no_frame': GOOD.replace('warning=memory_resident', 'warning=no_frame'),
            'number': GOOD.replace('frames=12345', 'frames=12a'),
            'dash_count': GOOD.replace('warnings=2', 'warnings=-'),
            'overflow': GOOD.replace('frames=12345', 'frames=4294967295'),
            'control': GOOD.replace('session=6f1c', 'session=6f\x01c'),
            'no_equals': GOOD.replace('model=pro', 'model pro'),
            'empty': '',
        }
        for name, text in cases.items():
            with self.subTest(case=name):
                r = self.state(text)
                self.assertEqual((r['rc'], r['errno'], r['guard']), (-1, errno.EINVAL, 0))
        r = self.state(GOOD + '\n' * (641 - len(GOOD)))
        self.assertEqual((r['rc'], r['errno']), (-1, errno.EFBIG))
        self.assertEqual(self.h('state', self.work / 'none.state')['rc'], 1)
        os.symlink(self.work / 'x.state', self.work / 'link.state')
        self.assertEqual(self.h('state', self.work / 'link.state')['rc'], -1)             # a link is never followed
        (self.work / 'dir.state').mkdir()
        self.assertEqual(self.h('state', self.work / 'dir.state'), {**self.h('state', self.work / 'dir.state'), 'rc': -1})

    def test_guard_close_becomes_the_reserved_session_reason(self):
        self.assertEqual(self.h('guard', 1, 0), {'code': 13, 'seconds': 0})
        self.assertEqual(self.h('guard', 2, 181), {'code': 14, 'seconds': 181})
        self.assertEqual(self.h('guard', 0, 5)['code'], 8)                                # no guard: the outcome's reason stays

    def test_pool_takes_dlls_by_machine_lower_case_first_one_wins(self):
        pool = self.work / 'redist/windows'
        src = self.work / 'MFC80U.DLL'; src.write_bytes(pe(0x14c))
        self.assertEqual(self.h('machine', src)['machine'], 32)
        self.assertEqual(self.h('add', pool, src, 'MFC80U.DLL'), {'rc': 0, 'errno': 0})
        f = pool / 'syswow64/mfc80u.dll'
        self.assertEqual(f.read_bytes(), src.read_bytes())
        self.assertEqual(stat.S_IMODE(f.stat().st_mode), 0o666)
        for d in (pool, pool / 'syswow64'):
            self.assertEqual(stat.S_IMODE(d.stat().st_mode), 0o777)
        self.assertEqual(self.h('has', pool, 32, 'Mfc80u.dll')['has'], 1)
        self.assertEqual(self.h('has', pool, 64, 'mfc80u.dll')['has'], 0)
        other = self.work / 'other.dll'; other.write_bytes(pe(0x14c, 8192))
        self.assertEqual(self.h('add', pool, other, 'mfc80u.dll')['rc'], 1)               # an existing file stays
        self.assertEqual(f.read_bytes(), src.read_bytes())
        x64 = self.work / 'physxdevice.dll'; x64.write_bytes(pe(0x8664))
        self.assertEqual(self.h('add', pool, x64, 'PhysXDevice.dll')['rc'], 0)
        self.assertTrue((pool / 'system32/physxdevice.dll').is_file())
        builtin = self.work / 'i386-windows'; builtin.mkdir(); (builtin / 'msvcr80.dll').write_bytes(b'x')
        crt = self.work / 'MSVCR80.dll'; crt.write_bytes(pe(0x14c))
        self.assertEqual(self.h('add', pool, crt, 'MSVCR80.dll', builtin)['rc'], 2)      # Wine has its own
        self.assertFalse((pool / 'syswow64/msvcr80.dll').exists())
        self.assertEqual([p.name for p in (pool / 'syswow64').iterdir()], ['mfc80u.dll'])  # no temporary file left

    def test_pool_refuses_what_is_not_a_plain_pe_dll(self):
        pool = self.work / 'redist/windows'
        good = self.work / 'a.dll'; good.write_bytes(pe(0x14c))
        arm = self.work / 'arm.dll'; arm.write_bytes(pe(0xaa64))
        text = self.work / 'readme.dll'; text.write_bytes(b'hello' * 1000)
        for name in ('../evil.dll', 'a b.dll', 'a.exe', '.dll', 'x' * 64 + '.dll', ''):
            with self.subTest(name=name):
                self.assertEqual(self.h('add', pool, good, name), {'rc': -1, 'errno': errno.EINVAL})
        self.assertEqual(self.h('add', pool, arm, 'arm.dll'), {'rc': -1, 'errno': errno.EINVAL})
        self.assertEqual(self.h('add', pool, text, 'readme.dll'), {'rc': -1, 'errno': errno.EINVAL})
        self.assertEqual(self.h('add', 'relative/pool', good, 'a.dll'), {'rc': -1, 'errno': errno.EINVAL})
        os.symlink(good, self.work / 'link.dll')
        self.assertEqual(self.h('add', pool, self.work / 'link.dll', 'link.dll')['rc'], -1)
        big = self.work / 'big.dll'; big.write_bytes(pe(0x14c, (64 << 20) + 1))
        self.assertEqual(self.h('add', pool, big, 'big.dll'), {'rc': -1, 'errno': errno.EFBIG})
        self.assertFalse((pool / 'syswow64').exists())


if __name__ == '__main__':
    unittest.main()
