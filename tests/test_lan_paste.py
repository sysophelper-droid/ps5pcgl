"""One-time LAN page (src/lan_paste.c, GOG_DESIGN 1.4, docs/GOG.md): real sockets on loopback, the test is the phone.
Secret path token (404 without any hint), fixed pages that never echo the input, CSP / no-referrer / no-store / DENY
headers, header and body limits (431/413/411/417/408), 5 refused posts lock the page, TTL, the /24 peer filter, one
connection at a time, the port is free once the page is over, and nothing is printed by the module. ASan/UBSan; the
managed memory counter returns to 0."""
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from urllib.parse import quote

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ['lan_paste.c', 'net_platform.c', 'memory_budget.c', 'i18n.c', 'i18n_plural.c', 'i18n_parse.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
RUNNING, CHECKING, ACCEPTED, EXPIRED, LOCKED, FAILED, STOPPED = range(1, 8)
LOGIN = 'https://auth.gog.com/auth?client_id=46899977096215655&redirect_uri=x&response_type=code&layout=galaxy'
REDIRECT = 'https://embed.gog.com/on_login_success?origin=client&code=' + 'A1b2_-' * 21


def free_port_block(n=10):
    """First port of n consecutive free loopback ports."""
    for base in range(42000, 60000, 37):
        socks = []
        try:
            for i in range(n):
                s = socket.socket(); s.bind(('127.0.0.1', base + i)); socks.append(s)
            return base
        except OSError: pass
        finally:
            for s in socks: s.close()
    raise RuntimeError('no ports')


class Page:
    def __init__(self, exe):
        self.p = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=ENV)

    def cmd(self, *args):
        self.p.stdin.write(' '.join(map(str, args)) + '\n'); self.p.stdin.flush()
        return json.loads(self.p.stdout.readline())

    def close(self):
        self.p.stdin.write('quit\n'); self.p.stdin.flush(); out, err = self.p.communicate(timeout=30)
        return out, err


def request(port, raw, timeout=5, path=None):
    s = socket.create_connection(('127.0.0.1', port), timeout=timeout)
    try:
        if raw: s.sendall(raw)
        data = b''
        while True:
            try: part = s.recv(65536)
            except (socket.timeout, ConnectionResetError): break
            if not part: break
            data += part
        return data
    finally: s.close()


def parse(data):
    head, _, body = data.partition(b'\r\n\r\n')
    lines = head.decode().split('\r\n'); status = int(lines[0].split(' ')[1]) if lines and lines[0] else 0
    headers = {k.strip().lower(): v.strip() for k, _, v in (l.partition(':') for l in lines[1:])}
    return status, headers, body


def get(port, path): return parse(request(port, ('GET %s HTTP/1.1\r\nHost: x\r\n\r\n' % path).encode()))


def post(port, path, body, ctype='application/x-www-form-urlencoded', extra=''):
    if isinstance(body, str): body = body.encode()
    raw = ('POST %s HTTP/1.1\r\nHost: x\r\nContent-Type: %s\r\nContent-Length: %d\r\n%s\r\n' % (path, ctype, len(body), extra)).encode() + body
    return parse(request(port, raw, timeout=25))


class LanPasteTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = Path(cls.tmp.name); cls.exe = work / 'lan_paste_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-pthread', '-DLAN_PASTE_TEST=1', '-I', str(ROOT / 'src'),
                        str(ROOT / 'tests/lan_paste_harness.c'), *[str(ROOT / 'src' / f) for f in SOURCES], '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def start(self, ttl=0, read=0, anchor='-', verdicts=(), login=None, before=()):
        self.port0 = free_port_block(); page = Page(self.exe)
        page.cmd('config', '127.0.0.1', anchor, ttl, read, self.port0)
        for command in before: page.cmd(*command)
        if verdicts: page.cmd('verdicts', *verdicts)
        r = page.cmd('start', *([login] if login else []))
        self.assertEqual(r['rc'], 0, r)
        m = re.fullmatch(r'http://127\.0\.0\.1:(\d+)(/g/([A-Z2-7]{26}))', r['url']); self.assertTrue(m, r['url'])
        return page, int(m.group(1)), m.group(2)

    def finish(self, page):
        out, err = page.close()
        self.assertEqual(err, '')   # the module prints nothing (no sanitizer report either)
        self.assertEqual(json.loads(out.splitlines()[-1]), {'memory_current': 0})

    def assert_closed(self, port):
        with self.assertRaises(OSError): socket.create_connection(('127.0.0.1', port), timeout=1).close()

    def assert_safe_headers(self, h):
        self.assertEqual(h['content-security-policy'], "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'")
        self.assertEqual((h['referrer-policy'], h['cache-control'], h['x-frame-options'], h['connection']), ('no-referrer', 'no-store', 'DENY', 'close'))

    def test_get_page_secret_path_and_headers(self):
        page, port, path = self.start(login=LOGIN)
        st, h, body = get(port, path)
        self.assertEqual(st, 200); self.assert_safe_headers(h); self.assertEqual(int(h['content-length']), len(body))
        text = body.decode()
        self.assertLessEqual(len(body), 4096)
        self.assertIn('href="https://auth.gog.com/auth?client_id=46899977096215655&amp;redirect_uri=x&amp;response_type=code&amp;layout=galaxy"', text)
        self.assertIn('rel="noreferrer noopener"', text); self.assertIn('Wyślij do konsoli', text); self.assertIn('name="v"', text)
        self.assertNotIn(path[3:], text)                 # the token is not repeated in the page (the form posts to itself)
        self.assertNotIn('<script', text.lower())
        wrong = path[:-1] + ('A' if path[-1] != 'A' else 'B')
        for p in [wrong, path[:-1], path + 'A', '/g/', '/', '/favicon.ico', path.lower()]:
            st, h, body = get(port, p); self.assertEqual((st, body), (404, b''), p); self.assert_safe_headers(h)
        st, _, body = parse(request(port, ('DELETE %s HTTP/1.1\r\n\r\n' % path).encode())); self.assertEqual((st, body), (405, b''))
        st, _, _ = parse(request(port, b'GARBAGE\r\n\r\n')); self.assertEqual(st, 400)
        s = page.cmd('stats'); self.assertEqual((s['bad_token'], s['port']), (5, port))
        self.assertEqual(page.cmd('state')['state'], RUNNING)
        page.cmd('stop'); self.assert_closed(port); self.finish(page)

    def test_post_accepted_closes_page_and_frees_port(self):
        page, port, path = self.start(verdicts=[0])
        st, h, body = post(port, path, 'v=' + quote(REDIRECT, safe='') + '&x=1')
        self.assertEqual(st, 200); self.assert_safe_headers(h); self.assertIn('Gotowe', body.decode())
        c = page.cmd('checks'); self.assertEqual((c['count'], c['last']), (1, REDIRECT))   # decoded field v
        self.assertEqual(page.cmd('state')['state'], ACCEPTED)
        time.sleep(0.3); self.assert_closed(port)
        s = page.cmd('stats'); self.assertEqual((s['bad_posts'], s['rejected']), (0, 0))
        page.cmd('stop'); self.finish(page)

    def test_refused_posts_lock_the_page_without_echo(self):
        page, port, path = self.start(verdicts=[1, 2, 3])
        marker = '<script>alert(1)</script>ZZMARK'
        st, _, body = post(port, path, 'v=' + quote(marker)); self.assertEqual(st, 200)
        self.assertIn('Kod odrzucony', body.decode()); self.assertNotIn(b'ZZMARK', body); self.assertNotIn(b'<script', body)
        st, _, body = post(port, path, 'v=' + quote('https://evil.example/?code=x')); self.assertIn('To nie jest adres z logowania GOG', body.decode())
        st, _, body = post(port, path, 'v=later'); self.assertIn('Sprawdź ekran konsoli', body.decode())    # not counted
        st, _, body = post(port, path, 'w=1'); self.assertIn('To nie jest adres', body.decode())          # no field v
        st, _, body = post(port, path, 'v=x', ctype='text/plain'); self.assertEqual((st, body), (415, b''))
        self.assertEqual(page.cmd('state')['state'], RUNNING)
        st, _, body = post(port, path, 'v=%zz'); self.assertIn('To nie jest adres', body.decode())        # 5th refused post
        self.assertIn(page.cmd('state')['state'], (LOCKED,))
        time.sleep(0.3); self.assert_closed(port)
        s = page.cmd('stats'); self.assertEqual((s['bad_posts'], s['rejected']), (5, 1))
        self.assertEqual(page.cmd('checks')['count'], 3)                          # only well-formed posts reach the check
        page.cmd('stop'); self.finish(page)

    def test_limits_and_slow_client(self):
        page, port, path = self.start(read=400)
        st, _, _ = parse(request(port, ('GET %s HTTP/1.1\r\nX: %s\r\n\r\n' % (path, 'a' * 5000)).encode())); self.assertEqual(st, 431)
        st, _, body = post(port, path, 'v=' + 'a' * 2100); self.assertEqual((st, body), (413, b''))
        raw = ('POST %s HTTP/1.1\r\nTransfer-Encoding: chunked\r\nContent-Type: application/x-www-form-urlencoded\r\n\r\n3\r\nv=a\r\n0\r\n\r\n' % path).encode()
        self.assertEqual(parse(request(port, raw))[0], 411)
        st, _, _ = post(port, path, 'v=a', extra='Expect: 100-continue\r\n'); self.assertEqual(st, 417)
        t = time.monotonic(); st, _, _ = parse(request(port, b'GET /g/')); self.assertEqual(st, 408); self.assertLess(time.monotonic() - t, 3)
        # one connection at a time: an idle client delays, never blocks, the next one
        idle = socket.create_connection(('127.0.0.1', port)); t = time.monotonic()
        st, _, _ = get(port, path); idle.close(); self.assertEqual(st, 200); self.assertGreaterEqual(time.monotonic() - t, 0.3)
        s = page.cmd('stats'); self.assertGreaterEqual(s['oversized'], 5)
        self.assertEqual(page.cmd('state')['state'], RUNNING)
        page.cmd('stop'); self.finish(page)

    def test_ttl_expiry_and_connection_cap(self):
        page, port, path = self.start(ttl=600)
        time.sleep(1.0); self.assertEqual(page.cmd('state')['state'], EXPIRED); self.assert_closed(port)
        page.cmd('stop'); self.finish(page)
        page, port, path = self.start()
        for _ in range(30): get(port, '/x')
        time.sleep(0.3); self.assertEqual(page.cmd('state')['state'], LOCKED); self.assert_closed(port)
        page.cmd('stop'); self.finish(page)

    def test_peers_outside_the_subnet_get_nothing(self):
        page, port, path = self.start(anchor='10.0.0.7')
        self.assertEqual(request(port, ('GET %s HTTP/1.1\r\n\r\n' % path).encode()), b'')
        s = page.cmd('stats'); self.assertEqual((s['refused'], s['connections']), (1, 1))
        page.cmd('stop'); self.finish(page)

    def test_stop_cancels_a_check_in_flight_and_ports_and_arguments(self):
        page, port, path = self.start(verdicts=[9])
        s = socket.create_connection(('127.0.0.1', port), timeout=5)
        s.sendall(('POST %s HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: 3\r\n\r\nv=a' % path).encode())
        time.sleep(0.3); self.assertEqual(page.cmd('state')['state'], CHECKING)
        t = time.monotonic(); page.cmd('stop'); self.assertLess(time.monotonic() - t, 3); s.close(); self.assert_closed(port)
        self.finish(page)
        # the first port busy: the next one; every port busy: EADDRINUSE; tokens differ per start
        base = free_port_block(); busy = socket.socket(); busy.bind(('127.0.0.1', base)); busy.listen(1)
        page = Page(self.exe); page.cmd('config', '127.0.0.1', '-', 0, 0, base)
        a = page.cmd('start'); self.assertEqual(a['rc'], 0); self.assertIn(':%d/g/' % (base + 1), a['url']); page.cmd('stop')
        b = page.cmd('start'); self.assertNotEqual(a['url'], b['url']); page.cmd('stop')
        socks = [busy]
        for i in range(1, 10):
            x = socket.socket(); x.bind(('127.0.0.1', base + i)); x.listen(1); socks.append(x)
        r = page.cmd('start'); self.assertEqual((r['rc'], r['url']), (-1, '')); self.assertEqual(r['errno'], 48 if sys.platform == 'darwin' else 98)
        for x in socks: x.close()
        r = page.cmd('start', 'http://plain.example/'); self.assertEqual((r['rc'], r['errno']), (-1, 22))
        page.cmd('config', '8.8.8.8', '-', 0, 0, base); r = page.cmd('start'); self.assertEqual(r['rc'], -1)   # not a private address
        self.finish(page)

    # --- languages (docs/I18N.md; design 2.6 item 5, R10) ------------------------------------------------------------
    HARNESS_LOGIN = 'https://auth.gog.com/auth?client_id=1&amp;redirect_uri=x&amp;response_type=code&amp;layout=galaxy'
    PL_HEAD = ('<!doctype html><html lang="pl"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">'
               '<title>PS5 PC Game Launcher</title><style>body{font-family:sans-serif;margin:24px;max-width:560px;background:#111;color:#eee}'
               'a.b,button{display:block;width:100%;padding:14px;margin:12px 0;font-size:18px;text-align:center;border-radius:8px;border:0;'
               'background:#7a3ff2;color:#fff;text-decoration:none}textarea{width:100%;height:110px;font-size:15px;box-sizing:border-box}'
               '.w{color:#fc6}.m{color:#aaa;font-size:14px}</style></head><body><h2>Logowanie GOG na PS5</h2>')
    PL_FORM_A = ('<p>1. Wybierz przycisk poniżej i zaloguj się w GOG (otworzy się nowa karta).</p><a class="b" target="_blank" '
                 'rel="noreferrer noopener" href="')
    PL_FORM_B = ('">Zaloguj w GOG</a><p>2. Po zalogowaniu skopiuj adres strony z paska przeglądarki (zaczyna się od '
                 'https://embed.gog.com/on_login_success), wróć do tej karty i wklej go poniżej.</p><form method="post">'
                 '<textarea name="v" maxlength="2000" autocomplete="off" placeholder="Adres po zalogowaniu (albo sam kod)"></textarea>'
                 '<button type="submit">Wyślij do konsoli</button></form><p class="m">Strona działa tylko w Twojej sieci domowej przez kilka minut. '
                 'Nie używaj jej w sieci publicznej — wtedy wybierz na konsoli »Zaloguj kodem…«.</p></body></html>')

    def test_polish_pages_are_byte_identical_to_the_fixed_pages_before_i18n(self):
        page, port, path = self.start(verdicts=[1, 0])
        st, _, body = get(port, path)
        self.assertEqual(body.decode(), self.PL_HEAD + self.PL_FORM_A + self.HARNESS_LOGIN + self.PL_FORM_B)
        st, _, body = post(port, path, 'v=x')
        self.assertEqual(body.decode(), self.PL_HEAD + '<p class="w">Kod odrzucony — zaloguj się jeszcze raz i wklej nowy adres.</p>' +
                         self.PL_FORM_A + self.HARNESS_LOGIN + self.PL_FORM_B)
        st, _, body = post(port, path, 'v=y')
        self.assertEqual(body.decode(), self.PL_HEAD + '<p>Gotowe — możesz zamknąć tę kartę. Konsola łączy się z kontem GOG.</p></body></html>')
        self.finish(page)

    def test_english_page_follows_the_ui_language_and_escapes_its_texts(self):
        page, port, path = self.start(verdicts=[1, 3, 0], before=[('lang', 'en')])
        st, _, body = get(port, path); text = body.decode()
        self.assertEqual(st, 200); self.assertLessEqual(len(body), 4096)
        self.assertIn('<html lang="en">', text); self.assertIn('<h2>GOG sign-in on PS5</h2>', text)
        self.assertIn('copy the page address from the browser&#39;s address bar', text)   # apostrophe escaped
        self.assertIn('(it starts with https://embed.gog.com/on_login_success)', text)
        self.assertIn('placeholder="Address after signing in (or just the code)"', text); self.assertIn('>Send to console</button>', text)
        self.assertIn('href="' + self.HARNESS_LOGIN + '"', text)
        self.assertNotIn("'", text.split('</style>')[1])   # no raw apostrophe in any text
        self.assertFalse(re.search('[ąćęłńóśźż]', text), text)
        st, _, body = post(port, path, 'v=x'); self.assertIn('Code rejected — sign in again', body.decode())
        st, _, body = post(port, path, 'v=y'); self.assertIn('Check the console screen.', body.decode())
        st, _, body = post(port, path, 'v=z'); self.assertIn('<p>Done — you can close this tab.', body.decode())
        self.finish(page)

    def test_malicious_translation_never_reaches_the_page(self):
        # A community file that rewrites every LAN text (R10): lan.* are protected (skipped by the parser) and the page uses
        # only the built-in tables; an external language shows English.
        page, port, path = self.start(verdicts=[0], before=[('external',)])
        st, _, body = get(port, path); text = body.decode()
        self.assertNotIn('EVIL', text); self.assertNotIn('evil', text)
        self.assertIn('<html lang="en">', text); self.assertIn('<h2>GOG sign-in on PS5</h2>', text)
        st, _, body = post(port, path, 'v=x'); self.assertNotIn(b'EVIL', body); self.assertIn('Done', body.decode())
        self.finish(page)
        probe = Page(self.exe); r = probe.cmd('external'); self.assertEqual((r['rc'], r['protected'], r['keys']), (0, 6, 1)); self.finish(probe)

    def test_html_escaping_of_page_texts(self):
        page = Page(self.exe)
        self.assertEqual(page.cmd('escape', '<script>"a"&\'b\'</script>')['out'], '&lt;script&gt;&quot;a&quot;&amp;&#39;b&#39;&lt;/script&gt;')
        self.assertEqual(page.cmd('escape', 'Zażółć—»«…')['out'], 'Zażółć—»«…')
        self.assertEqual(page.cmd('escape', '&' * 60)['n'], 0)   # 300 bytes do not fit 256: refused, never cut
        self.finish(page)


if __name__ == '__main__':
    unittest.main()
