"""GOG playtime (src/gog_playtime.c, docs/GOG_CLOUD.md "Czas gry", GOG_DESIGN §6) under ASan/UBSan with a scripted transport:
the queue (open at the launch, closed with the session's times, sessions under a minute or over 24 h removed, the oldest
dropped when full, stale open entries pruned), POST gameplay.gog.com/games/{product}/users/{user}/sessions with
{"session_date","time" (minutes)}, 401 stops and keeps, 5xx keeps with attempts (dropped after 10), other 4xx drops,
time_sum reading (404 = no data, not zero) and the parser."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
NOW, PRODUCT, GOG_ID = 1790000000, 1207658930, (2 << 28) | 1


class GogPlaytimeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.exe = Path(cls.tmp.name) / 'gog_playtime_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                        '-pthread', '-I', str(ROOT / 'src'), str(ROOT / 'tests/gog_playtime_harness.c'), str(ROOT / 'src/gog_playtime.c'), str(ROOT / 'src/memory_budget.c'),
                        '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def setUp(self): self.dir = tempfile.mkdtemp(dir=self.tmp.name)

    def run_h(self, *ops):
        r = subprocess.run([str(self.exe), *map(str, ops)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr); self.assertNotIn('runtime error', r.stderr)
        lines = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1]['memory_current'], 0)
        return lines[:-1]

    def test_session_queue_and_post(self):
        d = self.dir
        out = self.run_h('begin', d, GOG_ID, PRODUCT, 'sess-1', NOW, 'begin', d, GOG_ID, PRODUCT, 'sess-2', NOW, 'begin', d, GOG_ID, PRODUCT, 'sess-3', NOW,
                         'end', d, 'sess-1', GOG_ID, NOW + 10, NOW + 10 + 3725, NOW + 4000,   # 62 minutes
                         'end', d, 'sess-2', GOG_ID, NOW + 10, NOW + 40, NOW + 50,           # 30 s: removed
                         'end', d, 'sess-9', GOG_ID, NOW, NOW + 600, NOW,                    # unknown session
                         'info', d, NOW + 5000)
        self.assertEqual([x['rc'] for x in out if x['op'] in ('begin', 'end')], [0, 0, 0, 0, 1, 1])
        self.assertEqual(out[-1], {'op': 'info', 'rc': 0, 'open': 1, 'closed': 1})
        out = self.run_h('script', '503', 'flush', d, NOW + 6000, 'info', d, NOW + 6000, 'script', '201', 'flush', d, NOW + 7000, 'info', d, NOW + 7000)
        reqs = [x for x in out if 'request' in x]
        self.assertEqual(reqs[0], {'request': 'POST', 'host': 'gameplay.gog.com', 'path': '/games/%d/users/48628349957132247/sessions' % PRODUCT, 'auth': 1,
                                   'body': '{"session_date":%d,"time":62}' % (NOW + 10)})
        flushes = [x for x in out if x.get('op') == 'flush']
        self.assertEqual((flushes[0]['rc'], flushes[1]['rc']), (-103, 1))
        self.assertEqual([x for x in out if x.get('op') == 'info'][-1], {'op': 'info', 'rc': 0, 'open': 1, 'closed': 0})
        # The open launch is pruned after two days.
        self.assertEqual(self.run_h('info', d, NOW + 3 * 86400)[-1], {'op': 'info', 'rc': 0, 'open': 0, 'closed': 0})

    def test_refusals_and_limits(self):
        d = self.dir
        ops = []
        for i in range(70):
            ops += ['begin', d, GOG_ID, PRODUCT, 's%d' % i, NOW]
        out = self.run_h(*ops, 'info', d, NOW)
        self.assertEqual(out[-1]['open'], 64)                                 # the oldest went
        out = self.run_h('end', d, 's69', GOG_ID, NOW, NOW + 25 * 3600, NOW,  # over 24 h: removed
                         'end', d, 's68', GOG_ID, NOW, NOW + 120, NOW, 'end', d, 's67', GOG_ID, NOW, NOW + 180, NOW,
                         'script', '401', 'flush', d, NOW, 'info', d, NOW,
                         'script', '400,201', 'flush', d, NOW, 'info', d, NOW)
        self.assertEqual([x['rc'] for x in out if x.get('op') == 'flush'], [-101, 1])   # 401 keeps both; 400 drops one, 201 sends the other
        self.assertEqual([x['closed'] for x in out if x.get('op') == 'info'], [2, 0])
        self.run_h('end', d, 's66', GOG_ID, NOW, NOW + 120, NOW)
        out = self.run_h(*(['script', '0', 'flush', d, NOW] * 10), 'info', d, NOW)
        self.assertEqual(out[-1]['closed'], 0)                                # dropped after 10 failed attempts

    def test_read_and_parse(self):
        out = self.run_h('read', PRODUCT, '{"time_sum": 754, "sessions": []}', 'script', '404', 'read', PRODUCT, '{}',
                         'parse', '{"time_sum":0}', 'parse', '{"x":1}', 'parse', '{"time_sum":-3}', 'parse', '{"time_sum":1,"time_sum":2}')
        r = [x for x in out if x.get('op') in ('read', 'parse')]
        self.assertEqual([(x['rc'], x['minutes']) for x in r], [(1, 754), (0, 0), (0, 0), (-102, 0), (-102, 0), (-102, 0)])


if __name__ == '__main__':
    unittest.main()
