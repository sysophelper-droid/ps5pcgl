# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.17 (docs/RUNTIME_17.md): fork 0052, [debug] env = PW_THREAD_DUMP_MS=<ms> dumps the threads once at
that time after the start, frames or not (Horizon Zero Dawn presents black frames, so no stall begins); the app asks for it
for HZD (30 s)."""
import json
import unittest
from pathlib import Path
from tests.leak_terms import leak_terms

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
VERSION, PREVIOUS = '0.2.0-ps5steam.17', '0.2.0-ps5steam.16'


class Runtime17Lock(unittest.TestCase):
    def test_version_patch_app_and_docs(self):
        fork = json.loads(LOCK.read_text())['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         '4eb5f2b0fd37c5946b69ccce40fb54d384f9172aab2a6a3a243b57ea09cc7359')
        text = next(PATCHES.glob('0052-*.patch')).read_text()
        self.assertIn('getenv("PW_THREAD_DUMP_MS")', text)
        self.assertIn('PW_WINE64 thread dump requested at_ms=%u', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        self.assertIn('"PW_THREAD_DUMP_MS=30000"', (ROOT / 'src/game_launch.c').read_text())
        for path in ('docs/RUNTIME_17.md', 'docs/en/RUNTIME_17.md'):
            doc = (ROOT / path).read_text()
            for word in ('0052', 'PW_THREAD_DUMP_MS', 'Denuvo', PREVIOUS):
                self.assertIn(word, doc, path)


if __name__ == '__main__':
    unittest.main()
