"""Public Steam store client (src/steam_store.c, docs/LOCAL_GAMES.md section 11, docs/GAME_DESCRIPTIONS.md): pure parsers,
text cleaning, name matching and the live protocol against a local fake TLS store.steampowered.com (throwaway CA; the
harness connects to 127.0.0.1 while SNI and hostname verification keep the pinned name). ASan/UBSan; the managed memory
counter returns to 0 after every operation. No real network."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts')); sys.path.insert(0, str(ROOT / 'tests'))
import network_deps  # noqa: E402
from gog_fake import FakeServer, make_certs, response, trust_source  # noqa: E402

SOURCES = ['steam_store.c', 'html_text.c', 'gog_json.c', 'steam_transport.c', 'steam_wire.c', 'memory_budget.c', 'net_platform.c', 'tls_platform.c',
           'private_store.c', 'settings_platform.c', 'contract_json.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
HOSTS = ['store.steampowered.com']
ERROR, PROTOCOL, LIMIT, NOT_FOUND, CERT = -1, -6, -7, -8, -3
ELLIPSIS = '…'


def search_body(items):
    return {'total': len(items), 'items': items}


def app(appid, name, kind='app'):
    return {'type': kind, 'name': name, 'id': appid, 'tiny_image': 'https://x/y.jpg', 'metascore': '', 'streamingvideo': False}


def details(appid, text, success=True):
    if not success:
        return {str(appid): {'success': False}}
    return {str(appid): {'success': True, 'data': {'type': 'game', 'name': 'X', 'steam_appid': appid, 'short_description': text,
                                                    'detailed_description': '<p>' + 'long ' * 2000 + '</p>'}}}


class SteamStoreTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = cls.work = Path(cls.tmp.name); source, archive = network_deps.build(host=True)
        cls.certs = work / 'certs'; cls.certs.mkdir(); make_certs(cls.certs, HOSTS)
        trust = work / 'trust.c'; trust.write_text(trust_source(cls.certs))
        cls.exe = work / 'steam_store_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-DSTEAM_TRANSPORT_TEST=1', '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"', str(trust), str(ROOT / 'tests/steam_store_harness.c'),
                        *[str(ROOT / 'src' / f) for f in SOURCES], str(archive), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def h(self, *ops, server=None):
        if server:
            ops = ('connect', server.port, *ops)
        r = subprocess.run([str(self.exe), *map(str, ops)], capture_output=True, text=True, env=ENV, timeout=120)
        if server:
            server.close()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-4000:])
        lines = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1], {'memory_current': 0})
        return [x for x in lines[:-1] if x['op'] != 'connect']

    def file(self, data):
        p = self.work / ('f%d' % time.monotonic_ns())
        p.write_bytes(data if isinstance(data, bytes) else json.dumps(data).encode())
        return p

    # ---- pure ----
    def test_parse_search_keeps_apps_in_order_and_drops_others(self):
        body = search_body([app(10, 'Alpha'), app(11, 'Bundle', 'sub'), app(12, 'Beta\x01Two'), app(10, 'Dup'), app(0, 'Zero'),
                            app(1 << 28, 'Big'), app(13, ''), {'type': 'app', 'name': 'NoId'}, app(14, 'Gamma')])
        out = self.h('parse', self.file(body), 16)[0]
        self.assertEqual(out['rc'], 0)
        self.assertEqual([(r['appid'], r['name']) for r in out['results']], [(10, 'Alpha'), (12, 'Beta Two'), (14, 'Gamma')])

    def test_parse_search_caps_results_and_rejects_malformed(self):
        body = search_body([app(i, 'G%d' % i) for i in range(1, 30)])
        self.assertEqual(len(self.h('parse', self.file(body), 16)[0]['results']), 10)
        self.assertEqual(len(self.h('parse', self.file(body), 3)[0]['results']), 3)
        for bad in (b'', b'{', b'[]', b'{"items":{}}', b'{"items":[]} x', json.dumps(search_body([])).encode() + b'\0'):
            self.assertEqual(self.h('parse', self.file(bad), 10)[0]['rc'], PROTOCOL, bad)
        self.assertEqual(self.h('parse', self.file(search_body([])), 10)[0], {'op': 'parse', 'rc': 0, 'results': [], 'mem': 0})

    def test_text_clean_strips_html_entities_and_truncates_utf8_safely(self):
        html = '<p>Zażółć&nbsp;gęślą <b>jaźń</b>&amp; &lt;tag&gt; &#8482; &#x41;&#0; &bogus;</p>\n\n<br/>  koniec'
        self.assertEqual(self.h('clean', self.file(html.encode()), 400)[0]['text'],
                         'Zażółć gęślą jaźń & <tag> ™ A&#0; &bogus; koniec')
        long = ('ąę ' * 600).encode()
        out = self.h('clean', self.file(long), 1024)[0]
        self.assertLessEqual(out['len'], 1023)
        self.assertTrue(out['text'].endswith(ELLIPSIS))
        out['text'].encode('utf-8')   # valid UTF-8 (json decoded it)
        self.assertEqual(self.h('clean', self.file(b'\xff\xfeabc<unterminated'), 64)[0]['text'], '??abc')
        self.assertEqual(self.h('clean', self.file(b'abcdef'), 4)[0]['text'], ELLIPSIS)
        self.assertEqual(self.h('clean', self.file(b'abcdef'), 7)[0]['text'], 'abcdef')

    def test_details_parser(self):
        self.assertEqual(self.h('details', self.file(details(70, 'Gra <i>o</i> czymś')), 70)[0], {'op': 'details', 'rc': 0, 'text': 'Gra o czymś'})
        self.assertEqual(self.h('details', self.file(details(70, '   ')), 70)[0]['rc'], NOT_FOUND)
        self.assertEqual(self.h('details', self.file(details(70, '', success=False)), 70)[0]['rc'], NOT_FOUND)
        self.assertEqual(self.h('details', self.file(details(71, 'x')), 70)[0]['rc'], PROTOCOL)
        self.assertEqual(self.h('details', self.file(b'{"70":'), 70)[0]['rc'], PROTOCOL)

    def test_normalize_and_unique_exact_match(self):
        n = lambda t: self.h('norm', t)[0]['text']
        self.assertEqual(n('The Witcher® 3: Wild Hunt™'), 'thewitcher3wildhunt')
        self.assertEqual(n('Half-Life 2'), n('half life 2'))
        self.assertEqual(n('Assassin’s Creed'), n("Assassin's Creed"))
        self.assertEqual(n('Wiedźmin'), 'wiedźmin')
        m = lambda q, *names: self.h('match', q, *names, '--')[0]['index']
        self.assertEqual(m('Ori and the Will of the Wisps', 'Ori and the Blind Forest', 'Ori and the Will of the Wisps™'), 1)
        self.assertEqual(m('Portal', 'Portal 2', 'Portal Stories: Mel'), -1)        # no exact name
        self.assertEqual(m('Doom', 'DOOM', 'Doom'), -1)                              # two equal names: ambiguous
        self.assertEqual(m('', 'x'), -1)
        self.assertEqual(m('---', 'x'), -1)

    def test_term_from_folder_and_urlencode(self):
        t = lambda f: self.h('term', f)[0]['text']
        self.assertEqual(t('Ori_and_the_Will_of_the_Wisps'), 'Ori and the Will of the Wisps')
        self.assertEqual(t('Some.Game.v1.2 [GOG] (2019)'), 'Some Game v1 2')
        self.assertEqual(len(t('a' * 300).encode()), 128)
        self.assertEqual(self.h('encode', 'Zażółć & co/?')[0], {'op': 'encode', 'rc': 0, 'text': 'Za%C5%BC%C3%B3%C5%82%C4%87%20%26%20co%2F%3F'})

    # ---- protocol ----
    def test_search_request_is_pinned_and_parsed(self):
        s = FakeServer(self.certs, lambda req: response(200, search_body([app(1057090, 'Ori and the Will of the Wisps')])))
        out = self.h('search', '  Ori & Wisps ', server=s)[0]
        self.assertEqual(out['rc'], 0)
        self.assertEqual(out['results'], [{'appid': 1057090, 'name': 'Ori and the Will of the Wisps'}])
        req = s.requests[0]
        self.assertEqual((req.method, req.path, req.host), ('GET', '/api/storesearch/', 'store.steampowered.com'))
        self.assertEqual(req.pairs, [('term', 'Ori & Wisps'), ('l', 'english'), ('cc', 'US')])
        self.assertEqual(s.sni, ['store.steampowered.com'])
        self.assertNotIn('authorization', req.headers)
        self.assertNotIn('cookie', req.headers)

    def test_search_status_and_limits(self):
        for status, rc in ((429, ERROR), (503, ERROR), (404, PROTOCOL)):
            s = FakeServer(self.certs, lambda req, st=status: response(st, b'{}'))
            self.assertEqual(self.h('search', 'x', server=s)[0]['rc'], rc)
        big = b'{"items":[' + b'0,' * 140000 + b'0]}'
        s = FakeServer(self.certs, lambda req: response(200, big))
        self.assertEqual(self.h('search', 'x', server=s)[0]['rc'], LIMIT)
        self.assertEqual(self.h('search', '   ')[0]['rc'], PROTOCOL)                 # no IO
        self.assertEqual(self.h('search', 'a' * 129)[0]['rc'], PROTOCOL)
        s = FakeServer(self.certs, lambda req: response(200, b'{}'), leaf='wrong')
        self.assertEqual(self.h('search', 'x', server=s)[0]['rc'], CERT)

    def test_description_polish_then_english(self):
        def route(req):
            lang = dict(req.pairs).get('l')
            self.assertEqual(dict(req.pairs).get('filters'), 'basic')
            return response(200, details(220, '' if lang == 'polish' else 'English <b>text</b>'))
        s = FakeServer(self.certs, route)
        out = self.h('describe', 220, server=s)[0]
        self.assertEqual((out['rc'], out['text']), (0, 'English text'))
        self.assertEqual([dict(r.pairs)['l'] for r in s.requests], ['polish', 'english'])
        s = FakeServer(self.certs, lambda req: response(200, details(220, 'Po polsku')))
        self.assertEqual(self.h('describe', 220, server=s)[0]['text'], 'Po polsku')
        s = FakeServer(self.certs, lambda req: response(200, details(220, '', success=False)))
        self.assertEqual(self.h('describe', 220, server=s)[0]['rc'], NOT_FOUND)
        self.assertEqual(self.h('describe', 0)[0]['rc'], PROTOCOL)

    # ---- full descriptions (2026-10-30) ----
    def test_full_description_parser(self):
        def body(short, about=None, detailed=None, appid=70):
            data = {'short_description': short}
            if about is not None: data['about_the_game'] = about
            if detailed is not None: data['detailed_description'] = detailed
            return {str(appid): {'success': True, 'data': data}}
        out = self.h('fdetails', self.file(body('Krótko', '<h2>O grze</h2><p>Akapit<br>linia</p><ul><li>A</li><li>B</li></ul>')), 70)[0]
        self.assertEqual(out, {'op': 'fdetails', 'rc': 0, 'text': 'Krótko', 'full': 'O grze\n\nAkapit\nlinia\n\n– A\n– B', 'len': 33})
        out = self.h('fdetails', self.file(body('', '', '<p>Szczegóły</p>')), 70)[0]
        self.assertEqual((out['rc'], out['text'], out['full']), (0, '', 'Szczegóły'))          # detailed_description fallback
        self.assertEqual(self.h('fdetails', self.file(body(' ', '<img src=x>')), 70)[0]['rc'], NOT_FOUND)
        out = self.h('fdetails', self.file(body('x', '<p>' + 'ąę ' * 20000 + '</p>')), 70)[0]
        self.assertTrue(out['full'].endswith(ELLIPSIS)); self.assertLessEqual(out['len'], 16383)
        self.assertEqual(self.h('fdetails', self.file(body('x', 'y', appid=71)), 70)[0]['rc'], PROTOCOL)

    def test_full_description_request(self):
        def route(req):
            lang = dict(req.pairs).get('l')
            data = {'short_description': '', 'about_the_game': ''} if lang == 'polish' else {'short_description': 'S', 'about_the_game': '<p>Full</p>'}
            return response(200, {'220': {'success': True, 'data': data}})
        s = FakeServer(self.certs, route)
        out = self.h('fdescribe', 220, server=s)[0]
        self.assertEqual((out['rc'], out['text'], out['full'], out['mem']), (0, 'S', 'Full', 0))
        self.assertEqual([dict(r.pairs)['l'] for r in s.requests], ['polish', 'english'])

    def test_full_description_in_english_asks_english_only(self):
        """2026-11-02: the app in English asks l=english (no Polish request first)."""
        def route(req):
            lang = dict(req.pairs).get('l')
            return response(200, {'220': {'success': True, 'data': {'short_description': 'PL' if lang == 'polish' else 'EN',
                                                                    'about_the_game': '<p>x</p>'}}})
        s = FakeServer(self.certs, route)
        out = self.h('fdescribe_en', 220, server=s)[0]
        self.assertEqual((out['rc'], out['text']), (0, 'EN'))
        self.assertEqual([dict(r.pairs)['l'] for r in s.requests], ['english'])


if __name__ == '__main__':
    unittest.main()
