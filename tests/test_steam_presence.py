"""Steam presence payload (src/steam_presence.c, console/presence_payload.c, docs/PLAYTIME.md section 2): the request
file, the prospero-win session-log watch, the run loop with a scripted fake Steam session and fake clock (logon only
once the game runs, one report per CM session, re-report after a reconnect, games_played(0) + ClientLogOff at the end,
stop flag, 24 h limit, quiet offline exit) and the app side (request + elfldr send, stop/wait, cancel). ASan/UBSan.
The payload's diagnostics are checked statically: only constant codes and counters."""
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=1' if os.uname().sysname != 'Darwin' else 'detect_leaks=0',
       'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
END = dict(GAME=1, STOP=2, LIMIT=3, OFFLINE=4, NO_SESSION=5, REFUSED=6, NO_GAME=7, BAD_REQUEST=8)
WAITING, RUNNING, ENDED = 0, 1, 2
NOW = 1800000000


def head(profile, time):
    return f'PW_REPORT/1 build=644e32e profile={profile} cycle=0 pid=77 time={time}\n'


class SteamPresenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / 'steam_presence_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-DSTEAM_PRESENCE_PRIVATE_ROOT="prospero"', '-I', str(ROOT / 'src'), str(ROOT / 'tests/steam_presence_harness.c'),
                        str(ROOT / 'src/steam_presence.c'), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.dir = Path(t.name)

    def h(self, scenario, *args, stdin=None):
        r = subprocess.run([str(self.exe), scenario, str(self.dir), *map(str, args)], capture_output=True, text=True, env=ENV,
                           timeout=120, input=stdin, cwd=self.dir)
        self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-4000:])
        return json.loads(r.stdout)

    def run_loop(self, **opts):
        return self.h('run', *[f'{k}={v}' for k, v in opts.items()])

    # ---- run loop ------------------------------------------------------------------------------------------
    def test_logs_on_only_once_the_game_runs_reports_once_and_ends_with_stop_and_logoff(self):
        r = self.run_loop(running=20, online=1, end=600)
        self.assertEqual((r['end'], r['result_end']), (END['GAME'], END['GAME']))
        self.assertGreaterEqual(r['restored_at_game'], 2)             # waited for the session log (app closed by then)
        self.assertEqual((r['restores'], r['logons'], r['sends'], r['fake_sends']), (1, 1, 1, 1))
        self.assertEqual((r['stops_sent'], r['zero_sends'], r['log_offs']), (1, 1, 1))
        self.assertEqual(r['trace'], 'restore,online,play,stop,logoff')
        self.assertTrue(600 <= r['elapsed_s'] <= 606, r)              # end seen within one log poll (5 s)
        self.assertGreater(r['alive'], 10)                            # presence.run refreshed every 30 s

    def test_reconnect_reports_the_game_again_on_the_new_cm_session(self):
        r = self.run_loop(running=1, online=1, offline=100, again=170, end=400)
        self.assertEqual(r['trace'], 'restore,online,play,offline,online,play,stop,logoff')
        self.assertEqual((r['logons'], r['sends'], r['stops_sent'], r['end']), (2, 2, 1, END['GAME']))
        r = self.run_loop(running=1, online=1, end=60, failsend=2)    # a failed report is retried next tick
        self.assertEqual((r['sends'], r['fake_sends'], r['end']), (1, 1, END['GAME']))

    def test_the_app_coming_back_stops_the_payload(self):
        r = self.run_loop(running=1, online=1, stop=300)
        self.assertEqual((r['end'], r['sends'], r['stops_sent'], r['log_offs']), (END['STOP'], 1, 1, 1))
        self.assertTrue(300 <= r['elapsed_s'] <= 302, r)
        r = self.run_loop(running=500, online=1, stop=30)             # stop before the game: no logon at all
        self.assertEqual((r['end'], r['restores'], r['log_offs']), (END['STOP'], 0, 0))

    def test_hard_limit_of_24_hours(self):
        r = self.run_loop(running=1, online=1)
        self.assertEqual((r['end'], r['sends'], r['stops_sent'], r['log_offs']), (END['LIMIT'], 1, 1, 1))
        self.assertTrue(86400 <= r['elapsed_s'] <= 86402, r)

    def test_offline_exits_quietly_without_queueing(self):
        r = self.run_loop(running=1, end=100000)
        self.assertEqual((r['end'], r['sends'], r['fake_sends'], r['zero_sends']), (END['OFFLINE'], 0, 0, 0))
        self.assertTrue(240 <= r['elapsed_s'] <= 247, r)          # + the first 5 s log poll
        self.assertEqual(r['trace'], 'restore,logoff-offline')
        r = self.run_loop(running=1, online=1, offline=50, end=100000, stop=4000)   # online once: keeps reconnecting
        self.assertEqual((r['end'], r['sends'], r['zero_sends']), (END['STOP'], 1, 0))

    def test_no_session_refused_token_no_game_and_bad_appid(self):
        r = self.run_loop(running=1, online=1, restore=1)
        self.assertEqual((r['end'], r['sends'], r['log_offs']), (END['NO_SESSION'], 0, 0))
        r = self.run_loop(running=1, online=1, refused=30, end=100000)
        self.assertEqual((r['end'], r['sends'], r['zero_sends']), (END['REFUSED'], 1, 0))
        r = self.run_loop(online=1)                                   # prospero-win never wrote the session log
        self.assertEqual((r['end'], r['restores']), (END['NO_GAME'], 0))
        self.assertTrue(900 <= r['elapsed_s'] <= 902, r)
        r = self.run_loop(running=1, end=5)                           # the game ended before we logged on
        self.assertEqual(r['end'], END['GAME'])
        for appid in [0, 1 << 28, (1 << 28) | 7]:                     # not a Steam AppID (Epic ids included)
            self.assertEqual(self.run_loop(appid=appid, running=1, online=1)['end'], END['BAD_REQUEST'])

    # ---- request ---------------------------------------------------------------------------------------------
    def test_request_round_trip_is_taken_once_and_rejects_stale_or_foreign(self):
        r = self.h('request', 220, NOW, NOW, NOW + 5)
        self.assertEqual((r['rc'], r['again'], r['appid'], r['left']), (0, 1, 220, 0))
        for appid, created, started, now in [(220, NOW, NOW, NOW + 601), (220, NOW + 61, NOW + 61, NOW), ((1 << 28) | 7, NOW, NOW, NOW),
                                             (0, NOW, NOW, NOW), (220, NOW, NOW - 601, NOW), (220, 0, NOW, NOW)]:
            r = self.h('request', appid, created, started, now)
            self.assertEqual((r['rc'], r['left']), (-1, 0), (appid, created, started, now))
        (self.dir / 'presence.req').write_bytes(b'PSPRES1\x00' + b'\x00' * 30)
        self.assertEqual(self.h('take', NOW), {'rc': -1, 'left': 0})
        self.assertEqual(self.h('take', NOW), {'rc': 1, 'left': 0})

    # ---- session-log watch -------------------------------------------------------------------------------
    def test_default_watch_follows_the_prepared_private_prefix(self):
        logs = self.dir / 'prospero/logs'
        logs.mkdir(parents=True)
        (logs / 'session-0.log').write_text(head('steam-220', NOW))
        self.assertEqual(self.h('default-watch')['legacy'], 1)
        (self.dir / 'prospero/prefixes/steam-220').mkdir(parents=True)
        self.assertEqual(self.h('default-watch'), {'legacy': 0, 'game': RUNNING})

    def test_watch_finds_this_launch_and_sees_the_end(self):
        self.assertEqual(self.h('watch', 220, NOW)['game'], WAITING)
        (self.dir / 'session-3.log').write_text(head('steam-330', NOW + 2))       # another game
        (self.dir / 'session-4.log').write_text(head('steam-220', NOW - 3600))    # an older session of this game
        self.assertEqual(self.h('watch', 220, NOW)['game'], WAITING)
        (self.dir / 'session-5.log').write_text(head('steam-220', NOW + 3) + 'PW_WINE64 alive shown=10\n')
        self.assertEqual(self.h('watch', 220, NOW), {'game': RUNNING, 'found': 1, 'index': 5})
        self.assertEqual(self.h('watch', 7 | (1 << 28), NOW), {'init': -1})
        for end in ['PW_WINE64 session_end reason=wine-exit\n', 'PW_WINE64 exit code=0\n', 'PW_WINE64 done status=0\n']:
            (self.dir / 'session-5.log').write_text(head('steam-220', NOW + 3) + 'PW_WINE64 alive shown=10\n' + 'x' * 20000 + '\n' + end)
            self.assertEqual(self.h('watch', 220, NOW)['game'], ENDED, end)

    def test_watch_sequence_running_then_slot_reused_or_removed(self):
        log = self.dir / 'session-0.log'
        log.write_text(head('steam-220', NOW))
        p = subprocess.Popen([str(self.exe), 'watchseq', str(self.dir), '220', str(NOW)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             text=True, env=ENV)
        p.stdin.write('w\n'); p.stdin.flush()
        p.stdout.read(2)                                              # '[1'
        log.write_text(head('steam-220', NOW + 7200))                 # the slot now holds a later session
        p.stdin.write('w\nq\n'); p.stdin.flush()
        out, _ = p.communicate(timeout=30)
        self.assertEqual(json.loads('[1' + out), [RUNNING, ENDED])
        log.write_text(head('steam-220', NOW))
        p = subprocess.Popen([str(self.exe), 'watchseq', str(self.dir), '220', str(NOW)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             text=True, env=ENV)
        p.stdin.write('w\n'); p.stdin.flush(); p.stdout.read(2)
        log.unlink()
        p.stdin.write('w\nq\n'); p.stdin.flush()
        out, _ = p.communicate(timeout=30)
        self.assertEqual(json.loads('[1' + out), [RUNNING, ENDED])

    # ---- app side -----------------------------------------------------------------------------------------
    def test_unread_family_request_and_startup_after_crash(self):
        self.assertEqual(self.h('unread'), dict(rc=-1, sends=1, sleeps=100))
        request = self.dir / 'presence.req'
        temp = self.dir / 'presence.req.tmp'
        self.assertFalse(request.exists())
        # Simulate the app dying after rename but before the payload gets the request.
        crash=subprocess.run([self.exe,'crash',self.dir],env=ENV,capture_output=True,timeout=10)
        self.assertEqual(crash.returncode,42)
        self.assertEqual(request.stat().st_mode & 0o777,0o600)
        self.assertEqual(request.read_bytes()[:8],b'PSPRES2\0')
        temp.write_bytes(request.read_bytes()[:38])
        self.h('stop', 0, 0)
        self.assertFalse(request.exists() or temp.exists())

    def test_app_start_writes_the_request_and_sends_the_payload(self):
        r = self.h('start', 220, 64, 0, 0, 0)
        self.assertEqual((r['rc'], r['sends'], r['sent'], r['request'], r['take'], r['appid']), (0, 1, 64, 1, 0, 220))
        r = self.h('start', 220, 64, 1, 0, 0)                          # elfldr not listening: no request left behind
        self.assertEqual((r['rc'], r['errno'], r['step'], r['request']), (-1, 61 if os.uname().sysname == 'Darwin' else 111, 3, 0))
        r = self.h('start', 220, 0, 0, 0, 0)                           # no embedded payload (host build)
        self.assertEqual((r['rc'], r['step'], r['sends'], r['request']), (-1, 2, 0, 0))
        r = self.h('start', (1 << 28) | 7, 64, 0, 0, 0)                # Epic id: refused
        self.assertEqual((r['rc'], r['sends']), (-1, 0))
        r = self.h('start', 220, 64, 0, 1, 3)                          # an older payload runs: stopped first
        self.assertEqual((r['rc'], r['sleeps'], r['stop_left'], r['run_left'], r['sends']), (0, 3, 0, 0, 1))

    def test_app_stop_waits_for_a_running_payload_and_ignores_a_stale_one(self):
        self.assertEqual(self.h('stop', 0, 0), {'rc': 0, 'sleeps': 0, 'stop_left': 0, 'run_left': 0, 'requested_now': 0})
        self.assertEqual(self.h('stop', 2, 0), {'rc': 0, 'sleeps': 0, 'stop_left': 0, 'run_left': 0, 'requested_now': 0})
        self.assertEqual(self.h('stop', 1, 5), {'rc': 1, 'sleeps': 5, 'stop_left': 0, 'run_left': 0, 'requested_now': 0})
        r = self.h('stop', 1, 0)                                       # never logs off: bounded wait (4 s), flags cleared
        self.assertEqual((r['rc'], r['sleeps'], r['stop_left'], r['run_left']), (1, 40, 0, 0))
        self.assertEqual(self.h('cancel'), {'request': 0, 'stop_left': 0})

    def test_payload_files(self):
        r = self.h('files')
        self.assertEqual((r['running'], r['stale'], r['stop'], r['run_left']), (1, 0, 1, 0))

    # ---- no secrets in diagnostics -------------------------------------------------------------------------
    def test_diagnostics_carry_only_constant_codes_and_counters(self):
        for name in ['console/presence_payload.c', 'src/steam_presence.c']:
            text = (ROOT / name).read_text()
            for call in re.findall(r'diag_emit\(([^;]*)\);', text):
                self.assertNotRegex(call, r'appid|token|steamid|request\.|challenge|name', (name, call))
        self.assertNotIn('diag_emit', (ROOT / 'src/steam_presence.c').read_text())   # the shared logic logs nothing
        launch = (ROOT / 'src/game_launch.c').read_text()
        for call in re.findall(r'diag_emit\([^;]*STEAM_PRESENCE_DIAG[^;]*\);', launch):
            self.assertNotRegex(call, r'appid|steamid', call)


if __name__ == '__main__':
    unittest.main()
