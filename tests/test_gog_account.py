"""GOG account end to end (src/gog_account.c + provider_gog.c + gog_auth.c + gog_library.c + lan_paste.c, docs/GOG.md):
login through the one-time LAN page (the harness is the phone on loopback), the typed-code fallback, refresh of the saved
session on start (cached library attached before the network answers), library sync (pages, owned DLC, products, packs and
movies dropped, "no_windows" games kept as unsupported) into the aggregated library of a real NetworkClient, the
checksum.games short-circuit and the catalog cache, covers/details/hero from GOG image URLs, the session contract of part B
(gog_account_session / ready / facts dir + registry), logout and the gog.* diagnostics (fixed codes, no secrets). A threaded
fake TLS GOG serves every pinned host (throwaway CA; connections redirected to 127.0.0.1, SNI and verification keep the
names). ASan/UBSan; the managed memory counter returns to 0."""
import json
import os
from pathlib import Path
import re
import socket
import ssl
import stat
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from urllib.parse import urlsplit, parse_qs

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts')); sys.path.insert(0, str(ROOT / 'tests'))
import network_deps  # noqa: E402
from gog_fake import make_certs, trust_source  # noqa: E402

SOURCES = ['gog_account.c', 'provider_gog.c', 'gog_auth.c', 'gog_library.c', 'html_text.c', 'gog_json.c', 'lan_paste.c', 'steam_transport.c', 'session_store.c',
           'steam_artwork.c', 'steam_vdf.c', 'steam_wire.c', 'network_client.c', 'tls_platform.c', 'library_index.c', 'library_merge.c',
           'memory_budget.c', 'metadata_cache.c', 'cover_cache.c', 'private_store.c', 'library_search.c', 'library_sort.c','i18n.c', 'i18n_plural.c',
           'game_details.c', 'playtime_display.c', 'cover_image.c', 'performance.c', 'net_platform.c', 'contract.c', 'contract_json.c',
           'pairing_store.c', 'settings_platform.c', 'app_paths.c', 'qr_code.c', 'cover_choice.c','sgdb_match.c', 'provider.c', 'provider_steam.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
AUTH, EMBED, API = 'auth.gog.com', 'embed.gog.com', 'api.gog.com'
IMAGES = ['images-1.gog-statics.com', 'images-3.gog.com', 'images-4.gog.com']
HOSTS = [AUTH, EMBED, API] + IMAGES
USER = '48628349957132247'
NAME = 'Gracz GOG'
CODE = 'Kq3_' + 'x9Z-' * 31                       # 128 characters of [A-Za-z0-9_-]
WRONG = 'W' * 64
REDIRECT = 'https://embed.gog.com/on_login_success?origin=client&code=' + CODE
SIGNED_OUT, WAITING, CONNECTING, SIGNED_IN, DENIED, CANCELLED, EXPIRED, RECONNECTING, INVALID, FAILED = range(10)
ERR_NONE, ERR_NETWORK, ERR_CERT, ERR_SERVICE, ERR_SESSION, ERR_CODE, ERR_ADDRESS, ERR_STORAGE, ERR_LIBRARY, ERR_MEMORY, ERR_LAN, ERR_LOCKED = range(12)
SYNC_READY = 2
GOG = 2 << 28
GAME_A, MAC_B, DLC_C = GOG + 1, GOG + 2, GOG + 3
P_A, P_B, P_DLC, P_MOVIE, P_PACK = 1207658930, 2005648906, 1300000001, 1400000001, 1500000001
COVER_READY, COVER_UNAVAILABLE = 2, 3


def response(status=200, body=b'', ctype='application/json'):
    if isinstance(body, (dict, list)): body = json.dumps(body).encode()
    head = ['HTTP/1.1 %d X' % status, 'Content-Type: ' + ctype, 'Content-Length: %d' % len(body), 'Connection: close']
    return ('\r\n'.join(head) + '\r\n\r\n').encode() + body


class Request:
    def __init__(self, head):
        lines = head.decode().split('\r\n'); self.method, self.target, _ = lines[0].split(' ')
        self.headers = {k.strip().lower(): v.strip() for k, _, v in (l.partition(':') for l in lines[1:] if l)}
        u = urlsplit(self.target); self.path = u.path; self.query = parse_qs(u.query, keep_blank_values=True); self.host = self.headers.get('host')


class FakeGog:
    def __init__(self, certs, refresh_ok=True, checksum='sum1'):
        self.sock = socket.socket(); self.sock.bind(('127.0.0.1', 0)); self.sock.listen(32); self.sock.settimeout(0.2)
        self.port = self.sock.getsockname()[1]; self.requests = []; self.errors = []; self.stop = False; self.lock = threading.Lock()
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); self.ctx.load_cert_chain(certs / 'leaf.pem', certs / 'leaf.key')
        self.refresh_ok = refresh_ok; self.checksum = checksum; self.generation = 0; self.access = 'acc.0'; self.refresh = 'ref.0'
        self.jpeg = (ROOT / 'tests/fixtures/covers/green.jpg').read_bytes(); self.hero = (ROOT / 'tests/fixtures/covers/hero-1920x620.jpg').read_bytes()
        self.thread = threading.Thread(target=self.run, daemon=True); self.thread.start()

    def run(self):
        while not self.stop:
            try: conn, _ = self.sock.accept()
            except socket.timeout: continue
            except OSError: return
            threading.Thread(target=self.serve, args=(conn,), daemon=True).start()

    def serve(self, conn):
        try:
            conn.settimeout(5)
            with conn, self.ctx.wrap_socket(conn, server_side=True) as tls:
                data = b''
                while b'\r\n\r\n' not in data:
                    part = tls.recv(1)
                    if not part: raise OSError('EOF')
                    data += part
                req = Request(data.split(b'\r\n\r\n')[0])
                with self.lock: self.requests.append(req); out = self.route(req)
                tls.sendall(out)
        except (OSError, ssl.SSLError): pass
        except Exception as e: self.errors.append(e)

    def token(self):
        self.generation += 1; self.access = 'acc.%d' % self.generation; self.refresh = 'ref.%d' % self.generation
        return {'expires_in': 3600, 'scope': '', 'token_type': 'bearer', 'access_token': self.access, 'user_id': USER, 'refresh_token': self.refresh,
                'session_id': '6354900816570477251'}

    def route(self, r):
        if r.host == AUTH and r.path == '/token':
            g = r.query.get('grant_type', [''])[0]
            if g == 'authorization_code': return response(200, self.token()) if r.query['code'] == [CODE] else response(400, {'error': 'invalid_grant'})
            if g == 'refresh_token':
                if self.refresh_ok and r.query['refresh_token'] == [self.refresh]: return response(200, self.token())
                return response(400, {'error': 'invalid_grant'})
            return response(400, {})
        if r.host in IMAGES: return response(200, self.hero if 'bg' in r.path else self.jpeg, 'image/jpeg')
        if r.host == API and r.path == '/products/%d' % P_A:   # public description page (no token)
            if 'authorization' in r.headers: return response(400, {})
            return response(200, {'id': P_A, 'description': {'lead': '<p>Wiedźmin <b>2</b></p>', 'full': '<p>Pełny</p><ul><li>Punkt</li></ul>'}})
        if r.headers.get('authorization') != 'Bearer ' + self.access: return response(401, {})
        if r.host == EMBED and r.path == '/userData.json':
            return response(200, {'userId': USER, 'username': NAME, 'email': 'secret@example.org', 'country': 'PL', 'checksum': {'games': self.checksum},
                                  'isLoggedIn': True})
        if r.host == EMBED and r.path == '/account/getFilteredProducts':
            prods = [{'id': P_A, 'title': 'Wiedźmin 2', 'image': '//images-1.gog-statics.com/abc', 'worksOn': {'Windows': True}, 'isGame': True, 'isMovie': False},
                     {'id': P_B, 'title': 'Tylko Mac', 'image': '//images-1.gog-statics.com/mac', 'worksOn': {'Windows': False, 'Mac': True}, 'isGame': True, 'isMovie': False}]
            return response(200, {'totalPages': 1, 'products': prods})
        if r.host == EMBED and r.path == '/user/data/games': return response(200, {'owned': [P_A, P_B, P_DLC, P_MOVIE, P_PACK]})
        if r.host == API and r.path == '/products':
            ids = [int(x) for x in r.query['ids'][0].split(',')]
            d = {P_A: {'id': P_A, 'title': 'W2', 'game_type': 'game', 'content_system_compatibility': {'windows': True},
                       'images': {'logo2x': '//images-3.gog.com/a_glx_logo_2x.jpg', 'background': '//images-4.gog.com/bg_a.jpg'},
                       'expanded_dlcs': [{'id': P_DLC}]},
                 P_B: {'id': P_B, 'title': 'Mac', 'game_type': 'game', 'content_system_compatibility': {'windows': False, 'osx': True}, 'images': {},
                       'downloads': {'installers': [{'os': 'mac'}]}},
                 P_DLC: {'id': P_DLC, 'title': 'Dodatek W2', 'game_type': 'dlc', 'content_system_compatibility': {'windows': True}, 'images': {}},
                 P_MOVIE: {'id': P_MOVIE, 'title': 'Film', 'game_type': 'game', 'content_system_compatibility': {'windows': False}, 'images': {}},
                 P_PACK: {'id': P_PACK, 'title': 'Pakiet', 'game_type': 'pack', 'images': {}}}
            return response(200, [d[i] for i in ids if i in d])
        return response(404, {})

    def close(self):
        self.stop = True; self.thread.join(8); self.sock.close(); assert not self.errors, self.errors

    def find(self, host, path): return [r for r in self.requests if r.host == host and r.path.startswith(path)]


def diag_names():
    header = (ROOT / 'src/diagnostics.h').read_text()
    names = re.findall(r'\bDIAG_[A-Z_]+\b', header.split('typedef enum {', 1)[1].split('}', 1)[0])
    table = re.findall(r'\{"([^" ]+)", "(?:INFO|WARN|ERROR)", [01]\}', (ROOT / 'src/diagnostics.c').read_text())
    assert len(names) == len(table)
    return table


def build(work, harness, out, extra_sources=(), extra_flags=()):
    source, archive = network_deps.build(host=True)
    certs = work / 'certs'
    if not certs.exists(): certs.mkdir(); make_certs(certs, HOSTS)
    (work / 'trust.c').write_text(trust_source(certs))
    config = {'BACKEND_NATIVE': 1, 'SERVICE_HOST': '127.0.0.1', 'TLS_NAME': '127.0.0.1', 'DNS_PROBE': 'localhost', 'SERVICE_CA': 'unused',
              'SERVICE_PORT': 1, 'UNTRUSTED_PORT': 1, 'SLOW_PORT': 1, 'CONNECT_TIMEOUT_MS': 500, 'REQUEST_TIMEOUT_MS': 1000, 'COVER_DELAY_MS': 0}
    (work / 'network_config.h').write_text('\n'.join('#define PS5PCGL_' + k + ' ' + json.dumps(v) for k, v in config.items()) + '\n')
    subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                    '-pthread', '-DSTEAM_TRANSPORT_TEST=1', '-DGOG_ACCOUNT_TEST=1', '-DGOG_LIBRARY_TEST=1', '-DLAN_PASTE_TEST=1', '-DNETWORK_CLIENT_TEST',
                    *extra_flags, '-I', str(work), '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                    str(work / 'trust.c'), str(ROOT / 'tests' / harness), str(ROOT / 'tests/native_adapter_fake.c'), str(ROOT / 'tests/sgdb_fake.c'),
                    *[str(ROOT / 'src' / f) for f in list(SOURCES) + list(extra_sources)], str(archive), '-o', str(out)], check=True)
    return certs


class GogAccountTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.work = Path(cls.tmp.name); cls.exe = cls.work / 'gog_account_asan'
        cls.certs = build(cls.work, 'gog_account_harness.c', cls.exe); cls.names = diag_names()

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def setUp(self): self.store = Path(tempfile.mkdtemp(dir=self.work)); os.chmod(self.store, 0o700)

    def server(self, **kw): return FakeGog(self.certs, **kw)

    def harness(self, *ops, server=None, port=None, timeout=180):
        target = server.port if server else port
        r = subprocess.run([str(self.exe), str(self.store), 'connect', str(target), 'second', '50', 'lanlocal', *map(str, ops)], capture_output=True,
                           text=True, env=ENV, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-6000:])
        out = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(out[-1], {'memory_current': 0})
        sys.path.insert(0, str(ROOT / 'scripts'))
        from diagnostics import decode_packet
        base = {'app': 'ps5steam', 'schema': 1, 'build': '0' * 12, 'sdk': 'host', 'run': 'abc', 'seq': 1, 'elapsed_ms': 0, 'level': 'INFO',
                'simulated': False, 'udp_enabled': False, 'stdout_failures': 0, 'udp_failures': 0}
        diags = []
        for line in r.stderr.splitlines():
            d = json.loads(line); self.assertEqual(set(d), {'diag', 'result', 'error'})   # nothing but fixed diagnostics
            name = self.names[d['diag']]; diags.append((name, d['result'], d['error']))
            if name.startswith('gog.'): decode_packet(json.dumps({**base, 'event': name, 'result': d['result'], 'error': d['error']}).encode())
        return [o for o in out[:-1] if o['op'] not in ('connect', 'second', 'lanlocal')], diags

    def ops_of(self, out, op): return [o for o in out if o['op'] == op]

    def assert_no_secrets(self, diags, srv):
        blob = json.dumps(diags)
        for s in ['acc.', 'ref.', CODE[:20], USER, NAME, 'Wiedźmin', 'secret@', str(P_A), str(P_DLC)]: self.assertNotIn(s, blob)
        for p in self.store.iterdir():
            if p.is_file():
                self.assertEqual(stat.S_IMODE(p.stat().st_mode) & 0o077, 0, p.name)
                data = p.read_bytes()
                for s in (b'acc.', b'ref.', CODE.encode()[:20], b'secret@'): self.assertNotIn(s, data, p.name)

    def test_lan_login_sync_covers_restart_and_logout(self):
        srv = self.server()
        out, diags = self.harness('gog', 'wait', SIGNED_OUT, 3000, 'login', 'wait', WAITING, 5000, 'get', 'phone', 'hello there',
                                  'phone', 'https://embed.gog.com/on_login_success?origin=client&code=' + WRONG, 'status',
                                  'phone', REDIRECT, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'catalog', 'status',
                                  'cover', GAME_A, 8000, 'cover', MAC_B, 8000, 'large', GAME_A, 1, 8000, 'large', GAME_A, 3, 8000,
                                  'describe', GAME_A, 'describe', 7, 'nogog', 'gog', 'waitattach', 3, 8000, 'wait', SIGNED_IN, 15000, 'status',
                                  'logout', 'wait', SIGNED_OUT, 8000, 'waitattach', 0, 5000, 'catalog', server=srv)
        srv.close()
        waits = self.ops_of(out, 'wait')
        self.assertEqual((waits[0]['state'], waits[0]['storage']), (SIGNED_OUT, 1))
        w = waits[1]; self.assertEqual((w['state'], w['expires']), (WAITING, 1))
        self.assertRegex(w['qr'], r'^http://127\.0\.0\.1:\d+/g/[A-Z2-7]{26}$')
        phones = self.ops_of(out, 'phone')
        self.assertEqual((phones[0]['status'], phones[0]['form']), (200, 1))
        self.assertEqual((phones[1]['address'], phones[1]['form']), (1, 1))                 # not a GOG address: no request sent
        self.assertEqual(phones[2]['rejected'], 1)                                          # GOG refused the code
        self.assertEqual(self.ops_of(out, 'status')[0]['posts'], 2)
        self.assertEqual(phones[3]['done'], 1)
        w = waits[2]
        self.assertEqual((w['state'], w['error'], w['storage'], w['sync'], w['name'], w['qr']), (SIGNED_IN, ERR_NONE, 2, SYNC_READY, NAME, ''))
        self.assertEqual((w['games'], w['dlc'], w['unsupported'], w['attached']), (2, 1, 1, 3))
        cat = self.ops_of(out, 'catalog')[0]
        rows = {r['id']: r for r in cat['rows'] if r['provider'] == 2}
        self.assertEqual(sorted(rows), [GAME_A, MAC_B, DLC_C])
        self.assertEqual([(rows[i]['name'], rows[i]['type'], rows[i]['source']) for i in (GAME_A, MAC_B, DLC_C)],
                         [('Wiedźmin 2', 0, 'game'), ('Tylko Mac', 0, 'no_windows'), ('Dodatek W2', 1, 'dlc')])
        self.assertEqual((cat['total'], cat['gog_games'], cat['parts']), (3, 2, 4))   # GOG alone: no Steam account, no Epic
        covers, larges = self.ops_of(out, 'cover'), self.ops_of(out, 'large')
        self.assertEqual([c['state'] for c in covers], [COVER_READY, COVER_READY])
        self.assertEqual([l['state'] for l in larges], [COVER_READY, COVER_READY])
        self.assertTrue(srv.find('images-3.gog.com', '/a_glx_logo_2x.jpg'))                # thumbnail: logo2x
        self.assertTrue(srv.find('images-1.gog-statics.com', '/mac_196.jpg'))                       # no logo: the store tile + suffix
        self.assertTrue(srv.find('images-4.gog.com', '/bg_a.jpg'))                          # hero: background
        self.assertTrue(all('authorization' not in r.headers for h in IMAGES for r in srv.find(h, '/')))
        codes = [r.query['code'][0] for r in srv.find(AUTH, '/token') if r.query.get('grant_type') == ['authorization_code']]
        self.assertEqual(codes, [WRONG, CODE])
        self.assertEqual(sum(1 for r in srv.find(AUTH, '/token') if r.query.get('grant_type') == ['refresh_token']), 1)   # the restart
        self.assertEqual(len(srv.find(EMBED, '/account/getFilteredProducts')), 1)        # the restart keeps the cached library
        ua = 'GOGGalaxyClient/2.0.75.1 (Windows_32bit)'
        self.assertTrue(all(r.headers['user-agent'] == ua for r in srv.find(EMBED, '/') + srv.find(API, '/')))
        d = self.ops_of(out, 'describe')                                                     # docs/GAME_DESCRIPTIONS.md: GOG hook
        self.assertEqual((d[0]['rc'], d[0]['short'], d[0]['full']), (0, 'Wiedźmin 2', 'Pełny\n\n– Punkt'))
        self.assertEqual(d[1]['rc'], -8)                                                     # not a game of the GOG library
        self.assertEqual([r.query.get('locale') for r in srv.find(API, '/products/%d' % P_A)], [['pl-PL']])
        att = self.ops_of(out, 'waitattach'); self.assertEqual([a['entries'] for a in att], [3, 3, 0])
        self.assertIn(('gog.library', 4, 3), diags)                                          # cache loaded at the restart
        self.assertIn(('gog.lan', 6, 0), diags); self.assertIn(('gog.lan', 4, 2), diags); self.assertIn(('gog.lan', 5, 1), diags)
        self.assertTrue([d for d in diags if d[0] == 'gog.lan' and d[1] == 1])               # page started (port - 9000)
        self.assertIn(('gog.library', 10, 0), diags)
        self.assertIn(('gog.library', 53, 1), diags)
        states = [d[1] for d in diags if d[0] == 'gog.state']; self.assertEqual(states[:2], [SIGNED_OUT, WAITING]); self.assertIn(SIGNED_IN, states)
        last = waits[-1]; self.assertEqual((last['state'], last['name'], last['games'], last['attached']), (SIGNED_OUT, '', 0, 0))
        self.assertEqual(self.ops_of(out, 'catalog')[-1]['rc'], -1)                          # GOG was the only library
        names = sorted(p.name for p in self.store.iterdir())
        self.assertFalse([n for n in names if n in ('gog-catalog.bin', 'metadata-gog.bin', 'gog-session.bin', 'gog-logout.pending')], names)
        self.assertIn('gog-ids.bin', names); self.assertIn('gog-cover-index.bin', names)    # numbers and public covers stay
        self.assert_no_secrets(diags, srv)

    def test_code_fallback_refused_and_session_contract(self):
        srv = self.server()
        out, diags = self.harness('gog', 'wait', SIGNED_OUT, 3000, 'code', 'not a code', 'wait', DENIED, 5000, 'code', WRONG, 'wait', DENIED, 5000,
                                  'code', ' "' + REDIRECT + '" ', 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000,
                                  'session', 'factsdir', 'registry', GAME_A, 'registry', DLC_C, 'gate', GAME_A,
                                  'logout', 'wait', SIGNED_OUT, 8000, 'session', 'registry', GAME_A, server=srv)
        srv.close()
        w = self.ops_of(out, 'wait')
        self.assertEqual([(x['state'], x['error']) for x in w], [(SIGNED_OUT, 0), (DENIED, ERR_ADDRESS), (DENIED, ERR_CODE), (SIGNED_IN, ERR_NONE), (SIGNED_OUT, 0)])
        s = self.ops_of(out, 'session')
        self.assertEqual((s[0]['rc'], s[0]['ready'], s[0]['token'], s[0]['refresh'], s[0]['user'], s[0]['name']), (0, 1, srv.access, srv.refresh, USER, NAME))
        self.assertGreater(s[0]['valid_for'], 3000)
        self.assertEqual((s[1]['rc'], s[1]['ready'], s[1]['token']), (-1, 0, ''))
        self.assertEqual(self.ops_of(out, 'factsdir')[0]['same'], 1)
        reg = self.ops_of(out, 'registry')
        self.assertEqual([(r['rc'], r['key']) for r in reg], [(0, str(P_A)), (0, str(P_DLC)), (0, str(P_A))])   # stays after the logout
        self.assertEqual(self.ops_of(out, 'gate')[0], {'op': 'gate', 'known': 1, 'sign_in': -1})
        self.assertIn(('gog.auth', 1, -70), diags); self.assertIn(('gog.auth', 1, -72), diags); self.assertIn(('gog.auth', 101, 400), diags)
        self.assert_no_secrets(diags, srv)

    def test_checksum_shortcut_catalog_cache_and_clear(self):
        srv = self.server()
        out, diags = self.harness('gog', 'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'sync', 'wait', SIGNED_IN, 15000, server=srv)
        self.assertEqual(len(srv.find(EMBED, '/account/getFilteredProducts')), 1)        # same checksum, fresh cache: no requests
        self.assertIn(('gog.library', 13, 3), diags)
        products = len(srv.find(API, '/products'))
        srv.checksum = 'sum2'
        out, diags = self.harness('gog', 'wait', SIGNED_IN, 15000, 'sync', 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'clearcache', 'status', server=srv)
        self.assertEqual(len(srv.find(EMBED, '/account/getFilteredProducts')), 2)        # a new checksum syncs again
        self.assertEqual(len(srv.find(API, '/products')), products + 1)                    # only the uncached ids (movie, pack)
        self.assertEqual(self.ops_of(out, 'clearcache')[0]['state'], 2)
        names = [p.name for p in self.store.iterdir()]
        self.assertNotIn('gog-catalog.bin', names); self.assertNotIn('metadata-gog.bin', names); self.assertIn('gog-session.bin', names)
        self.assertEqual(self.ops_of(out, 'status')[0]['attached'], 3)
        srv.close()

    def test_rejected_refresh_offline_start_and_cancelled_page(self):
        srv = self.server()
        self.harness('gog', 'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'cover', GAME_A, 8000, server=srv); srv.close()
        s = socket.socket(); s.bind(('127.0.0.1', 0)); closed = s.getsockname()[1]; s.close()
        out, diags = self.harness('gog', 'wait', RECONNECTING, 8000, 'waitattach', 3, 8000, 'cover', GAME_A, 8000, 'catalog', port=closed)
        w = self.ops_of(out, 'wait')[0]
        self.assertEqual((w['state'], w['error'], w['games'], w['attached']), (RECONNECTING, ERR_NETWORK, 2, 3))
        self.assertEqual(self.ops_of(out, 'cover')[0]['state'], COVER_READY)               # disk cache, offline
        srv = self.server(refresh_ok=False)
        out, diags = self.harness('gog', 'wait', INVALID, 8000, 'waitattach', 0, 5000, 'login', 'wait', WAITING, 5000, 'cancel',
                                  'wait', CANCELLED, 5000, 'get', server=srv)
        srv.close()
        w = self.ops_of(out, 'wait')
        self.assertEqual((w[0]['state'], w[0]['error'], w[0]['attached']), (INVALID, ERR_SESSION, 0))
        self.assertEqual((w[2]['state'], w[2]['qr']), (CANCELLED, ''))
        self.assertEqual(self.ops_of(out, 'phone')[0]['status'], -1)                         # no page any more
        self.assertFalse((self.store / 'gog-session.bin').exists())
        self.assertIn(('gog.auth', 2, -72), diags)

    def test_five_refused_posts_lock_the_page(self):
        srv = self.server()
        out, diags = self.harness('gog', 'login', 'wait', WAITING, 5000, *(['phone', 'nope'] * 5), 'wait', DENIED, 5000, server=srv)
        srv.close()
        p = self.ops_of(out, 'phone'); self.assertEqual(p[-1]['locked'], 1)
        w = self.ops_of(out, 'wait')[-1]; self.assertEqual((w['state'], w['error']), (DENIED, ERR_LOCKED))
        self.assertIn(('gog.lan', 9, 5), diags)
        self.assertFalse(srv.find(AUTH, '/token'))                                          # nothing reached GOG


if __name__ == '__main__':
    unittest.main()
