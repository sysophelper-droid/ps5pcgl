"""DNS lookups: cache hit avoids the resolver, flush forces a new lookup, cancellation is honoured."""
import json, subprocess, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
class NetDnsTests(unittest.TestCase):
    def test_cache_hit_flush_and_cancel(self):
        with tempfile.TemporaryDirectory() as d:
            exe = Path(d) / 'dns'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-pthread',
                            '-I', str(ROOT / 'src'), str(ROOT / 'tests/net_dns_harness.c'), str(ROOT / 'src/net_platform.c'), '-o', str(exe)], check=True)
            r = json.loads(subprocess.run([str(exe)], capture_output=True, text=True, check=True, timeout=60).stdout)
        self.assertEqual((r['a'], r['b'], r['c']), (0, 0, 0))
        self.assertEqual(r['ip'], '127.0.0.1')
        self.assertEqual((r['lookups'], r['hits'], r['after_flush_hits']), (2, 1, 1))
        self.assertNotEqual(r['d'], 0)
        # Review: a failed connect drops the cached address; a passed deadline stops the resolver attempts.
        self.assertEqual((r['e'], r['after_forget_hits']), (0, 1))
        self.assertNotEqual(r['f'], 0); self.assertLess(r['took'], 100)
        self.assertEqual(r['f_timeout'], 1)   # cut short by the deadline: ETIMEDOUT (steam_transport -> TIMEOUT, not DNS)
        self.assertEqual(r['g'], 0)
        # Review: errno left by a failed resolver (here forced to ETIMEDOUT) must not turn a DNS failure into TIMEOUT.
        self.assertNotEqual(r['h'], 0)
        if r['h_took'] < 19800: self.assertEqual(r['h_timeout'], 0)

    def test_fallback_wire_format(self):
        with tempfile.TemporaryDirectory() as d:
            exe = Path(d) / 'wire'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-pthread',
                            '-I', str(ROOT / 'src'), str(ROOT / 'tests/net_dns_wire_harness.c'), str(ROOT / 'src/net_platform.c'), '-o', str(exe)], check=True)
            r = json.loads(subprocess.run([str(exe)], capture_output=True, text=True, check=True, timeout=60).stdout)
        # "Cloud-3.example.com." -> 12 header + 21 name bytes + 4 (type/class); RD set; first label length 7.
        self.assertEqual((r['qn'], r['q2'], r['q12'], r['bad_name']), (37, 1, 7, 0))
        self.assertEqual((r['plain'], r['p']), (0, '10.3'))
        self.assertEqual((r['chain'], r['c']), (0, '93.34'))
        self.assertEqual((r['case_q']), 0)
        for key in ('wrong_id', 'wrong_q', 'truncated', 'nxdomain', 'tc'):
            self.assertEqual(r[key], -1, key)
if __name__ == '__main__': unittest.main()
