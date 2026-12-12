"""Store HTML -> plain text (src/html_text.c, docs/GAME_DESCRIPTIONS.md section 3): structure kept as line breaks and
bullets, entities, UTF-8 safety, truncation on a character boundary with "…", hostile and cut input. ASan/UBSan harness
that reads an exact-size buffer without a terminating NUL."""
import json
import os
from pathlib import Path
import random
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
ELLIPSIS = '…'
MULTI = 1


class HtmlTextTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.work = Path(cls.tmp.name); cls.exe = cls.work / 'html_text_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'), str(ROOT / 'tests/html_text_harness.c'),
                        str(ROOT / 'src/html_text.c'), '-o', str(cls.exe)], check=True)
        cls.n = 0

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def conv(self, html, cap=16384, flags=MULTI):
        HtmlTextTests.n += 1
        p = self.work / ('in%d' % self.n); p.write_bytes(html if isinstance(html, bytes) else html.encode())
        r = subprocess.run([str(self.exe), str(p), str(cap), str(flags)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        out = json.loads(r.stdout)
        self.assertEqual(out['len'], out['strlen']); self.assertEqual(out['valid'], 1)
        if cap: self.assertLessEqual(out['len'], cap - 1)
        return out

    def t(self, html, **kw):
        return self.conv(html, **kw)['text']

    def test_structure_paragraphs_lines_and_bullets(self):
        html = ('<h2 class="bb_tag">O grze</h2><p class="bb_paragraph">Pierwszy  akapit\n z <b>pogrubieniem</b>.<br>Druga linia.'
                '<br>\n<br>Po pustej linii.</p><ul class="bb_ul"><li>Jeden</li>\n\t<li> Dwa <i>i pół</i></li></ul><p>Koniec</p>')
        self.assertEqual(self.t(html), 'O grze\n\nPierwszy akapit z pogrubieniem.\nDruga linia.\n\nPo pustej linii.\n\n– Jeden\n– Dwa i pół\n\nKoniec')
        self.assertEqual(self.t(html, flags=0), 'O grze Pierwszy akapit z pogrubieniem. Druga linia. Po pustej linii. – Jeden – Dwa i pół Koniec')
        self.assertEqual(self.t('<div>a</div><div>b</div><table><tr><td>x</td><td>y</td></tr></table>'), 'a\nb\n\nx y')
        self.assertEqual(self.t('<p></p><p>  </p><br><br><br>tekst<br><br><br><br>dalej<p></p>'), 'tekst\n\ndalej')

    def test_images_scripts_styles_comments_removed(self):
        html = ('<p><span class="bb_img_ctn"><img class="bb_img" src="https://x/a.avif?t=1" width=780 height=300 /></span></p>'
                '<script>var a="<p>nie</p>";</script ><style type="text/css">p{color:red}</style><!-- komentarz <b>x</b> -->'
                '<SCRIPT>alert(1)</SCRIPT>Tekst<noscript>brak</noscript><iframe src="x"></iframe><video><source src=x></video> dalej'
                '<img alt="a>b" src="y">!<!DOCTYPE html><?xml x?>')
        self.assertEqual(self.t(html), 'Tekst dalej!')
        self.assertEqual(self.t('<scripts>widoczny</scripts>'), 'widoczny')   # not a script element

    def test_entities_and_utf8(self):
        html = 'Zażółć&nbsp;gęślą &amp; &lt;tag&gt; &quot;q&quot; &#39;a&#39; &apos;b&apos; &#8482; &#x41;&#x142; &shy;x &hellip; &bogus; &#0; &#xD800; &#1114112; &amp'
        self.assertEqual(self.t(html), 'Zażółć gęślą & <tag> "q" \'a\' \'b\' ™ Ał x … &bogus; &#0; &#xD800; &#1114112; &amp')
        self.assertEqual(self.t(b'\xff\xfeabc \xc3\x28 \xe2\x82 \xf0\x9f\x98\x80 \xed\xa0\x80'), '??abc ?( ?? 😀 ???')
        self.assertEqual(self.t('a\x01b\x7fc\u0085d​e﻿f'), 'abcdef')
        self.assertEqual(self.t('a < b > c & d'), 'a < b > c & d')

    def test_truncation_on_character_boundary(self):
        out = self.conv('<p>' + 'ąę ' * 9000 + '</p>')
        self.assertEqual(out['truncated'], 1); self.assertTrue(out['text'].endswith(ELLIPSIS)); self.assertLessEqual(out['len'], 16383)
        for cap in range(1, 40):
            out = self.conv('ż' * 30 + '<br>dalej', cap=cap)
            if cap > 1 and out['text']: self.assertTrue(out['text'].endswith(ELLIPSIS) or out['text'] == 'ż' * 30 + '\ndalej')
        self.assertEqual(self.conv('abcdef', cap=4)['text'], ELLIPSIS)
        self.assertEqual(self.conv('abcdef', cap=7), {'text': 'abcdef', 'len': 6, 'strlen': 6, 'truncated': 0, 'valid': 1})
        self.assertEqual(self.conv('abc<br>' + 'x' * 100, cap=8)['text'], 'abc' + ELLIPSIS)   # no break before "…"
        self.assertEqual(self.conv('', cap=0)['len'], 0)

    def test_cut_and_hostile_input(self):
        self.assertEqual(self.t('tekst <b class="x'), 'tekst')
        self.assertEqual(self.t('tekst <script>ojej'), 'tekst')
        self.assertEqual(self.t('tekst <!-- bez końca'), 'tekst')
        self.assertEqual(self.t('a<'), 'a<')
        self.assertEqual(self.t('a&#x'), 'a&#x')
        self.assertEqual(self.t(b'ab\x00<p>ukryte'), 'ab')
        self.assertEqual(self.t('<' * 5000 + ' x'), '<' * 5000 + ' x')
        self.assertEqual(self.t('<li>' * 3), '–\n–\n–')
        rnd = random.Random(7)
        alphabet = [b'<', b'>', b'/', b'p', b'br', b'li', b'script', b'&', b'#', b'x', b';', b'"', b"'", b'!--', b'-->', b' ', b'\n',
                    b'\xc5\x82', b'\xff', b'\xe2', b'a', b'amp', b'=']
        for i in range(60):
            blob = b''.join(rnd.choice(alphabet) for _ in range(rnd.randint(0, 400)))
            self.conv(blob, cap=rnd.choice([1, 2, 3, 4, 5, 17, 64, 16384]), flags=rnd.choice([0, 1]))


if __name__ == '__main__':
    unittest.main()
