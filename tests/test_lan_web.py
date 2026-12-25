"""Network access (src/lan_web.c, docs/LAN_ACCESS.md): real sockets on loopback, the test is the browser, temporary folders
are the drives. HTTP parser fuzz-ish cases and limits, Host check, pairing code + lockout, cookie (HttpOnly, SameSite=Strict)
and CSRF token, path validation, streamed uploads (short / oversized body, free-space refusal, .pcgl-part), "Dodaj jako grę
lokalną" (rename into the local games root + rescan), the server stop (port free, upload dropped). ASan/UBSan; the managed
memory counter returns to 0 and the module prints nothing."""
import json
import os
from pathlib import Path
import re
import select
import socket
import struct
import subprocess
import tempfile
import time
import unittest
from scripts import lan_assets
from urllib.parse import quote

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ['lan_web.c', 'lan_ftp.c', 'lan_fs.c', 'lan_paste.c', 'net_platform.c', 'memory_budget.c', 'i18n.c', 'i18n_plural.c', 'i18n_parse.c', 'storage_targets.c',
           'local_games.c', 'local_batch.c', 'pe_image.c', 'app_paths.c', 'private_store.c', 'settings_platform.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
RUNNING, FAILED, STOPPED = 1, 2, 3
SPACE_FAULT, READDIR_FAULT, STAT_FAULT, BEFORE_FILE, IN_WALK = 1, 2, 4, 8, 16
COARSE_META, UNLINK_FAULT, FAT_META = 32, 64, 128


def free_port_block(n=10):
    for base in range(43000, 61000, 41):
        socks = []
        try:
            for i in range(n):
                s = socket.socket(); socks.append(s); s.bind(('127.0.0.1', base + i))
            return base
        except OSError: pass
        finally:
            for s in socks: s.close()
    raise RuntimeError('no ports')


class Server:
    def __init__(self, exe):
        self.p = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=ENV)

    def cmd(self, *args):
        self.p.stdin.write(' '.join(map(str, args)) + '\n'); self.p.stdin.flush()
        if not select.select([self.p.stdout], [], [], 5)[0]:
            raise TimeoutError('LAN harness did not finish ' + args[0])
        return json.loads(self.p.stdout.readline())

    def close(self):
        self.p.stdin.write('quit\n'); self.p.stdin.flush(); return self.p.communicate(timeout=30)

    def abort(self):
        if self.p.poll() is None: self.p.kill()
        self.p.communicate(timeout=10)


def raw(port, data, timeout=5, chunks=None, pause=0):
    s = socket.create_connection(('127.0.0.1', port), timeout=timeout)
    try:
        if data: s.sendall(data)
        for c in chunks or []:
            time.sleep(pause); s.sendall(c)
        out = b''
        while True:
            try: part = s.recv(65536)
            except (socket.timeout, ConnectionResetError): break
            if not part: break
            out += part
        return out
    finally: s.close()


def parse(data):
    head, _, body = data.partition(b'\r\n\r\n')
    lines = head.decode('latin-1').split('\r\n'); status = int(lines[0].split(' ')[1]) if lines and lines[0] else 0
    headers = {}
    for l in lines[1:]:
        k, _, v = l.partition(':'); headers.setdefault(k.strip().lower(), v.strip())
    return status, headers, body


class LanWebTests(unittest.TestCase):
    accepts_zero_links = False

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = Path(cls.tmp.name); cls.exe = work / 'lan_web_asan'
        lan_assets.generate(work)
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-pthread', '-DLAN_WEB_TEST=1', *getattr(cls, 'fs_flags', ()), '-I', str(work), '-I', str(ROOT / 'src'),
                        str(ROOT / 'tests/lan_web_harness.c'), *[str(ROOT / 'src' / f) for f in SOURCES], '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(); d = Path(self.dir.name).resolve()
        self.data = d / 'data'; self.mnt = d / 'mnt'; self.private = self.data / 'ps5pcgamelauncher'; self.local = self.private / 'local'
        for p in (self.local, self.mnt / 'usb0'): p.mkdir(parents=True)
        self.usb = self.mnt / 'usb0'

    def tearDown(self): self.dir.cleanup()

    def start(self, read=0, idle=0, lock=0, slack=0, anchor='-', lang='pl', games=0, reserve=0, paths=True, grace=0, entries=0):
        self.port0 = free_port_block(); srv = Server(self.exe)
        self.addCleanup(srv.abort)
        srv.cmd('config', '127.0.0.1', anchor, read, idle, lock, self.port0, slack)
        srv.cmd('roots', self.data, self.mnt)
        srv.cmd('paths', self.private if paths else '-', self.local if paths else '-')
        srv.cmd('reserve', reserve); srv.cmd('games', games)
        srv.cmd('faults', 0, grace, entries)
        r = srv.cmd('start', lang); self.assertEqual(r['rc'], 0, r)
        m = re.fullmatch(r'http://127\.0\.0\.1:(\d+)/', r['url']); self.assertTrue(m, r['url'])
        self.port = int(m.group(1)); self.host = '127.0.0.1:%d' % self.port; self.code = r['code']
        self.assertRegex(self.code, r'^\d{6}$')
        self.cookie = None; self.token = None
        return srv

    def test_local_steam_files_import_and_direct_upload(self):
        srv = self.start()
        self.login()
        self.assertEqual(self.folder(16, 'Local', 3)[0], 201)
        for path in ('Game.exe', 'steam_appid.txt', 'steam_settings/config.ini'):
            self.assertEqual(self.upload(16, 'Local', path, b'MZ')[0], 201)
        self.assertEqual(self.add(16, 'Local')[0], 200)
        for path in ('bin/steam_appid.txt', 'bin/steam_settings/config.ini'):
            url = '/api/game?d=16&p=' + quote('Local/' + path, safe='')
            self.assertEqual(self.req('PUT', url, b'data')[0], 201)
            self.assertEqual((self.usb / 'Games/Local' / path).read_bytes(), b'data')
        srv.cmd('stop'); self.finish(srv)

    def test_browse_and_add_to_existing_games(self):
        m2 = self.mnt / 'ext1'
        for root in (self.usb, m2):
            (root / 'gAmEs/Zażółć & Go/bin').mkdir(parents=True)
            (root / 'gAmEs/Zażółć & Go/bin/game.exe').write_bytes(b'old')
        srv = self.start()
        def listing(drive, path='', tree='Games', offset=0, **kwargs):
            return self.req('GET', f'/api/list?d={drive}&t={tree}&offset={offset}&p={quote(path, safe="")}', **kwargs)
        def put(drive, path, data=b'1', **kwargs):
            return self.req('PUT', f'/api/game?d={drive}&p={quote(path, safe="")}', data, **kwargs)[0]
        payload = os.urandom(600 * 1024)
        self.assertEqual(listing(33)[0], 401)
        self.login()
        self.assertEqual(listing(16, csrf=False)[0], 403)
        self.assertEqual(put(33, 'Zażółć & Go/bad.bin', csrf=False), 403)
        self.assertEqual([x['id'] for x in self.state()['drives']], [1, 16, 33])
        for drive, root in ((16, self.usb), (33, m2)):
            self.assertEqual(json.loads(listing(drive)[2])['entries'], [{'name': 'Zażółć & Go', 'dir': True}])
            self.assertEqual(json.loads(listing(drive, tree='ps5pcgl-import')[2])['entries'], [])
            self.assertFalse((root / 'ps5pcgl-import').exists())
            self.assertEqual(json.loads(listing(drive, 'Zażółć & Go/bin')[2])['entries'], [{'name': 'game.exe', 'size': 3}])
            self.assertEqual(put(drive, 'Zażółć & Go/bin/game.exe'), 409)
            self.assertEqual(put(drive, 'Zażółć & Go/bin/mods/new.bin', payload), 201)
            self.assertEqual((root / 'gAmEs/Zażółć & Go/bin/mods/new.bin').read_bytes(), payload)
            self.assertEqual((root / 'gAmEs/Zażółć & Go/bin/game.exe').read_bytes(), b'old')
            self.assertEqual(list((root / 'ps5pcgl-import').iterdir()), [])
            self.assertEqual(self.folder(drive, f'New{drive}')[0], 201)
            self.assertEqual(self.upload(drive, f'New{drive}', 'x/title.exe', b'MZ')[0], 201)
            self.assertEqual(json.loads(listing(drive, f'New{drive}/x', 'ps5pcgl-import')[2])['entries'],
                             [{'name': 'title.exe', 'size': 2}])
            self.assertEqual(self.add(drive, f'New{drive}')[0], 200)
            self.assertTrue((root / f'gAmEs/New{drive}/x/title.exe').is_file())
        for path in ('../outside', '/absolute', 'x/.private', 'x//x', 'x/../../file'):
            self.assertEqual(listing(16, path)[0], 400)
            self.assertEqual(put(16, path), 400)
        for path in ('new.exe', 'New16/file.pcgl-part', 'New16/CON.exe', 'ps5steam/bad.bin'):
            self.assertEqual(put(16, path), 400)
        self.assertEqual(put(16, 'Ghost/game.exe'), 404)
        self.assertFalse((self.usb / 'gAmEs/Ghost').exists())
        self.assertEqual(listing(16, tree='other')[0], 400)
        link = self.usb / 'gAmEs/New16/link'
        link.symlink_to(self.private)
        self.assertNotEqual(put(16, 'New16/link/escaped'), 201)
        self.assertFalse((self.private / 'escaped').exists())
        self.assertEqual(listing(16, 'New16/link')[0], 404)
        self.assertNotIn(b'link', listing(16, 'New16')[2])
        for i in range(265):
            (self.usb / 'gAmEs/New16' / f'f{i}').touch()
        page = json.loads(listing(16, 'New16')[2])
        self.assertTrue(page['next'])
        more = json.loads(listing(16, 'New16', offset=page['next'])[2])
        self.assertEqual(len({x['name'] for x in page['entries'] + more['entries']}), 266)
        self.assertFalse(more['next'])
        m2.rename(self.mnt / 'unplugged')
        self.assertEqual(listing(33)[0], 404)
        self.assertEqual(put(33, 'New33/other'), 404)
        self.assertEqual([x['id'] for x in self.state()['drives']], [1, 16])
        srv.cmd('stop'); self.finish(srv)

    def test_theme_follows_console_with_same_session_and_local_assets(self):
        srv = self.start()
        self.login()
        css = self.req('GET', '/app.css')[2].decode()
        for theme, accent in enumerate(('7eccef', '32bbff', 'd09aff', 'ffda88')):
            srv.cmd('theme', theme)
            self.assertIn(f'data-theme="{theme}"', self.req('GET', '/')[2].decode())
            self.assertEqual(json.loads(self.req('GET', '/theme')[2]), theme)
            self.assertRegex(css, rf'\[data-theme="{theme}"\]\{{[^}}]*--accent:#{accent};')
            self.assertEqual(self.req('GET', '/api/session')[0], 200)
        srv.cmd('theme', 255)
        self.assertEqual(json.loads(self.req('GET', '/theme')[2]), 0)
        for url, mime in [('/app.css', 'text/css'), ('/title.ttf', 'font/ttf'),
                          ('/body.ttf', 'font/ttf'), ('/forest.jpg', 'image/jpeg')]:
            st, headers, body = self.req('GET', url)
            self.assertEqual(st, 200)
            self.assertTrue(headers['content-type'].startswith(mime))
            self.assertGreater(len(body), 1000)
            self.assertNotIn('unsafe-inline', headers['content-security-policy'])
        srv.cmd('stop'); self.finish(srv)

    def test_expect_continue_after_authentication_and_preflight(self):
        srv = self.start()
        self.login()
        self.assertEqual(self.folder(16, 'Expect')[0], 201)
        uri = '/api/file?d=16&f=Expect&p=game.exe'
        for headers, status in [({'Expect': '100-continue'}, 401), ({'Expect': 'other'}, 417)]:
            self.assertEqual(self.req('PUT', uri, headers=headers, auth=False)[0], status)
        with socket.create_connection(('127.0.0.1', self.port), timeout=5) as s:
            s.sendall((f'PUT {uri} HTTP/1.1\r\nHost: {self.host}\r\nCookie: pcgl={self.cookie}\r\n'
                       f'X-PCGL-Token: {self.token}\r\nContent-Length: 3\r\nExpect: 100-continue\r\n\r\n').encode())
            self.assertEqual(s.recv(25, socket.MSG_WAITALL), b'HTTP/1.1 100 Continue\r\n\r\n')
            s.sendall(b'MZ!')
            self.assertEqual(self.receive(s)[0], 201)
        self.assertEqual((self.usb / 'ps5pcgl-import/Expect/game.exe').read_bytes(), b'MZ!')
        srv.cmd('stop'); self.finish(srv)

    def test_game_destination_rechecked_before_publication(self):
        game = self.local / 'Game'
        game.mkdir()
        srv = self.start()
        self.login()
        srv.cmd('faults', BEFORE_FILE, 0, 0)
        with self.pending('PUT', '/api/game?d=1&p=Game%2Fmod.bin', b'data') as sock:
            self.until(lambda: srv.cmd('waiting')['waiting'] == BEFORE_FILE)
            game.rename(self.local / 'old')
            game.mkdir()
            srv.cmd('faults', 0, 0, 0)
            self.assertNotEqual(self.receive(sock)[0], 201)
        self.assertEqual(list(self.local.rglob('mod.bin')), [])
        self.assertEqual(list((self.private / 'ps5pcgl-import').iterdir()), [])
        srv.cmd('stop'); self.finish(srv)

    def test_file_link_counts(self):
        srv = Server(self.exe)
        self.addCleanup(srv.abort)
        self.assertEqual(srv.cmd('links'), [self.accepts_zero_links, 1, 0])
        self.finish(srv)

    def test_import_diagnostics_are_read_only_and_report_the_failed_stage(self):
        srv = Server(self.exe)
        self.addCleanup(srv.abort)
        srv.cmd('roots', self.data, self.mnt)
        srv.cmd('paths', self.private, self.local)
        self.assertEqual(srv.cmd('probe', 1), {})
        self.assertEqual(srv.cmd('probe', 0), {str(base + i): 0 for base in (100, 110) for i in range(6)})
        srv.cmd('paths', self.private / 'missing', self.local)
        result = srv.cmd('probe', 0)
        self.assertNotEqual(result['103'], 0)
        self.assertNotIn('104', result)
        self.assertEqual((result['105'], result['114'], result['115']), (0, 0, 0))
        self.assertEqual(list(self.usb.iterdir()), [])
        self.assertEqual(list(self.private.iterdir()), [self.local])
        for i in range(6): (self.usb / f'entry{i}').touch()
        self.assertEqual(srv.cmd('probe', 0)['115'], 0)
        self.finish(srv)

    def finish(self, srv):
        out, err = srv.close()
        self.assertEqual(err, '')
        self.assertEqual(json.loads(out.splitlines()[-1]), {'memory_current': 0})

    def req(self, method, path, body=b'', headers=None, host=None, auth=True, csrf=True, timeout=10):
        h = {'Host': host or self.host}
        if auth and self.cookie: h['Cookie'] = 'other=1; pcgl=' + self.cookie
        if csrf and self.token: h['X-PCGL-Token'] = self.token
        if method in ('POST', 'PUT') or body: h['Content-Length'] = str(len(body))
        h.update(headers or {})
        data = ('%s %s HTTP/1.1\r\n' % (method, path) + ''.join('%s: %s\r\n' % kv for kv in h.items()) + '\r\n').encode() + body
        return parse(raw(self.port, data, timeout=timeout))

    def login(self, code=None):
        st, h, body = self.req('POST', '/api/login', ('code=%s' % (code or self.code)).encode(),
                               {'Content-Type': 'application/x-www-form-urlencoded'}, auth=False, csrf=False)
        if st == 200:
            m = re.fullmatch(r'pcgl=([0-9a-f]{32}); Path=/; HttpOnly; SameSite=Strict', h['set-cookie']); self.assertTrue(m, h)
            self.cookie = m.group(1); self.token = json.loads(body)['token']; self.assertRegex(self.token, r'^[0-9a-f]{32}$')
        return st, h, body

    def state(self):
        st, _, body = self.req('GET', '/api/state'); self.assertEqual(st, 200, body); return json.loads(body)

    def drive(self, state, drive_id): return next(d for d in state['drives'] if d['id'] == drive_id)

    def folder(self, drive, name, n=1, **kwargs):
        return self.req('POST', '/api/folder?d=%d&f=%s&n=%d' % (drive, quote(name, safe=''), n), **kwargs)

    def add(self, drive, name):
        return self.req('POST', '/api/add?d=%d&f=%s' % (drive, quote(name, safe='')))

    def pending(self, method, path, body=b'', length=None):
        s = socket.create_connection(('127.0.0.1', self.port), timeout=5)
        s.sendall(('%s %s HTTP/1.1\r\nHost: %s\r\nCookie: pcgl=%s\r\nX-PCGL-Token: %s\r\nContent-Length: %d\r\n\r\n' %
                   (method, path, self.host, self.cookie, self.token, len(body) if length is None else length)).encode() + body)
        return s

    def until(self, probe):
        for _ in range(150):
            if probe(): return
            time.sleep(0.01)
        self.fail('expected server state')

    @staticmethod
    def receive(sock):
        data = b''
        while True:
            try: chunk = sock.recv(65536)
            except ConnectionResetError: break
            if not chunk: break
            data += chunk
        return parse(data)

    def test_page_script_headers_and_language(self):
        srv = self.start()
        st, h, body = self.req('GET', '/', auth=False)
        self.assertEqual(st, 200); self.assertEqual(int(h['content-length']), len(body)); text = body.decode()
        self.assertIn('lang="pl"', text); self.assertIn('Dodaj jako grę lokalną', text); self.assertIn('HTTP bez szyfrowania', text)
        self.assertNotIn(self.code, text)
        self.assertIn('<script src="/app.js"></script>', text); self.assertEqual(text.lower().count('<script'), 1)
        csp = h['content-security-policy']
        self.assertIn("script-src 'self'", csp); self.assertIn("default-src 'none'", csp); self.assertNotIn('unsafe-inline\'; connect', csp.replace("style-src 'unsafe-inline'", ''))
        self.assertEqual((h['x-frame-options'], h['cache-control'], h['referrer-policy'], h['connection'], h['x-content-type-options']),
                         ('DENY', 'no-store', 'no-referrer', 'close', 'nosniff'))
        st, h2, body = self.req('GET', '/', headers={'Accept-Language': 'en-US,en;q=0.9,pl;q=0.8'})
        self.assertIn('lang="en"', body.decode()); self.assertIn('Add as a local game', body.decode())
        st, _, body = self.req('GET', '/', headers={'Accept-Language': 'de-DE, pl;q=0.5'}); self.assertIn('lang="pl"', body.decode())
        st, _, body = self.req('GET', '/', headers={'Accept-Language': 'fr'}); self.assertIn('lang="pl"', body.decode())   # the app's language
        st, h, js = self.req('GET', '/app.js')
        self.assertEqual(st, 200); self.assertTrue(h['content-type'].startswith('text/javascript'))
        self.assertNotIn(b'innerHTML', js); self.assertNotIn(b'eval(', js)
        self.assertIn(b'X-PCGL-Token', js); self.assertIn(b'sessionStorage', js)
        for p in ['/index.html', '/api', '/api/', '/../etc/passwd', '/favicon.ico']:
            st, _, _ = self.req('GET', p); self.assertIn(st, (401, 404), p)
        self.assertEqual(self.req('POST', '/')[0], 405)
        self.assertEqual(self.req('DELETE', '/app.js')[0], 405)
        srv.cmd('stop'); self.finish(srv)

    def test_parser_fuzzish_and_limits(self):
        srv = self.start(read=800)
        H = self.host.encode()
        cases = [
            (b'GARBAGE\r\n\r\n', 400), (b'GET / HTTP/1.1\r\n\r\n', 400),                       # no Host
            (b'GET / HTTP/2.0\r\nHost: ' + H + b'\r\n\r\n', 400), (b'get / HTTP/1.1\r\nHost: ' + H + b'\r\n\r\n', 400),
            (b'GET  / HTTP/1.1\r\nHost: ' + H + b'\r\n\r\n', 400), (b'GET * HTTP/1.1\r\nHost: ' + H + b'\r\n\r\n', 400),
            (b'GET /\x01 HTTP/1.1\r\nHost: ' + H + b'\r\n\r\n', 400), (b'GET / HTTP/1.1\nHost: ' + H + b'\r\n\r\n', 400),
            (b'GET / HTTP/1.1\r\nHost: ' + H + b'\r\n folded\r\n\r\n', 400), (b'GET / HTTP/1.1\r\nHost: ' + H + b'\r\nNoColon\r\n\r\n', 400),
            (b'GET / HTTP/1.1\r\nHost: ' + H + b'\r\nBad Name: x\r\n\r\n', 400), (b'GET / HTTP/1.1\r\nHost: ' + H + b'\r\nX: a\x00b\r\n\r\n', 400),
            (b'GET / HTTP/1.1\r\nHost: ' + H + b'\r\nHost: ' + H + b'\r\n\r\n', 400),
            (b'GET / HTTP/1.1\r\nHost: evil.example:80\r\n\r\n', 421), (b'GET / HTTP/1.1\r\nHost: ' + H + b'x\r\n\r\n', 421),
            (b'GET /' + b'a' * 2100 + b' HTTP/1.1\r\nHost: ' + H + b'\r\n\r\n', 414),
            (b'GET / HTTP/1.1\r\nHost: ' + H + b'\r\n' + b'X-A: b\r\n' * 60 + b'\r\n', 431),
            (b'GET / HTTP/1.1\r\nHost: ' + H + b'\r\nX-Big: ' + b'a' * 9000 + b'\r\n\r\n', 431),
            (b'POST /api/login HTTP/1.1\r\nHost: ' + H + b'\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n', 501),
            (b'POST /api/login HTTP/1.1\r\nHost: ' + H + b'\r\nExpect: 100-continue\r\nContent-Length: 4\r\n\r\n', 417),
            (b'POST /api/login HTTP/1.1\r\nHost: ' + H + b'\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\nx', 400),
            (b'POST /api/login HTTP/1.1\r\nHost: ' + H + b'\r\nContent-Length: -1\r\n\r\n', 400),
            (b'POST /api/login HTTP/1.1\r\nHost: ' + H + b'\r\nContent-Length: 99999999999999999999\r\n\r\n', 413),
            (b'POST /api/login HTTP/1.1\r\nHost: ' + H + b'\r\nContent-Length: 1x\r\n\r\n', 400),
            (b'POST /api/login HTTP/1.1\r\nHost: ' + H + b'\r\nContent-Length: 5000\r\n\r\n', 413),
            (b'POST /api/login HTTP/1.1\r\nHost: ' + H + b'\r\n\r\n', 411),
            (b'GET / HTTP/1.1\r\nHost: ' + H + b'\r\n', 408),                                    # never ends
            (b'', 408),
        ]
        for data, want in cases:
            st, _, body = parse(raw(self.port, data))
            self.assertEqual(st, want, data[:80])
        st, _, _ = self.req('GET', '/'); self.assertEqual(st, 200)   # still serving
        s = srv.cmd('stats'); self.assertGreaterEqual(s['bad_requests'], 20); self.assertEqual(s['pairings'], 0)
        # a short login body: 408, not counted as a wrong code
        st, _, _ = parse(raw(self.port, b'POST /api/login HTTP/1.1\r\nHost: ' + H + b'\r\nContent-Length: 11\r\n\r\ncode='))
        self.assertEqual(st, 408); self.assertEqual(srv.cmd('stats')['bad_codes'], 0)
        srv.cmd('stop'); self.finish(srv)

    def test_pairing_lockout_cookie_and_csrf(self):
        srv = self.start(lock=1500)
        self.assertEqual(self.req('GET', '/api/state')[0], 401)
        self.assertEqual(self.req('GET', '/api/session')[0], 401)
        wrong = '%06d' % ((int(self.code) + 1) % 1000000)
        for bad in [wrong, '12345', '1234567', 'abcdef', self.code + '&code=' + self.code]:
            st, h, body = self.login(bad)
            self.assertEqual(st, 403 if bad != self.code + '&code=' + self.code else 429, bad); self.assertNotIn('set-cookie', h)
        s = srv.cmd('stats'); self.assertEqual((s['bad_codes'], s['lockouts'], s['locked']), (5, 1, 1))
        st, h, body = self.login(); self.assertEqual(st, 429); self.assertEqual(json.loads(body)['error'], 'locked'); self.assertIn('retry-after', h)
        time.sleep(1.7)
        self.assertEqual(srv.cmd('stats')['locked'], 0)
        st, h, body = self.login(); self.assertEqual(st, 200, body)
        st, _, body = self.req('GET', '/api/session'); self.assertEqual((st, json.loads(body)['token']), (200, self.token))
        self.assertEqual(self.req('GET', '/api/state')[0], 200)
        for endpoint in ('/api/session', '/api/state'):
            st, _, body = self.req('GET', endpoint, csrf=False)
            self.assertEqual((st, json.loads(body)), (403, {'error': 'unauthorized'}))
            self.assertEqual(self.req('GET', endpoint, headers={'X-PCGL-Token': '0' * 32})[0], 403)
        # a wrong / missing cookie, a wrong / missing CSRF token, another origin
        good_cookie, good_token = self.cookie, self.token
        self.cookie = good_cookie[:-1] + ('0' if good_cookie[-1] != '0' else '1'); self.assertEqual(self.req('GET', '/api/state')[0], 401)
        self.cookie = good_cookie + '0'; self.assertEqual(self.req('GET', '/api/state')[0], 401)
        self.cookie = good_cookie
        path = '/api/folder?d=16&f=Game&n=1'
        self.token = None; self.assertEqual(self.req('POST', path)[0], 403)
        self.token = good_token[:-1] + ('0' if good_token[-1] != '0' else '1'); self.assertEqual(self.req('POST', path)[0], 403)
        self.token = good_token
        self.assertEqual(self.req('POST', path, headers={'Origin': 'http://evil.example'})[0], 403)
        self.assertEqual(self.req('POST', path, headers={'Origin': 'http://' + self.host})[0], 201)
        self.assertFalse((self.usb / 'ps5pcgl-import' / 'Game').is_symlink()); self.assertTrue((self.usb / 'ps5pcgl-import' / 'Game').is_dir())
        # a second browser pairs too; both sessions work
        first = (self.cookie, self.token); self.login(); second = (self.cookie, self.token); self.assertNotEqual(first, second)
        self.cookie, self.token = first; self.assertEqual(self.req('GET', '/api/state')[0], 200)
        s = srv.cmd('stats'); self.assertEqual(s['pairings'], 2); self.assertGreaterEqual(s['unauthorized'], 6)
        srv.cmd('stop'); self.finish(srv)

    def test_names_and_paths(self):
        srv = self.start()
        good = ['Game', 'My Game (2004) [GOTY]', "Tom's & Jerry's+1 {x}", 'a.b-c_d,e!#@=~', 'A' * 120]
        bad = ['', '.hidden', ' lead', 'trail ', 'trail.', '..', '.', 'a/b', 'a\\b', 'a:b', 'a*b', 'a?b', 'a"b', 'a<b', 'a|b', 'CON', 'nul.txt',
               'A' * 121, 'zażółć', 'x.pcgl-part', 'tab\tx', 'a%b', 'a;b']
        for n in good: self.assertEqual(srv.cmd('name', n)['ok'], 1, n)
        for n in bad: self.assertEqual(srv.cmd('name', n)['ok'], 0, n)
        for p in ['a', 'a/b/c.dat', '/'.join(['d'] * 16)]: self.assertEqual(srv.cmd('path', p)['ok'], 1, p)
        for p in ['/a', 'a/', 'a//b', '../a', 'a/../b', 'a/./b', '/'.join(['d'] * 17), ('a' * 100 + '/') * 5 + 'b' * 20]:
            self.assertEqual(srv.cmd('path', p)['ok'], 0, p)
        r = srv.cmd('json', '<a href="x">\'&\\\x01'); self.assertEqual(r['out'], '\\u003ca href=\\u0022x\\u0022\\u003e\\u0027\\u0026\\u005c\\u0001')
        srv.cmd('stop'); self.finish(srv)

    def upload(self, drive, folder, rel, data, extra=None):
        return self.req('PUT', '/api/file?d=%d&f=%s&p=%s' % (drive, quote(folder, safe=''), quote(rel, safe='')), data, extra)

    def test_upload_add_and_state(self):
        srv = self.start(games=3)
        self.login()
        st = self.state()
        ids = sorted(d['id'] for d in st['drives']); self.assertEqual(ids, [1, 16])
        self.assertEqual([d['label'] for d in sorted(st['drives'], key=lambda d: d['id'])], ['Pamięć wewnętrzna', 'USB 1'])
        self.assertEqual(len(st['games']), 3); self.assertEqual(st['games'][0]['name'], '<b>"Gra" & \'Ś\'</b>\\')
        _, _, body = self.req('GET', '/api/state'); self.assertNotIn(b'<b>', body)                     # escaped in JSON
        # a new folder; the same name again is refused; a name not allowed
        self.assertEqual(self.folder(16, 'Cool Game (2001)', 3)[0], 201)
        st2, _, body = self.folder(16, 'Cool Game (2001)', 3); self.assertEqual((st2, json.loads(body)['error']), (409, 'exists'))
        for name in ['..', '.x', 'a/b', 'Games', 'ps5pcgamelauncher', 'x%00y']:
            r = self.folder(16, name) if '%' not in name else self.req('POST', '/api/folder?d=16&f=' + name + '&n=1')
            self.assertEqual(r[0], 400, name)
        self.assertEqual(self.folder(17, 'X')[0], 404)    # no usb1
        self.assertEqual(self.req('POST', '/api/folder?d=16&n=1')[0], 400)
        self.assertEqual(self.req('POST', '/api/folder?d=16&f=A&f=B&n=1')[0], 400)
        self.assertEqual(self.req('POST', '/api/folder?d=16&f=A')[0], 400)
        # files: streamed, folders made, .pcgl-part renamed at the end
        payload = os.urandom(700 * 1024)
        self.assertEqual(self.upload(16, 'Cool Game (2001)', 'bin/x64/game.exe', payload)[0], 201)
        self.assertEqual(self.upload(16, 'Cool Game (2001)', 'readme.txt', b'')[0], 201)
        root = self.usb / 'ps5pcgl-import' / 'Cool Game (2001)'
        self.assertEqual((root / 'bin/x64/game.exe').read_bytes(), payload); self.assertEqual((root / 'readme.txt').read_bytes(), b'')
        self.assertEqual(list(root.rglob('*.pcgl-part')), [])
        self.assertEqual(self.upload(16, 'Cool Game (2001)', 'readme.txt', b'x')[0], 409)              # no overwrite
        for rel in ['../evil', 'a/../../evil', '/abs', 'a//b', 'x.pcgl-part', 'a\\b', 'CON/x']:
            self.assertEqual(self.upload(16, 'Cool Game (2001)', rel, b'x')[0], 400, rel)
        self.assertEqual(self.upload(16, 'Other', 'a.txt', b'x')[0], 403)                              # not made in this run
        (self.usb / 'ps5pcgl-import' / 'Old').mkdir(); self.assertEqual(self.upload(16, 'Old', 'a.txt', b'x')[0], 403)
        # a link inside the import folder is never followed
        outside = Path(self.dir.name) / 'outside'; outside.mkdir()
        os.symlink(outside, root / 'link')
        self.assertEqual(self.upload(16, 'Cool Game (2001)', 'link/a.txt', b'x')[0], 409); self.assertEqual(list(outside.iterdir()), [])
        os.unlink(root / 'link')
        self.assertEqual(self.upload(16, 'Cool Game (2001)', 'last.dat', b'last')[0], 201)
        self.assertFalse(any(p.name == 'evil' for p in Path(self.dir.name).rglob('evil')))
        # Only complete imports from this session are listed.
        (self.usb / 'ps5pcgl-import' / 'file.txt').write_bytes(b'x'); os.symlink(outside, self.usb / 'ps5pcgl-import' / 'Linked')
        imports = self.drive(self.state(), 16)['imports']; self.assertEqual(imports, ['Cool Game (2001)'])
        # add as a local game: <drive>/Games/<name>, an existing Games folder in any case, then a rescan
        (self.usb / 'games').mkdir()
        st3, _, body = self.req('POST', '/api/add?d=16&f=' + quote('Cool Game (2001)', safe='')); self.assertEqual(st3, 200, body)
        self.assertTrue((self.usb / 'games' / 'Cool Game (2001)' / 'bin/x64/game.exe').is_file()); self.assertFalse(root.exists())
        self.assertEqual(srv.cmd('rescans')['rescans'], 1)
        (self.usb / 'ps5pcgl-import' / 'Old2').mkdir(); (self.usb / 'games' / 'Old2').mkdir()
        self.assertEqual(self.add(16, 'Old2')[0], 404)
        self.assertEqual(self.req('POST', '/api/add?d=16&f=Missing')[0], 404)
        self.assertEqual(self.req('POST', '/api/add?d=16&f=Linked')[0], 404)
        # internal: <private>/ps5pcgl-import -> APP_PATH_LOCAL
        self.assertEqual(self.folder(1, 'Inner')[0], 201)
        self.assertEqual(self.upload(1, 'Inner', 'a.exe', b'MZ')[0], 201)
        self.assertEqual(self.req('POST', '/api/add?d=1&f=Inner')[0], 200)
        self.assertEqual((self.local / 'Inner' / 'a.exe').read_bytes(), b'MZ')
        s = srv.cmd('stats'); self.assertEqual((s['folders'], s['files'], s['adds'], s['bytes']), (2, 4, 2, len(payload) + 6))
        srv.cmd('stop'); self.finish(srv)

    def test_upload_short_oversized_space_and_stop(self):
        srv = self.start(idle=600, slack=0)
        self.login()
        self.assertEqual(self.folder(16, 'G', 3)[0], 201)
        root = self.usb / 'ps5pcgl-import' / 'G'
        usable = self.drive(self.state(), 16)['usable']; self.assertGreater(usable, 0)
        # more than the usable space: refused before any byte is written
        h = 'PUT /api/file?d=16&f=G&p=big.bin HTTP/1.1\r\nHost: %s\r\nCookie: pcgl=%s\r\nX-PCGL-Token: %s\r\nContent-Length: %d\r\n\r\n' % (
            self.host, self.cookie, self.token, usable + (1 << 30))   # the host's free space moves a little
        st, _, body = parse(raw(self.port, h.encode())); self.assertEqual((st, json.loads(body)['error']), (507, 'space'))
        self.assertEqual(list(root.iterdir()), [])
        # the reserve of the internal drive counts
        srv2_reserve = self.drive(self.state(), 1)['usable']
        # a short body: the client stops sending, the .pcgl-part goes, nothing is renamed
        h = 'PUT /api/file?d=16&f=G&p=short.bin HTTP/1.1\r\nHost: %s\r\nCookie: pcgl=%s\r\nX-PCGL-Token: %s\r\nContent-Length: 100000\r\n\r\n' % (
            self.host, self.cookie, self.token)
        raw(self.port, h.encode() + b'x' * 1000, timeout=3)
        time.sleep(0.3); self.assertEqual(list(root.iterdir()), [])
        # a body longer than Content-Length: only Content-Length bytes are stored
        st, _, _ = self.req('PUT', '/api/file?d=16&f=G&p=exact.bin', b'abcdef', {'Content-Length': '3'}); self.assertEqual(st, 201)
        self.assertEqual((root / 'exact.bin').read_bytes(), b'abc')
        # without Content-Length
        h = 'PUT /api/file?d=16&f=G&p=nolen.bin HTTP/1.1\r\nHost: %s\r\nCookie: pcgl=%s\r\nX-PCGL-Token: %s\r\n\r\n' % (self.host, self.cookie, self.token)
        self.assertEqual(parse(raw(self.port, h.encode()))[0], 411)
        # slow but steady upload in chunks works (idle timer restarts with every byte)
        h = 'PUT /api/file?d=16&f=G&p=slow.bin HTTP/1.1\r\nHost: %s\r\nCookie: pcgl=%s\r\nX-PCGL-Token: %s\r\nContent-Length: 4\r\n\r\n' % (
            self.host, self.cookie, self.token)
        st, _, _ = parse(raw(self.port, h.encode(), chunks=[b'a', b'b', b'c', b'd'], pause=0.3)); self.assertEqual(st, 201)
        # stop while an upload waits: the part file goes, the port is free
        s = socket.create_connection(('127.0.0.1', self.port), timeout=5)
        h = 'PUT /api/file?d=16&f=G&p=cut.bin HTTP/1.1\r\nHost: %s\r\nCookie: pcgl=%s\r\nX-PCGL-Token: %s\r\nContent-Length: 1000\r\n\r\n' % (
            self.host, self.cookie, self.token)
        s.sendall(h.encode() + b'y' * 10)
        for _ in range(50):
            if srv.cmd('stats')['uploading']: break
            time.sleep(0.02)
        self.assertEqual(srv.cmd('stats')['uploading'], 1)
        self.assertEqual(srv.cmd('request-stop')['rc'], 0)
        self.until(lambda: srv.cmd('stats')['finished']); s.close()
        self.assertFalse((root / 'cut.bin').exists()); self.assertEqual(list(root.parent.glob('.pcgl-upload-*')), [])
        with self.assertRaises(OSError): socket.create_connection(('127.0.0.1', self.port), timeout=1).close()
        self.assertGreaterEqual(srv2_reserve, 0)
        self.finish(srv)

    def test_internal_reserve_and_no_internal_paths(self):
        srv = self.start()
        self.login()
        self.assertEqual(self.folder(1, 'G')[0], 201)
        srv.cmd('reserve', 1 << 62)
        st = self.state(); self.assertEqual(self.drive(st, 1)['usable'], 0)
        self.assertEqual(self.folder(1, 'Other')[0], 507)
        self.assertEqual(self.upload(1, 'G', 'a/b', b'')[0], 507)
        self.assertEqual(list((self.private / 'ps5pcgl-import' / 'G').iterdir()), [])
        srv.cmd('stop'); self.finish(srv)
        srv = self.start(paths=False)
        self.login()
        self.assertEqual([d['id'] for d in self.state()['drives']], [16])     # no internal import root: internal not offered
        self.assertEqual(self.folder(1, 'G')[0], 404)
        srv.cmd('stop'); self.finish(srv)

    def test_idle_connection_frees_the_slot_after_the_first_byte_deadline(self):
        """Review fix 1: a connection that sends nothing is dropped after LAN_WEB_FIRST_MS (2 s), not the 10 s head deadline;
        a slow but started head still gets the full 10 s."""
        srv = self.start()
        idle = socket.create_connection(('127.0.0.1', self.port), timeout=15)
        t0 = time.monotonic()
        st, _, _ = self.req('GET', '/', auth=False)
        waited = time.monotonic() - t0
        self.assertEqual(st, 200); self.assertLess(waited, 4.5); self.assertGreater(waited, 1.5)
        self.assertEqual(parse(idle.recv(4096))[0], 408); idle.close()
        # a head started at once but finished after 3 s is still read (only the first byte has the short deadline)
        st, _, _ = parse(raw(self.port, b'GET / HTTP/1.1\r\n', chunks=[('Host: %s\r\n\r\n' % self.host).encode()], pause=3, timeout=15))
        self.assertEqual(st, 200)
        srv.cmd('stop'); self.finish(srv)

    def test_add_uses_the_games_folder_of_the_scan(self):
        """Review fix 2: of several case variants the smallest by byte order (the scan's choice) gets the game; a matching entry
        that is not a real folder is refused instead of creating a second Games; Games is created only when nothing matches."""
        srv = self.start(); self.login()
        for name in ['A', 'B']:
            self.assertEqual(self.folder(16, name)[0], 201)
            self.assertEqual(self.upload(16, name, 'game.exe', b'MZ')[0], 201)
        (self.usb / 'games').mkdir()
        try: (self.usb / 'GAMES').mkdir(); sensitive = True               # 'GAMES' < 'games' (case-sensitive file systems only)
        except FileExistsError: sensitive = False                          # macOS default: one entry, its own spelling kept
        self.assertEqual(self.req('POST', '/api/add?d=16&f=A')[0], 200)
        chosen = 'GAMES' if sensitive else 'games'
        self.assertIn(chosen, [p.name for p in self.usb.iterdir()]); self.assertTrue((self.usb / chosen / 'A').is_dir())
        if sensitive: self.assertFalse((self.usb / 'games' / 'A').exists())
        (self.usb / chosen / 'A' / 'game.exe').unlink()
        os.rmdir(self.usb / chosen / 'A'); os.rmdir(self.usb / chosen)
        if sensitive: os.rmdir(self.usb / 'games')
        outside = Path(self.dir.name) / 'outside'; outside.mkdir()
        os.symlink(outside, self.usb / 'Games')                           # the only match is a link: refused, nothing created
        self.assertEqual(self.req('POST', '/api/add?d=16&f=B')[0], 500)
        self.assertEqual(sorted(p.name for p in self.usb.iterdir()), ['Games', 'ps5pcgl-import']); self.assertEqual(list(outside.iterdir()), [])
        os.unlink(self.usb / 'Games')
        self.assertEqual(self.req('POST', '/api/add?d=16&f=B')[0], 200)  # nothing matches: Games is created
        self.assertTrue((self.usb / 'Games' / 'B').is_dir())
        srv.cmd('stop'); self.finish(srv)

    def test_cleanup_only_removes_recognized_temporaries_in_import_root(self):
        imp = self.usb / 'ps5pcgl-import'; (imp / 'Old').mkdir(parents=True)
        owned = '.pcgl-upload-' + '1a' * 16 + '.pcgl-part'
        arbitrary = ['a.bin.pcgl-part', '.pcgl-upload-123.pcgl-part', 'keep.bin']
        for leaf in [owned, *arbitrary]: (imp / leaf).write_bytes(b'x')
        outside = Path(self.dir.name) / 'outside'; outside.mkdir(); (outside / owned).write_bytes(b'o')
        (imp / 'Old' / owned).write_bytes(b'n')
        os.symlink(outside, imp / 'Linked')
        os.link(outside / owned, imp / ('.pcgl-upload-' + '1b' * 16 + '.pcgl-part'))
        srv = self.start(); self.login()
        self.assertEqual(srv.cmd('stats')['parts_removed'], 1)
        self.assertFalse((imp / owned).exists())
        self.assertTrue(all((imp / leaf).is_file() for leaf in arbitrary))
        self.assertEqual((imp / 'Old' / owned).read_bytes(), b'n')
        self.assertEqual((outside / owned).read_bytes(), b'o')
        self.assertEqual((outside / owned).stat().st_nlink, 2)
        self.assertEqual(self.add(16, 'Old')[0], 404)
        srv.cmd('stop'); self.finish(srv)

    def test_link_publication_cleanup_retries_on_restart(self):
        imp = self.usb / 'ps5pcgl-import'
        srv = self.start(); self.login()
        self.assertEqual(self.folder(16, 'Recover', 1)[0], 201)
        self.assertEqual(srv.cmd('faults', UNLINK_FAULT, 0, 0)['rc'], 0)
        self.assertEqual(self.upload(16, 'Recover', 'game.bin', b'data')[0], 500)
        leaf = imp / 'Recover' / 'game.bin'
        parts = list(imp.glob('.pcgl-upload-v2-*.pcgl-part'))
        self.assertEqual(len(parts), 1)
        self.assertEqual(leaf.stat().st_nlink, 2)
        self.assertEqual(self.add(16, 'Recover')[0], 409)
        srv.cmd('stop'); self.finish(srv)
        srv = self.start(); self.login()
        self.assertEqual(srv.cmd('stats')['parts_removed'], 1)
        self.assertFalse(parts[0].exists())
        self.assertEqual(leaf.stat().st_nlink, 1)
        self.assertEqual(leaf.read_bytes(), b'data')
        srv.cmd('stop'); self.finish(srv)

    def test_exfat_completion_uses_exact_path_size_and_mtime_seconds(self):
        srv = self.start(); self.login()
        self.assertEqual(srv.cmd('faults', COARSE_META, 0, 0)['rc'], 0)
        self.assertEqual(self.folder(16, 'Fat', 1)[0], 201)
        self.assertEqual(self.upload(16, 'Fat', 'bin/game.bin', b'data')[0], 201)
        root = self.usb / 'ps5pcgl-import' / 'Fat'
        leaf = root / 'bin/game.bin'
        st = leaf.stat()
        replacement = leaf.with_suffix('.tmp')
        replacement.write_bytes(b'data')
        second, nanosecond = divmod(st.st_mtime_ns, 10**9)
        changed = second * 10**9 + ((nanosecond + 500000000) % 10**9)
        os.utime(replacement, ns=(st.st_atime_ns, changed))
        replacement.replace(leaf)
        self.assertNotEqual(st.st_ino, leaf.stat().st_ino)
        self.assertNotEqual(st.st_mtime_ns, leaf.stat().st_mtime_ns)
        os.utime(leaf, ns=(st.st_atime_ns, changed + 10**9))
        self.assertEqual(self.add(16, 'Fat')[0], 409)
        os.utime(leaf, ns=(st.st_atime_ns, changed))
        leaf.rename(leaf.with_name('wrong.bin'))
        self.assertEqual(self.add(16, 'Fat')[0], 409)
        leaf.with_name('wrong.bin').rename(leaf)
        self.assertEqual(self.add(16, 'Fat')[0], 200)
        srv.cmd('stop'); self.finish(srv)

    def test_fat_completion_accepts_mtimes_within_two_seconds(self):
        srv = self.start(); self.login()
        srv.cmd('faults', FAT_META, 0, 0)
        self.assertEqual(self.folder(16, 'Fat32')[0], 201)
        self.assertEqual(self.upload(16, 'Fat32', 'bin/game.bin', b'data')[0], 201)
        leaf = self.usb / 'ps5pcgl-import/Fat32/bin/game.bin'
        st = leaf.stat()
        for offset in (-2100000000, -2000000000, 2000000000, 2100000000):
            with self.subTest(offset=offset):
                os.utime(leaf, ns=(st.st_atime_ns, st.st_mtime_ns + offset))
                self.assertEqual(self.drive(self.state(), 16)['imports'], ['Fat32'] if abs(offset) <= 2000000000 else [])
        self.assertEqual(self.add(16, 'Fat32')[0], 409)
        os.utime(leaf, ns=(st.st_atime_ns, st.st_mtime_ns - 2000000000))
        self.assertEqual(self.add(16, 'Fat32')[0], 200)
        srv.cmd('stop'); self.finish(srv)

    def test_exfat_completion_accepts_a_changed_directory_inode(self):
        srv = self.start(); self.login()
        srv.cmd('faults', COARSE_META, 0, 0)
        self.assertEqual(self.folder(16, 'ExFat')[0], 201)
        self.assertEqual(self.upload(16, 'ExFat', 'bin/game.bin', b'data')[0], 201)
        root = self.usb / 'ps5pcgl-import/ExFat'
        directory, parked = root / 'bin', root.parent / 'Parked'
        directory.rename(parked)
        directory.mkdir()
        self.assertNotEqual(directory.stat().st_ino, parked.stat().st_ino)
        (parked / 'game.bin').rename(directory / 'game.bin')
        (root / 'extra').mkdir()
        self.assertEqual(self.add(16, 'ExFat')[0], 409)
        (root / 'extra').rmdir()
        self.assertEqual(self.drive(self.state(), 16)['imports'], ['ExFat'])
        self.assertEqual(self.add(16, 'ExFat')[0], 200)
        self.assertEqual((self.usb / 'Games/ExFat/bin/game.bin').read_bytes(), b'data')
        srv.cmd('stop'); self.finish(srv)

    def test_web_import_accepts_only_its_created_empty_subfolders(self):
        srv = self.start(idle=300); self.login()
        self.assertEqual(self.folder(16, 'WebEmpty')[0], 201)
        root = self.usb / 'ps5pcgl-import/WebEmpty'
        # An interrupted web upload can leave its newly created directories behind.
        with self.pending('PUT', '/api/file?d=16&f=WebEmpty&p=logs%2Ftmp%2Fcut.bin', b'x', length=4) as sock:
            sock.shutdown(socket.SHUT_WR)
            self.receive(sock)
        self.assertEqual(list((root / 'logs/tmp').iterdir()), [])
        self.assertEqual(self.upload(16, 'WebEmpty', 'game.bin', b'data')[0], 201)
        (root / 'external').mkdir()
        self.assertEqual(self.add(16, 'WebEmpty')[0], 409)
        (root / 'external').rmdir()
        self.assertEqual(self.drive(self.state(), 16)['imports'], ['WebEmpty'])
        self.assertEqual(self.add(16, 'WebEmpty')[0], 200)
        self.assertEqual(list((self.usb / 'Games/WebEmpty/logs/tmp').iterdir()), [])
        srv.cmd('stop'); self.finish(srv)

    def test_incomplete_manifest_and_failed_validation_never_add(self):
        srv = self.start(); self.login()
        self.assertEqual(self.folder(16, 'G', 2)[0], 201)
        root = self.usb / 'ps5pcgl-import' / 'G'
        self.assertEqual(self.upload(16, 'G', 'bin/game.exe', b'MZ')[0], 201)
        self.assertEqual(self.upload(16, 'G', 'required.bin', b'data', {'Content-Length': '400000000000000'})[0], 507)
        # A local copy cannot substitute for a file recorded by the server.
        (root / 'required.bin').write_bytes(b'external')
        st, _, body = self.add(16, 'G')
        self.assertEqual((st, json.loads(body)['error']), (409, 'partial'))
        self.assertEqual(self.drive(self.state(), 16)['imports'], [])
        (root / 'required.bin').unlink()
        self.assertEqual(self.upload(16, 'G', 'required.bin', b'data')[0], 201)
        self.assertEqual(self.drive(self.state(), 16)['imports'], ['G'])
        for fault in (READDIR_FAULT, STAT_FAULT):
            self.assertEqual(srv.cmd('faults', fault, 0, 0)['rc'], 0)
            st, _, body = self.add(16, 'G')
            self.assertEqual((st, json.loads(body)['error']), (409, 'partial'))
        srv.cmd('faults', 0, 0, 0)
        (root / 'unexpected.bin').write_bytes(b'external')
        self.assertEqual(self.drive(self.state(), 16)['imports'], [])
        self.assertEqual(self.add(16, 'G')[0], 409); (root / 'unexpected.bin').unlink()
        (root / 'required.bin').rename(root / 'saved.bin')
        (root / 'required.bin').write_bytes(b'data')
        self.assertEqual(self.add(16, 'G')[0], 409)
        (root / 'required.bin').unlink(); (root / 'saved.bin').rename(root / 'required.bin')
        first = self.cookie, self.token
        self.login()  # a different pairing cannot complete the first browser's import
        self.assertEqual(self.drive(self.state(), 16)['imports'], [])
        self.assertEqual(self.add(16, 'G')[0], 404)
        self.cookie, self.token = first
        self.assertEqual(self.add(16, 'G')[0], 200)
        self.assertEqual(srv.cmd('rescans')['rescans'], 1)
        srv.cmd('stop'); self.finish(srv)

    def test_add_uses_folded_library_keys_across_drives_and_registry(self):
        for slot, name in [('usb1', 'cAsEgAmE'), ('ext0', 'Other')]:
            (self.mnt / slot / 'Games' / name).mkdir(parents=True)
        (self.local / 'iNnEr').mkdir()
        key = b'usb/oldgame'
        (self.private / 'local-ids.bin').write_bytes(b'LCID' + struct.pack('<IIIH', 1, 1, 42, len(key)) + key)
        srv = self.start(); self.login()
        for drive, name in [(16, 'CaseGame'), (16, 'oTHER'), (16, 'OldGame'), (1, 'Inner')]:
            self.assertEqual(self.folder(drive, name)[0], 201)
            self.assertEqual(self.upload(drive, name, 'game.exe', b'MZ')[0], 201)
            st, _, body = self.add(drive, name)
            self.assertEqual((st, json.loads(body)['error']), (409, 'add_exists'))
        self.assertFalse((self.usb / 'Games').exists())
        # data/<name> and usb/<name> are separate library keys.
        self.assertEqual(self.folder(1, 'CaseGame')[0], 201)
        self.assertEqual(self.upload(1, 'CaseGame', 'game.exe', b'MZ')[0], 201)
        alias = self.private / 'second-name'
        alias.hardlink_to(self.private / 'local-ids.bin')
        self.assertEqual(self.add(1, 'CaseGame')[0], 500)
        alias.unlink()
        self.assertEqual(self.add(1, 'CaseGame')[0], 200)
        srv.cmd('stop'); self.finish(srv)

    def test_file_publication_checks_the_parent_again_and_preserves_a_new_destination(self):
        srv = self.start(); self.login()
        self.assertEqual(self.folder(16, 'G')[0], 201)
        root = self.usb / 'ps5pcgl-import' / 'G'; (root / 'bin').mkdir()
        outside = Path(self.dir.name) / 'outside'; outside.mkdir()
        (outside / 'keep').write_bytes(b'original')
        os.link(outside / 'keep', root / 'bin' / 'game.exe.pcgl-part')
        path = '/api/file?d=16&f=G&p=bin%2Fgame.exe'
        srv.cmd('faults', BEFORE_FILE, 0, 0)
        with self.pending('PUT', path, b'MZ') as s:
            self.until(lambda: srv.cmd('waiting')['waiting'] == BEFORE_FILE)
            (root / 'bin').rename(root / 'moved')
            os.symlink(outside, root / 'bin')
            srv.cmd('faults', 0, 0, 0)
            self.assertNotEqual(self.receive(s)[0], 201)
        self.assertFalse((outside / 'game.exe').exists())
        self.assertFalse((root / 'moved' / 'game.exe').exists())
        self.assertEqual((outside / 'keep').read_bytes(), b'original')
        (root / 'bin').unlink(); (root / 'moved').rename(root / 'bin')
        (root / 'bin' / 'game.exe.pcgl-part').unlink()
        srv.cmd('faults', BEFORE_FILE, 0, 0)
        with self.pending('PUT', path, b'MZ') as s:
            self.until(lambda: srv.cmd('waiting')['waiting'] == BEFORE_FILE)
            (root / 'bin/game.exe').write_bytes(b'destination')
            srv.cmd('faults', 0, 0, 0)
            self.assertEqual(self.receive(s)[0], 409)
        self.assertEqual((root / 'bin/game.exe').read_bytes(), b'destination')
        self.assertEqual(list(root.parent.glob('.pcgl-upload-*')), [])
        srv.cmd('stop'); self.finish(srv)

    def test_stop_cancels_both_final_file_publication_and_add_validation(self):
        for phase in (BEFORE_FILE, IN_WALK):
            with self.subTest(phase=phase):
                srv = self.start(); self.login()
                name = 'G%d' % phase; self.assertEqual(self.folder(16, name)[0], 201)
                root = self.usb / 'ps5pcgl-import' / name
                if phase == IN_WALK: self.assertEqual(self.upload(16, name, 'game.exe', b'MZ')[0], 201)
                srv.cmd('faults', phase, 0, 0)
                req = ('PUT', '/api/file?d=16&f=' + name + '&p=game.exe', b'MZ') if phase == BEFORE_FILE else ('POST', '/api/add?d=16&f=' + name)
                with self.pending(*req) as s:
                    self.until(lambda: srv.cmd('waiting')['waiting'] == phase)
                    self.assertEqual(srv.cmd('request-stop')['rc'], 0)
                    with self.assertRaises(OSError): socket.create_connection(('127.0.0.1', self.port), timeout=1).close()
                    stats = srv.cmd('stats')
                    self.assertEqual((stats['stopping'], stats['finished']), (1, 0))
                    srv.cmd('faults', 0, 0, 0)
                    self.until(lambda: srv.cmd('stats')['finished'])
                    self.assertEqual(self.receive(s)[0], 0)
                self.assertEqual((root / 'game.exe').exists(), phase == IN_WALK)
                self.assertFalse((self.usb / 'Games' / name).exists())
                self.assertEqual(list(root.parent.glob('.pcgl-upload-*')), [])
                srv.cmd('stop'); self.finish(srv)

    def test_fresh_space_probe_and_entry_limit(self):
        srv = self.start(entries=4); self.login()
        self.assertEqual(self.folder(16, 'G', 2)[0], 201)
        root = self.usb / 'ps5pcgl-import' / 'G'
        srv.cmd('faults', SPACE_FAULT, 0, 0)
        self.assertEqual(self.folder(16, 'Other')[0], 507)
        self.assertEqual(self.upload(16, 'G', 'bin/empty', b'')[0], 507)
        self.assertEqual(list(root.iterdir()), [])
        srv.cmd('faults', 0, 0, 0)
        self.assertEqual(self.upload(16, 'G', 'bin/empty', b'')[0], 201)
        # The root, import folder, bin and first temporary consume the four entries.
        self.assertEqual(self.upload(16, 'G', 'bin/second', b'x')[0], 429)
        self.assertEqual(self.folder(16, 'Other')[0], 429)
        self.assertEqual(self.add(16, 'G')[0], 409)
        self.assertEqual(list((root / 'bin').iterdir()), [root / 'bin' / 'empty'])
        srv.cmd('stop'); self.finish(srv)

    def test_absolute_header_deadline_and_minimum_upload_rate(self):
        srv = self.start(read=500, idle=2500, grace=450)
        with socket.create_connection(('127.0.0.1', self.port), timeout=3) as s:
            s.sendall(b'GET / HTTP/1.1\r\n')
            for _ in range(3): time.sleep(0.1); s.sendall(b'H')
            self.assertEqual(self.receive(s)[0], 408)   # deadline is from accept, despite each new byte
        self.login(); self.assertEqual(self.folder(16, 'G')[0], 201)
        with self.pending('PUT', '/api/file?d=16&f=G&p=slow.bin', b'a', 1024 * 1024) as s:
            for _ in range(3): time.sleep(0.1); s.sendall(b'a')
            start = time.monotonic(); self.assertEqual(self.receive(s)[0], 408)
            self.assertLess(time.monotonic() - start, 1.5)  # less than the remaining idle timeout
        self.assertEqual(self.drive(self.state(), 16)['imports'], [])
        self.assertEqual(list((self.usb / 'ps5pcgl-import').glob('.pcgl-upload-*')), [])
        srv.cmd('stop'); self.finish(srv)

    def test_pin_body_without_code_is_a_regular_failed_attempt(self):
        srv = self.start()
        for bad in (b'', b'other=123456', b'code=1', b'code=%30%GG'):
            st, _, body = self.req('POST', '/api/login', bad, auth=False, csrf=False)
            self.assertEqual((st, json.loads(body)['error']), (403, 'code'))
        self.assertEqual(srv.cmd('stats')['bad_codes'], 4)
        self.assertEqual(self.login()[0], 200)
        srv.cmd('stop'); self.finish(srv)

    def test_peer_outside_anchor_gets_nothing(self):
        srv = self.start(anchor='198.51.100.3')
        self.assertEqual(raw(self.port, ('GET / HTTP/1.1\r\nHost: %s\r\n\r\n' % self.host).encode()), b'')
        s = srv.cmd('stats'); self.assertEqual((s['connections'], s['refused']), (1, 1))
        srv.cmd('stop'); self.finish(srv)

    def test_new_code_each_start_and_stop_frees_port(self):
        srv = self.start(); first, port = self.code, self.port
        srv.cmd('stop')
        with self.assertRaises(OSError): socket.create_connection(('127.0.0.1', port), timeout=1).close()
        codes = {first}
        for _ in range(3):
            r = srv.cmd('start', 'pl'); self.assertEqual(r['rc'], 0); codes.add(r['code']); srv.cmd('stop')
        self.assertGreaterEqual(len(codes), 3)   # random: equal codes in a row are possible but rare
        self.finish(srv)


if __name__ == '__main__':
    unittest.main()
