# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.18 (docs/RUNTIME_18.md): fork 0053 = Wine patch 1077, xaudio2's allocator hands FAudio 16-byte
aligned blocks (Metro: Last Light's own XAPO used movaps on an 8-byte aligned buffer in 32-bit code)."""
import json
import re
import unittest
from pathlib import Path
from tests.leak_terms import leak_terms

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
VERSION, PREVIOUS = '0.2.0-ps5steam.18', '0.2.0-ps5steam.17'


class Runtime18Lock(unittest.TestCase):
    def test_version_patch_and_docs(self):
        fork = json.loads(LOCK.read_text())['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         '1b63d448217224b15c61a177213db2281ee4b587656aa710e934159c2d4e885f')
        text = next(PATCHES.glob('0053-*.patch')).read_text()
        self.assertIn('+++ b/wine/patches/1077-xaudio2-hand-faudio-16-byte-aligned-memory.patch', text)
        self.assertIn('ptr = (char *)(((UINT_PTR)raw + sizeof(*header) + 15) & ~(UINT_PTR)15);', text)
        self.assertRegex(text, r'Written for PS5 PC Game Launcher as Wine patch 1077')
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        for path in ('docs/RUNTIME_18.md', 'docs/en/RUNTIME_18.md'):
            doc = (ROOT / path).read_text()
            for word in ('0053', '1077', 'movaps', 'Metro', PREVIOUS):
                self.assertIn(word, doc, path)


if __name__ == '__main__':
    unittest.main()
