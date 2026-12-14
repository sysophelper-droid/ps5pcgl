# SPDX-License-Identifier: GPL-3.0-or-later
"""PL/EN documentation parity (docs/DOCS_PARITY.md): every docs/X.md has docs/en/X.md (and the root X.md / X.en.md pairs),
and the language-neutral structure matches — headings, tables and row counts, code blocks, hashes, build ids, versions,
paths in backticks, link targets, the link to the counterpart. Mismatches are allowed only through
scripts/docs_parity_allow.json (exact detail + reason); a stale allowlist entry fails too. The checker itself is exercised
on synthetic pairs in a temporary tree."""
import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def load_tool():
    spec = importlib.util.spec_from_file_location('docs_parity', ROOT / 'scripts/docs_parity.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class DocsParityTree(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tool = load_tool()
        cls.found = cls.tool.mismatches()
        cls.allow = cls.tool.load_allow()

    def test_every_pair_exists_and_matches(self):
        new, _, _ = self.tool.split(self.found, self.allow)
        self.assertEqual([], new, 'PL/EN mismatches (fix the docs or, if language-specific, add to '
                         'scripts/docs_parity_allow.json with a reason):\n' + '\n'.join(f'{f}: {c}: {d}' for f, c, d in new))

    def test_allowlist_has_no_stale_entries(self):
        _, _, stale = self.tool.split(self.found, self.allow)
        stale = [e for e in stale if (ROOT / e['file']).exists()]   # local-only documents are absent in a public clone
        self.assertEqual([], stale, 'allowlist entries that no longer match anything — remove them')

    def test_allowlist_entries_are_explained_and_unique(self):
        keys = [(e['file'], e['check'], e['detail']) for e in self.allow]
        self.assertEqual(len(keys), len(set(keys)))
        for e in self.allow:
            self.assertGreaterEqual(len(e['reason']), 20, e)
            self.assertNotIn(e['check'], ('missing', 'counterpart'), 'a missing counterpart or link is never allowed')

    def test_tree_has_the_expected_pairs(self):
        found = self.tool.pairs()
        self.assertGreaterEqual(len(found), 100)   # public clone: technical docs only (docs/RELEASE.md)
        self.assertIn((self.tool.README_PL, self.tool.README_EN), found)
        for name in self.tool.ROOT_PAIRS:
            if (ROOT / f'{name}.md').exists(): self.assertIn((f'{name}.md', f'{name}.en.md'), found)


class DocsParityChecker(unittest.TestCase):
    def setUp(self):
        self.tool = load_tool()
        self.tmp = tempfile.TemporaryDirectory()
        self.tool.ROOT = Path(self.tmp.name)
        (self.tool.ROOT / 'docs/en').mkdir(parents=True)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, rel, text):
        path = self.tool.ROOT / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')

    def pair(self, pl_body, en_body, name='X.md'):
        self.write(f'docs/{name}', f'# T\n\n[English version](en/{name})\n\n{pl_body}\n')
        self.write(f'docs/en/{name}', f'# T\n\n[Polska wersja](../{name})\n\n{en_body}\n')
        return [(c, d) for f, c, d in self.tool.mismatches()]

    def test_identical_structure_passes(self):
        body = ('## A\n\n| a | b |\n| --- | --- |\n| 1 | 2 |\n\n```sh\nmake test   # {c}\n```\n\n'
                'Build `84703cb10daa`, runtime `0.2.0-ps5steam.21`, app 1.1.8, `src/main.c`, [B](B.md).')
        self.assertEqual([], self.pair(body.format(c='wszystkie testy'), body.format(c='all tests')))

    def test_headings_tables_and_code(self):
        found = self.pair('## A\n\n### B\n\n| a |\n| --- |\n| 1 |\n| 2 |\n\n```\nx = 1\n```',
                          '## A\n\n## B\n\n| a |\n| --- |\n| 1 |\n\n```\nx = 2\n```')
        self.assertEqual(['headings', 'tables', 'fences'], [c for c, _ in found])

    def test_tokens_paths_and_links(self):
        found = self.pair('`84703cb10daa` `0.2.0-ps5steam.21` 1.1.8 `src/a.c` `<wersja>/x.zip` [R](RUNTIME_21.md) '
                          + 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855',
                          '`84703cb10dab` `0.2.0-ps5steam.20` 1.1.7 `src/b.c` `<version>/x.zip` [R](RUNTIME_20.md)')
        checks = sorted({c for c, _ in found})
        self.assertEqual(['build_ids', 'links', 'paths', 'sha256', 'versions'], checks)
        self.assertIn(('links', 'only PL: docs/RUNTIME_21.md'), found)
        self.assertNotIn('<>', ''.join(d for c, d in found if c == 'paths'))  # placeholder names are folded

    def test_both_runtime_families_are_versions(self):
        """docs/REBRAND.md: 0.2.0-ps5pcgl.N from .37, the former 0.2.0-ps5steam.N; a version in one language only is reported."""
        found = self.pair('`0.2.0-ps5pcgl.37` po `0.2.0-ps5steam.36`', '`0.2.0-ps5steam.37` after `0.2.0-ps5steam.36`')
        self.assertEqual(['versions'], sorted({c for c, _ in found}))
        self.assertEqual([], self.pair('`0.2.0-ps5pcgl.37` po `0.2.0-ps5steam.36`', '`0.2.0-ps5pcgl.37` after `0.2.0-ps5steam.36`'))

    def test_english_links_count_as_the_polish_target(self):
        self.write('README.pl.md', '# R\n\n[English version](README.md)\n')
        self.write('README.md', '# R\n\n[Polska wersja](README.pl.md)\n')
        self.assertEqual([], self.pair('[R](../README.pl.md) [D](research/D.md)', '[R](../../README.md) [D](research/D.md)'))

    def test_counterpart_link_and_missing_file(self):
        self.write('docs/Y.md', '# Y\n')
        self.write('docs/en/Z.md', '# Z\n')
        found = self.tool.mismatches()
        self.assertIn(('docs/Y.md', 'missing', 'no English counterpart'), found)
        self.assertIn(('docs/en/Z.md', 'missing', 'no Polish counterpart'), found)
        self.write('docs/en/Y.md', '# Y\n')
        found = self.tool.mismatches()
        self.assertIn(('docs/Y.md', 'counterpart', 'PL does not link to docs/en/Y.md'), found)
        self.assertIn(('docs/Y.md', 'counterpart', 'EN does not link to docs/Y.md'), found)

    def test_allowlist_needs_exact_detail_and_reason(self):
        found = [('docs/X.md', 'tables', 'PL [3] vs EN [2]')]
        allow = [{'file': 'docs/X.md', 'check': 'tables', 'detail': 'PL [3] vs EN [2]', 'reason': 'r'},
                 {'file': 'docs/X.md', 'check': 'tables', 'detail': 'PL [4] vs EN [2]', 'reason': 'r'}]
        new, allowed, stale = self.tool.split(found, allow)
        self.assertEqual(([], found, [allow[1]]), (new, allowed, stale))
        self.tool.ALLOW = self.tool.ROOT / 'allow.json'
        self.tool.ALLOW.write_text(json.dumps([{'file': 'docs/X.md', 'check': 'tables', 'detail': 'd'}]))
        with self.assertRaises(ValueError):
            self.tool.load_allow()


if __name__ == '__main__':
    unittest.main()
