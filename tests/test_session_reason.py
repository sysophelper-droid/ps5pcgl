"""Reason of a finished game session from the runtime log (src/session_reason.c, docs/SESSION_REASON.md; night plan 2026-11-15 P1).

Fixture logs are made up in the shape of real prospero-win session logs ("REC seq=N t=T PW_WINE64 ..." / "REC ... WINE <stderr>")."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
OUT = dict(unknown=0, clean=1, crash=2, no_frame=3, close_timeout=4, start_failed=5, no_log=6)
CODE = dict(none=0, missing_dll=1, missing_mfc=2, wrong_arch=3, installer=4, opengl=5, crash_at=6, crash=7, no_frame=8,
            start_failed=9, close_timeout=10, no_log=11, unknown=12, guard_memory=13, guard_no_frame=14,
            sud_refused=15)
GAME = r'Z:\\data\\ps5pcgamelauncher\\games\\steam-220'


def head(profile='steam-220', time=1700000010):
    return f'PW_REPORT/1 build=644e32e profile={profile} cycle=0 pid=77 time={time}\n'


def rec(n, text):
    return f'REC seq={n} t=12.000000001 {text}\n'


def wine(n, text):
    return rec(n, 'WINE ' + text)


COMMON = (head() + rec(1, 'PW_WINE64 args argc=4 mode=game profile=steam-220 cycle=0 refused=0') +
          wine(2, '0024:err:wgl:internal_context_create Failed to create internal thread context') +
          wine(3, '0024:trace:loaddll:build_module Loaded L"C:\\\\windows\\\\system32\\\\kernelbase.dll" at 7B000000: builtin') +
          wine(4, f'0024:trace:loaddll:build_module Loaded L"{GAME}\\\\Game.exe" at 00400000: native'))
LOGS = {
    'mfc': COMMON + wine(5, f'0024:err:module:import_dll Library MFC80.DLL (which is needed by L"{GAME}\\\\GameSub.exe") not found') +
           wine(6, f'0024:err:module:import_dll Library MSVCR80.dll (which is needed by L"{GAME}\\\\GameSub.exe") not found') +
           wine(7, '0024:err:module:LdrInitializeThunk Importing dlls for L"GameSub.exe" failed, status c0000135') +
           rec(8, 'PW_WINE64 exit sink_calls=1') + rec(9, 'PW_WINE64 session_end reason=wine-exit'),
    'mfc140': COMMON + wine(5, '0024:err:module:import_dll Library mfc140u.dll (which is needed by L"x.exe") not found'),
    'physx': COMMON +
             wine(5, f'0024:err:module:import_dll Library physxcudart_20.dll (which is needed by L"{GAME}\\\\Binaries\\\\PhysXCore.dll") not found') +
             wine(6, 'wine: Unhandled page fault on read access to 00000000 at address 01838837 (thread 0024), starting debugger...'),
    'arch': COMMON + wine(5, f'0024:err:module:import_dll Loading library steam_api64.dll (which is needed by L"{GAME}\\\\Game.exe") failed (error c000007b).'),
    'bad_exe': head() + wine(1, f'wine: Bad EXE format for {GAME}\\\\bin64\\\\Game64.exe.'),
    'installer': COMMON +
                 wine(5, '0024:trace:process:CreateProcessInternalW app (null) cmdline L"winedbg --auto 32 28"') +
                 wine(6, '0024:trace:process:CreateProcessInternalW app (null) cmdline L"\\"' + GAME + '\\\\_CommonRedist\\\\vcredist\\\\2012\\\\vcredist_x86.exe\\" /q"') +
                 rec(7, 'PW_WINE64 exit sink_calls=1') + rec(8, 'PW_WINE64 session_end reason=wine-exit'),
    'installer_app': COMMON + wine(5, '0024:trace:process:CreateProcessInternalW app L"' + GAME + '\\\\Redist\\\\DXSETUP.exe" cmdline L"DXSETUP.exe /silent"'),
    'crash_reporter': COMMON + wine(5, '0024:trace:process:CreateProcessInternalW app L"./Tools/bin/x64/crashpad_handler.exe" cmdline L"./Tools/bin/x64/crashpad_handler.exe --no-rate-limit"') +
                      wine(6, '0024:trace:process:CreateProcessInternalW app (null) cmdline L"wmic cpu get processorid"'),
    'uninstaller': COMMON + wine(5, '0024:trace:process:CreateProcessInternalW app (null) cmdline L"unins000.exe /SILENT"'),
    'opengl': COMMON + rec(5, 'PW_WINE64 zink provider=ok copied=0 architecture=pe32') +
              wine(6, '0024:trace:loaddll:build_module Loaded L"C:\\\\windows\\\\system32\\\\opengl32.dll" at 7A800000: builtin') +
              wine(7, '0024:err:wgl:wglCreateContextAttribsARB Failed to create a context') +
              rec(8, 'PW_WINE64 exit sink_calls=1') + rec(9, 'PW_WINE64 session_end reason=wine-exit'),
    'opengl_game_text': COMMON + wine(5, '0024:trace:loaddll:build_module Loaded L"C:\\\\windows\\\\system32\\\\opengl32.dll" at 7A800000: builtin') +
                        wine(6, 'Could not initialize OpenGL 3.3 context'),
    'zink_missing': COMMON + rec(5, 'PW_WINE64 zink provider=missing copied=0 architecture=pe32'),
    'opengl_ok': COMMON + wine(5, '0024:trace:loaddll:build_module Loaded L"C:\\\\windows\\\\system32\\\\opengl32.dll" at 7A800000: builtin') +
                 wine(6, '0024:fixme:d3d:wined3d_guess_card No card selector available (using GL_RENDERER "zink Vulkan 1.4(PS5 (MESA_RADV))").'),
    'crash_at': COMMON +
                wine(5, '0024:trace:loaddll:build_module Loaded L"C:\\\\windows\\\\system32\\\\xaudio2_7.dll" at 6A000000: builtin') +
                wine(6, f'0024:trace:loaddll:build_module Loaded L"{GAME}\\\\Plugins\\\\GameAssembly.dll" at 70000000: native') +
                rec(7, 'PW_WINE64 loading done by=frame spinner_steps=3') +
                rec(8, 'PW_WINE64 alive tick=5 sink_calls=10 frames_put=300 shown=299 x=1') +
                wine(9, 'wine: Unhandled page fault on read access to FFFFFFFF at address 6A00F20D (thread 0024), starting debugger...') +
                wine(10, '0024:trace:loaddll:build_module Loaded L"C:\\\\windows\\\\system32\\\\late.dll" at 6A00F000: builtin'),
    'crash_exception64': COMMON +
                         wine(5, f'0024:trace:loaddll:build_module Loaded L"{GAME}\\\\Game64.exe" at 0000000140000000: native') +
                         wine(6, 'wine: Unhandled exception 0xc0000005 in thread 24 at address 00000001400123AB (thread 0024), starting debugger...'),
    'crash_far': COMMON + wine(5, 'wine: Unhandled page fault on read access to 00000000 at address 9FFF0000 (thread 0024), starting debugger...'),
    'fault_signal': COMMON + rec(5, 'PW_WINE64 fault signal=0x000000000000000b addr=0x0 rip=0x7B000123'),
    'crash_mfc_after_frame': COMMON + rec(5, 'PW_WINE64 loading done by=frame spinner_steps=3') +
                             wine(6, '0024:err:module:import_dll Library mfc90u.dll (which is needed by L"plugin.dll") not found') +
                             wine(7, 'wine: Unhandled page fault on read access to 00000000 at address 00401000 (thread 0024), starting debugger...'),
    'plain': COMMON + rec(5, 'PW_WINE64 exit sink_calls=1'),
    'hostile_names': COMMON + wine(5, '0024:err:module:import_dll Library ev"il\x01\x7fname<x>.dll (which is needed by L"a") not found'),
}


class SessionReasonTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / 'reason'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-DAPP_PATHS_TEST', '-I', str(ROOT / 'src'), str(ROOT / 'tests/session_reason_harness.c'),
                        str(ROOT / 'src/session_reason.c'), str(ROOT / 'src/runtime_prospero.c'), str(ROOT / 'src/app_paths.c'),
                        str(ROOT / 'src/memory_budget.c'), '-o', str(cls.bin)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))

    def tearDown(self):
        shutil.rmtree(self.work, ignore_errors=True)

    def h(self, *args):
        out = subprocess.run([str(self.bin), *map(str, args)], capture_output=True, env=ENV, timeout=60)
        self.assertEqual(out.returncode, 0, out.stderr.decode(errors='replace'))
        return json.loads(out.stdout)

    def classify(self, name, outcome='crash', content=0, *guard):
        path = self.work / f'{name}.log'
        path.write_bytes(LOGS[name].encode('latin-1') if isinstance(LOGS[name], str) else LOGS[name])
        r = self.h('classify', path, OUT[outcome], content, *guard)
        self.assertEqual(r['rc'], 0)
        self.assertEqual(r['managed_end'], 0)
        return r

    def test_missing_mfc_names_the_visual_cpp_release(self):
        r = self.classify('mfc', 'no_frame')
        self.assertEqual((r['code'], r['token'], r['name'], r['vc'], r['vc_label']), (CODE['missing_mfc'], 'missing-mfc', 'MFC80.DLL', 2005, '2005'))
        r = self.classify('mfc140', 'start_failed')
        self.assertEqual((r['code'], r['name'], r['vc'], r['vc_label']), (CODE['missing_mfc'], 'mfc140u.dll', 2015, '2015\u20132022'))

    def test_mfc_year_table(self):
        out = subprocess.run([str(self.bin), 'mfc', 'mfc42.dll', 'MFC42U.DLL', 'mfc70u.dll', 'mfc71.dll', 'mfc80u.dll', 'mfc90.dll', 'mfc100u.dll',
                              'mfc110.dll', 'mfc120u.dll', 'mfc140.dll', 'mfcm140u.dll', 'mfc140enu.dll', 'mfc140ud.dll', 'mfc.dll', 'mfc99.dll',
                              'mfcx80.dll', 'msvcr80.dll', 'mfc80u.exe', 'mfc80-1.dll'], capture_output=True, text=True, check=True)
        self.assertEqual(out.stdout.split(), ['1998', '1998', '2002', '2003', '2005', '2008', '2010', '2012', '2013', '2015', '2015', '2015', '2015',
                                              '0', '0', '0', '0', '0', '0'])

    def test_missing_dll_takes_the_first_not_found_library(self):
        r = self.classify('physx', 'crash')
        self.assertEqual((r['code'], r['name'], r['vc']), (CODE['missing_dll'], 'physxcudart_20.dll', 0))

    def test_wrong_architecture(self):
        r = self.classify('arch', 'no_frame')
        self.assertEqual((r['code'], r['token'], r['name']), (CODE['wrong_arch'], 'wrong-arch', 'steam_api64.dll'))
        r = self.classify('bad_exe', 'start_failed')
        self.assertEqual((r['code'], r['name']), (CODE['wrong_arch'], 'Game64.exe'))

    def test_installer_attempt(self):
        r = self.classify('installer', 'no_frame')
        self.assertEqual((r['code'], r['token'], r['name']), (CODE['installer'], 'installer', 'vcredist_x86.exe'))
        r = self.classify('installer_app', 'no_frame')
        self.assertEqual((r['code'], r['name']), (CODE['installer'], 'DXSETUP.exe'))

    def test_helpers_and_uninstallers_are_not_installers(self):
        self.assertEqual(self.classify('crash_reporter', 'no_frame')['code'], CODE['no_frame'])
        self.assertEqual(self.classify('uninstaller', 'no_frame')['code'], CODE['no_frame'])

    def test_opengl_did_not_start(self):
        for name in ('opengl', 'opengl_game_text', 'zink_missing'):
            r = self.classify(name, 'no_frame')
            self.assertEqual((r['code'], r['token'], r['name']), (CODE['opengl'], 'opengl', ''), name)

    def test_opengl_needs_a_failure_and_no_frame(self):
        # The internal_context_create error is in every session; a GL_RENDERER fixme is no failure.
        self.assertEqual(self.classify('opengl_ok', 'no_frame')['code'], CODE['no_frame'])
        self.assertEqual(self.classify('opengl', 'crash', 1)['code'], CODE['crash'])

    def test_crash_site_module_and_offset(self):
        r = self.classify('crash_at', 'crash', 1)
        # xaudio2_7 at 0x6A000000 holds 0x6A00F20D; a module loaded after the crash line never counts.
        self.assertEqual((r['code'], r['token'], r['name'], r['offset']), (CODE['crash_at'], 'crash-at', 'xaudio2_7.dll', 0xF20D))
        r = self.classify('crash_exception64', 'crash', 0)
        self.assertEqual((r['code'], r['name'], r['offset']), (CODE['crash_at'], 'Game64.exe', 0x123AB))
        r = self.classify('fault_signal', 'crash', 0)
        self.assertEqual((r['code'], r['name'], r['offset']), (CODE['crash_at'], 'kernelbase.dll', 0x123))

    def test_crash_far_from_every_module_is_a_plain_crash(self):
        r = self.classify('crash_far', 'crash')
        self.assertEqual((r['code'], r['name'], r['offset']), (CODE['crash'], '', 0))

    def test_after_a_frame_the_crash_site_wins_over_a_plugin_dll(self):
        r = self.classify('crash_mfc_after_frame', 'crash', 1)
        self.assertEqual((r['code'], r['name'], r['offset']), (CODE['crash_at'], 'Game.exe', 0x1000))
        r = self.classify('crash_mfc_after_frame', 'crash', 0)
        self.assertEqual((r['code'], r['name'], r['vc']), (CODE['missing_mfc'], 'mfc90u.dll', 2008))

    def test_clean_session_has_no_reason(self):
        for name in ('mfc', 'crash_at', 'installer'):
            r = self.classify(name, 'clean', 1)
            self.assertEqual((r['code'], r['name'], r['outcome']), (CODE['none'], '', OUT['clean']), name)

    def test_plain_outcomes(self):
        expect = dict(crash='crash', no_frame='no_frame', start_failed='start_failed', close_timeout='close_timeout', unknown='unknown')
        for outcome, code in expect.items():
            r = self.classify('plain', outcome)
            self.assertEqual((r['code'], r['outcome']), (CODE[code], OUT[outcome]), outcome)
        for outcome, code in dict(clean='none', no_log='no_log', crash='crash', unknown='unknown').items():
            self.assertEqual(self.h('outcome', OUT[outcome])['code'], CODE[code], outcome)
        self.assertEqual(self.h('outcome', 99)['code'], CODE['unknown'])

    def test_guard_close_wins_and_keeps_the_outcome(self):
        r = self.classify('mfc', 'no_frame', 0, 1, 0)
        self.assertEqual((r['code'], r['token'], r['name'], r['vc'], r['outcome']), (CODE['guard_memory'], 'guard-memory', '', 0, OUT['no_frame']))
        r = self.classify('plain', 'crash', 1, 2, 180)
        self.assertEqual((r['code'], r['seconds']), (CODE['guard_no_frame'], 180))
        r = self.classify('plain', 'crash', 1, 7, 180)   # unknown guard kind: no change
        self.assertEqual(r['code'], CODE['crash'])

    def test_names_are_sanitized(self):
        r = self.classify('hostile_names', 'no_frame')
        self.assertEqual(r['code'], CODE['missing_dll'])
        self.assertEqual(r['name'], 'ev_il__name_x_.dll')

    def test_long_lines_binary_and_cut_logs_are_safe(self):
        for i, blob in enumerate([b'', b'\n' * 1000, b'\x00' * 5000, (b'x' * 5000) + b' import_dll Library big.dll (x) not found\n',
                                  LOGS['crash_at'].encode()[:-40], os.urandom(64 * 1024),
                                  b'wine: Unhandled page fault at address ' + b'F' * 40 + b'\n',
                                  b'Loaded L"' + b'\\' * 300 + b'" at 0: builtin\nwine: Unhandled x at address 0\n']):
            path = self.work / f'blob{i}.log'
            path.write_bytes(blob)
            r = self.h('classify', path, OUT['crash'], 0)
            self.assertEqual(r['rc'], 0)
            self.assertIn(r['code'], (CODE['crash'], CODE['crash_at'], CODE['missing_dll'], CODE['opengl'], CODE['installer'], CODE['wrong_arch']))
        self.assertEqual(self.h('classify', self.work / 'blob3.log', OUT['crash'], 0)['code'], CODE['crash'])   # 5 KiB line skipped

    def test_read_log_by_index(self):
        logs = self.work / 'logs'
        logs.mkdir()
        (logs / 'session-3.log').write_text(LOGS['physx'])
        r = self.h('readlog', logs, 3, OUT['crash'], 0)
        self.assertEqual((r['rc'], r['code'], r['name'], r['managed_end']), (0, CODE['missing_dll'], 'physxcudart_20.dll', 0))
        r = self.h('readlog', logs, 4, OUT['no_frame'], 0)
        self.assertEqual((r['rc'], r['errno'], r['code']), (-1, 2, CODE['no_frame']))
        (logs / 'session-5.log').symlink_to(logs / 'session-3.log')
        self.assertEqual(self.h('readlog', logs, 5, OUT['crash'], 0)['rc'], -1)   # never follows a link

    def test_store_round_trip_and_damaged_records(self):
        private = self.work / 'private'
        private.mkdir(mode=0o700)
        r = self.h('store', private, 220, CODE['crash_at'], OUT['crash'], 1700000000, 0, 0xF20D, 'xaudio2_7.dll')
        self.assertEqual(r['rc'], 0)
        path = private / 'launch' / 'steam-220.last'
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        text = path.read_text()
        self.assertTrue(text.startswith('ps5pcgl-last/1\ncode=6\n'), text)
        r = self.h('load', private, 220)
        self.assertEqual((r['rc'], r['code'], r['name'], r['offset'], r['at'], r['outcome']), (0, CODE['crash_at'], 'xaudio2_7.dll', 0xF20D, 1700000000, OUT['crash']))
        self.assertEqual(self.h('load', private, 221)['rc'], 1)   # none yet
        # a clean session replaces the previous reason
        self.assertEqual(self.h('store', private, 220, CODE['none'], OUT['clean'], 1700000100, 0, 0, '')['rc'], 0)
        self.assertEqual(self.h('load', private, 220)['code'], CODE['none'])
        # epic / gog / local stems
        self.assertEqual(self.h('store', private, 0x10000007, CODE['missing_mfc'], OUT['no_frame'], 1, 2005, 0, 'mfc80.dll')['rc'], 0)
        self.assertTrue((private / 'launch' / 'epic-7.last').is_file())
        self.assertEqual(self.h('store', private, 0, CODE['none'], OUT['clean'], 1, 0, 0, '')['rc'], -1)
        # unsafe name characters are replaced when stored
        self.assertEqual(self.h('store', private, 220, CODE['installer'], OUT['no_frame'], 1, 0, 0, 'a=b\tc.exe')['rc'], 0)
        self.assertEqual(self.h('load', private, 220)['name'], 'a_b_c.exe')
        for bad in ['', 'ps5pcgl-last/2\ncode=1\n', 'ps5pcgl-last/1\n', 'ps5pcgl-last/1\ncode=16\n', 'ps5pcgl-last/1\ncode=1\nname=a/b\n',
                    'ps5pcgl-last/1\ncode=1\noutcome=7\n', 'ps5pcgl-last/1\ncode=x\n', 'ps5pcgl-last/1\ncode=1\noffset=999999999999\n',
                    'ps5pcgl-last/1\ncode=1\nname=' + 'n' * 48 + '\n', 'ps5pcgl-last/1\ncode=1\nvc=3000\n']:
            path.write_text(bad)
            r = self.h('load', private, 220)
            self.assertEqual((r['rc'], r['errno']), (-1, 22), bad)
        path.write_text('ps5pcgl-last/1\ncode=2\nfuture=1\nvc=2008\nname=mfc90u.dll\n')
        r = self.h('load', private, 220)
        self.assertEqual((r['rc'], r['code'], r['vc'], r['name']), (0, CODE['missing_mfc'], 2008, 'mfc90u.dll'))

    MEMFIX = ("wine-ps5: a fixed reservation of 0x10000000000 bytes at 0x58000000000 lies beyond the title's address space "
              "(host limit 0x7f0000000000, reported top 0x7ffffffeffff): status 0xc0000018")

    def memfix_line(self, text):
        path = self.work / 'm.log'
        path.write_bytes(text.encode('latin-1') if isinstance(text, str) else text)
        r = self.h('memfix_line', path)
        self.assertEqual(r['managed_end'], 0)
        return r['rc']

    def test_memfix_line_needs_the_whole_wine_1260_refusal(self):
        """1.4.5: the detector takes only one whole line with Wine 1260's refusal and its status 0xc0000018."""
        self.assertEqual(self.memfix_line(head() + wine(1, self.MEMFIX)), 1)
        self.assertEqual(self.memfix_line(head() + rec(1, 'PW_WINE64 start') + 'WINE ' + self.MEMFIX), 1)       # last line, no newline
        for name, text in (('placed elsewhere (status 0)', self.MEMFIX.replace('0xc0000018', '0')),
                           ('another status', self.MEMFIX.replace('0xc0000018', '0xc0000017')),
                           ('the 1266 move line', "wine-ps5: 3 fixed reservations beyond the title's address space moved so far "
                                                  "(PW_PS5_HIGH_RESERVE_SHIFT=1)"),
                           ('cut before the status', self.MEMFIX[:-20]),
                           ('parts on two lines', self.MEMFIX.replace(' lies beyond', '\n lies beyond')),
                           ('too long a line', self.MEMFIX + ' ' + 'x' * 1100),
                           ('empty', '')):
            with self.subTest(name=name):
                self.assertEqual(self.memfix_line(head() + wine(1, text) if text else ''), 0)
        self.assertEqual(self.memfix_line(b'\0\xff' * 5000 + b'\n' + ('WINE ' + self.MEMFIX + '\n').encode()), 1)   # binary before it

    def test_memfix_log_reads_only_the_tail(self):
        logs = self.work / 'logs'
        logs.mkdir()
        tail = 1024 * 1024
        (logs / 'session-1.log').write_text(head() + wine(1, self.MEMFIX) + rec(2, 'PW_WINE64 session_end reason=wine-exit'))
        self.assertEqual(self.h('memfix_log', logs, 1), {'rc': 1, 'errno': 0, 'managed_end': 0})
        filler = rec(9, 'WINE 0024:fixme:x ' + 'y' * 100)
        big = head() + filler * (2 * tail // len(filler))
        (logs / 'session-2.log').write_text(big + wine(1, self.MEMFIX))                    # huge log, the line in the tail
        self.assertEqual(self.h('memfix_log', logs, 2)['rc'], 1)
        (logs / 'session-3.log').write_text(head() + wine(1, self.MEMFIX) + big)          # only before the tail: not read
        self.assertEqual(self.h('memfix_log', logs, 3)['rc'], 0)
        line = wine(1, self.MEMFIX)
        (logs / 'session-4.log').write_text(head() + 'p' * 100 + '\n' + line + 'z' * (tail - len(line) // 2))   # the tail cuts it
        self.assertEqual(self.h('memfix_log', logs, 4)['rc'], 0)
        (logs / 'session-5.log').write_text('')
        self.assertEqual(self.h('memfix_log', logs, 5)['rc'], 0)
        self.assertEqual(self.h('memfix_log', logs, 6), {'rc': -1, 'errno': 2, 'managed_end': 0})
        (logs / 'session-7.log').symlink_to(logs / 'session-1.log')
        self.assertEqual(self.h('memfix_log', logs, 7)['rc'], -1)                         # never follows a link

    def test_memfix_window_and_runtime(self):
        out = lambda *a: subprocess.run([str(self.bin), *map(str, a)], capture_output=True, text=True, check=True, env=ENV).stdout.strip()
        self.assertEqual([out('memfix_window', a, b) for a, b in ((1000, 1000), (1000, 1179), (1000, 1180), (0, 100), (1000, 999), (5, 0))],
                         ['1', '1', '0', '0', '0', '0'])
        self.assertEqual(json.loads(out('memfix_runtime', '0.2.0-ps5pcgl.38', '0.2.0-ps5pcgl.39', '0.2.0-ps5pcgl.37', '0.2.0-ps5steam.36',
                                        '0.2.0-ps5pcgl.', '0.2.0-ps5pcgl.38x', 'private-build', '-', '')),
                         [1, 1, 0, 0, 1, 1, 1, 0, 0])

    def test_memfix_answer_is_kept_per_game(self):
        private = self.work / 'private'
        private.mkdir(mode=0o700)
        self.assertEqual(self.h('memfix_load', private, 220), {'rc': 1, 'errno': 0, 'answer': 0})
        self.assertEqual(self.h('memfix_store', private, 220, 2)['rc'], 0)
        path = private / 'launch' / 'steam-220.memfix'
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        self.assertEqual(path.read_text(), 'ps5pcgl-memfix/1\nanswer=no\n')
        self.assertEqual(self.h('memfix_load', private, 220), {'rc': 0, 'errno': 0, 'answer': 2})
        self.assertEqual(self.h('memfix_store', private, 0x10000007, 1)['rc'], 0)
        self.assertEqual(self.h('memfix_load', private, 0x10000007)['answer'], 1)
        self.assertTrue((private / 'launch' / 'epic-7.memfix').is_file())
        self.assertEqual(self.h('memfix_load', private, 221)['rc'], 1)
        for bad in (0, 3):
            self.assertEqual(self.h('memfix_store', private, 220, bad), {'rc': -1, 'errno': 22})
        for bad in ('', 'ps5pcgl-memfix/1\nanswer=maybe\n', 'ps5pcgl-memfix/2\nanswer=no\n', 'x' * 100):
            path.write_text(bad)
            self.assertEqual(self.h('memfix_load', private, 220)['rc'], -1, bad)
        self.assertEqual(self.h('memfix_forget', private, 220)['rc'], 0)
        self.assertFalse(path.exists())
        self.assertEqual(self.h('memfix_forget', private, 220)['rc'], 0)

    def test_sud_refused_wins(self):
        """1.4.5 (docs/DENUVO.md): Wine 1290 ended the process because a thread could not register for kstuff-ng's SUD after the
        process was switched on; that constant line wins over a crash site or a missing DLL in the same log."""
        path = self.work / 'sud.log'
        line = 'wine-ps5: sud: a thread could not be registered (errno 12), the game is closed (exit code 93)'
        path.write_bytes((LOGS['physx'] + rec(7, "WINESERVER wine-ps5: sud: on, the game's direct system calls go to Wine") +
                          rec(8, 'WINESERVER ' + line)).encode('latin-1'))
        r = self.h('classify', path, OUT['crash'], 1)
        self.assertEqual((r['rc'], r['code'], r['token'], r['name']), (0, CODE['sud_refused'], 'sud-refused', ''))
        path.write_bytes((LOGS['physx'] + 'wine-ps5: sud: asked, off (reason 4): the game runs without direct system calls\n').encode('latin-1'))
        self.assertNotEqual(self.h('classify', path, OUT['crash'], 1)['code'], CODE['sud_refused'])   # off: an ordinary session
        for other in (rec(8, 'STDOUT ' + line), rec(8, 'WINE ' + line), line + '\n'):   # a game's output never counts
            path.write_bytes((LOGS['physx'] + other).encode('latin-1'))
            self.assertNotEqual(self.h('classify', path, OUT['crash'], 1)['code'], CODE['sud_refused'], other)

    def test_tokens_are_stable(self):
        out = subprocess.run([str(self.bin), 'tokens'], capture_output=True, text=True, check=True)
        self.assertEqual(json.loads(out.stdout), ['none', 'missing-dll', 'missing-mfc', 'wrong-arch', 'installer', 'opengl', 'crash-at', 'crash',
                                                  'no-frame', 'start-failed', 'close-timeout', 'no-log', 'unknown', 'guard-memory',
                                                  'guard-no-frame', 'sud-refused', ''])


if __name__ == '__main__':
    unittest.main()
