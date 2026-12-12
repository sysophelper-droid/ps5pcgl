"""Epic Games account end to end (src/epic_account.c + provider_epic.c + epic_auth.c + epic_library.c, docs/EPIC_ACCOUNT.md):
QR (device code -> launcher exchange) and authorization-code logins, refresh of the saved session on start (the cached
library attached before the network answers), library sync into the aggregated library of a real NetworkClient
(network_catalog_attach, attached again after a Steam re-sync), "Nieobsługiwane" marking of publisher-launcher games,
covers/details/hero through the images NetworkClient from the Epic key images (resize query on the pinned CDN), logout
(session killed, Epic caches removed) and the epic.* diagnostics (fixed codes, no secrets). A local threaded fake TLS
Epic serves every pinned host (throwaway CA; connections redirected to 127.0.0.1, SNI and verification keep the names).
ASan/UBSan; the managed memory counter returns to 0."""
import base64
import json
import os
from pathlib import Path
import re
import shutil
import socket
import ssl
import stat
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from urllib.parse import urlsplit, parse_qs, parse_qsl

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

SOURCES = ['epic_account.c', 'provider_epic.c', 'epic_games.c', 'epic_auth.c', 'epic_library.c', 'html_text.c', 'steam_transport.c', 'session_store.c',
           'steam_artwork.c', 'steam_vdf.c', 'steam_wire.c', 'network_client.c', 'tls_platform.c', 'library_index.c', 'library_merge.c',
           'memory_budget.c', 'metadata_cache.c', 'cover_cache.c', 'private_store.c', 'library_search.c', 'library_sort.c','i18n.c', 'i18n_plural.c',
           'game_details.c', 'playtime_display.c', 'cover_image.c', 'performance.c', 'net_platform.c', 'contract.c', 'contract_json.c',
           'pairing_store.c', 'settings_platform.c', 'app_paths.c', 'qr_code.c', 'cover_choice.c','sgdb_match.c', 'provider.c', 'provider_steam.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
ACCOUNT_HOST = 'account-public-service-prod03.ol.epicgames.com'
LIB, LAUNCHER, CATALOG = ('library-service.live.use1a.on.epicgames.com', 'launcher-public-service-prod06.ol.epicgames.com',
                          'catalog-public-service-prod06.ol.epicgames.com')
CDN = 'cdn1.epicgames.com'
ECOM = 'ecommerceintegration-public-service-ecomprod02.ol.epicgames.com'
HOSTS = [ACCOUNT_HOST, LIB, LAUNCHER, CATALOG, CDN, ECOM]
UA = 'UELauncher/11.0.1-14907503+++Portal+Release-Live Windows/10.0.19041.1.256.64bit'
ACC = '0123456789abcdef0123456789abcdef'
NS1, NS2, NS3 = 'a' * 32, 'b' * 32, 'c' * 32
CODE = '0123456789abcdef' * 2
EXCH = '9f8e7d6c5b4a39281706f5e4d3c2b1a0'
NAME = 'Gracz Epic'
SIGNED_OUT, WAITING, CONNECTING, SIGNED_IN, DENIED, CANCELLED, EXPIRED, RECONNECTING, INVALID, FAILED = range(10)
ERR_NONE, ERR_NETWORK, ERR_CERT, ERR_SERVICE, ERR_SESSION, ERR_CODE, ERR_STORAGE = range(7)
SYNC_READY = 2
EPIC = 1 << 28
GAME_A, GAME_B, DLC_C = EPIC + 1, EPIC + 2, EPIC + 3
COVER_READY, COVER_UNAVAILABLE = 2, 3


def iso(ts): return time.strftime('%Y-%m-%dT%H:%M:%S.000Z', time.gmtime(ts))


def response(status=200, body=b'', ctype='application/json', reason='OK'):
    if isinstance(body, (dict, list)): body = json.dumps(body).encode()
    head = ['HTTP/1.1 %d %s' % (status, reason), 'Content-Type: ' + ctype, 'Content-Length: %d' % len(body), 'Connection: close']
    return ('\r\n'.join(head) + '\r\n\r\n').encode() + body


class Request:
    def __init__(self, head, body):
        lines = head.decode().split('\r\n'); self.method, self.target, _ = lines[0].split(' ')
        self.headers = {k.strip().lower(): v.strip() for k, _, v in (l.partition(':') for l in lines[1:] if l)}
        u = urlsplit(self.target); self.path = u.path; self.query = parse_qs(u.query, keep_blank_values=True)
        self.host = self.headers.get('host'); self.body = body.decode()

    def form(self): return dict(parse_qsl(self.body, keep_blank_values=True))


def read_request(tls):
    data = b''
    while b'\r\n\r\n' not in data:
        part = tls.recv(1)
        if not part: raise OSError('EOF')
        data += part
        if len(data) > 32768: raise OSError('too long')
    head, _, body = data.partition(b'\r\n\r\n'); length = 0
    for line in head.split(b'\r\n')[1:]:
        k, _, v = line.partition(b':')
        if k.strip().lower() == b'content-length': length = int(v.strip())
    while len(body) < length: body += tls.recv(length - len(body))
    return head, body


class FakeEpic:
    """Threaded TLS server: every connection is one request routed by host and path (Epic, Connection: close)."""
    def __init__(self, certs, store_tokens=None, pending=8, refresh_ok=True, device_expires=600, cover_status=200, code_delay=0):
        self.sock = socket.socket(); self.sock.bind(('127.0.0.1', 0)); self.sock.listen(32); self.sock.settimeout(0.2)
        self.port = self.sock.getsockname()[1]; self.requests = []; self.errors = []; self.stop = False; self.lock = threading.Lock()
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); self.ctx.load_cert_chain(certs / 'leaf.pem', certs / 'leaf.key')
        self.pending = pending; self.refresh_ok = refresh_ok; self.device_expires = device_expires; self.cover_status = cover_status
        self.code_delay = code_delay
        self.generation = 0; self.refresh = 'eg1~REFRESH-0'; self.access = 'eg1~ACCESS-0'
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
                req = Request(*read_request(tls))
                if self.code_delay and req.method == 'POST' and req.form().get('grant_type') == 'authorization_code': time.sleep(self.code_delay)
                with self.lock: self.requests.append(req); out = self.route(req)
                tls.sendall(out)
        except (OSError, ssl.SSLError): pass
        except Exception as e: self.errors.append(e)

    def launcher_token(self, rotate=True):
        if rotate:
            self.generation += 1; self.access = 'eg1~ACCESS-%d' % self.generation; self.refresh = 'eg1~REFRESH-%d' % self.generation
        now = int(time.time())
        return {'access_token': self.access, 'expires_in': 7200, 'expires_at': iso(now + 7200), 'token_type': 'bearer', 'refresh_token': self.refresh,
                'refresh_expires': 2592000, 'refresh_expires_at': iso(now + 2592000), 'account_id': ACC, 'client_id': '34a02cf8f4414e29b15921876da36f9a',
                'internal_client': True, 'client_service': 'launcher', 'displayName': NAME, 'app': 'launcher', 'in_app_id': ACC}

    def route(self, r):
        err = lambda code, status=400: response(status, {'errorCode': code, 'errorMessage': 'x', 'messageVars': [], 'numericErrorCode': 18031})
        if r.host == ACCOUNT_HOST:
            if r.method == 'POST' and r.path == '/account/api/oauth/token':
                f = r.form(); g = f.get('grant_type')
                if g == 'client_credentials': return response(200, {'access_token': 'cc~CLIENT', 'expires_in': 14400, 'token_type': 'bearer'})
                if g == 'device_code':
                    if self.pending > 0: self.pending -= 1; return err('errors.com.epicgames.account.oauth.authorization_pending')
                    now = int(time.time())
                    return response(200, {'access_token': 'sw~ACCESS', 'expires_in': 7200, 'expires_at': iso(now + 7200), 'token_type': 'bearer',
                                          'refresh_token': 'sw~REFRESH', 'account_id': ACC, 'client_id': '98f7e42c2e3a4f86a74eb43fbb41ed39', 'displayName': NAME})
                if g == 'exchange_code': return response(200, self.launcher_token()) if f.get('exchange_code') == EXCH else err('errors.com.epicgames.account.oauth.exchange_code_not_found')
                if g == 'authorization_code': return response(200, self.launcher_token()) if f.get('code') == CODE else err('errors.com.epicgames.account.oauth.authorization_code_not_found')
                if g == 'refresh_token':
                    if self.refresh_ok and f.get('refresh_token') == self.refresh: return response(200, self.launcher_token())
                    return err('errors.com.epicgames.account.auth_token.invalid_refresh_token')
            if r.method == 'POST' and r.path == '/account/api/oauth/deviceAuthorization':
                return response(200, {'user_code': 'ABCD1234', 'device_code': 'dc_0123', 'verification_uri': 'https://www.epicgames.com/activate',
                                      'verification_uri_complete': 'https://www.epicgames.com/activate?userCode=ABCD1234', 'prompt': 'login',
                                      'expires_in': self.device_expires.pop(0) if isinstance(self.device_expires, list) and len(self.device_expires) > 1
                                      else self.device_expires[0] if isinstance(self.device_expires, list) else self.device_expires, 'interval': 1})
            if r.method == 'GET' and r.path == '/account/api/oauth/exchange': return response(200, {'expiresInSeconds': 300, 'code': EXCH})
            if r.method == 'DELETE' and r.path.startswith('/account/api/oauth/sessions/kill/'): return response(204, b'')
            return response(404, b'{}')
        if r.headers.get('authorization', '').startswith('bearer ') and r.headers['authorization'] != 'bearer ' + self.access and r.host != CDN:
            return response(401, {'errorCode': 'errors.com.epicgames.common.authentication.token_verification_failed'})
        if r.host == LIB and r.path == '/library/api/public/items':
            def rec(app, ns, cat): return {'namespace': ns, 'catalogItemId': cat, 'appName': app, 'sandboxType': 'PUBLIC', 'recordType': 'APPLICATION'}
            if 'cursor' not in r.query:
                return response(200, {'responseMetadata': {'nextCursor': 'page2'}, 'records': [rec('Sugar', NS1, '1' * 32), rec('UbiGame', NS2, '2' * 32)]})
            return response(200, {'responseMetadata': {}, 'records': [rec('SugarDlc', NS1, '3' * 32), rec('NoWindows', NS3, '4' * 32),
                                                                       rec('Ue', 'ue', '5' * 32)]})
        if r.host == LAUNCHER and r.path == '/launcher/api/public/assets/Windows':
            a = lambda app, ns, cat: {'appName': app, 'namespace': ns, 'catalogItemId': cat, 'labelName': 'Live', 'buildVersion': '1.0.%s' % app}
            return response(200, [a('Sugar', NS1, '1' * 32), a('UbiGame', NS2, '2' * 32), a('SugarDlc', NS1, '3' * 32)])
        if r.host == CATALOG and r.path.startswith('/catalog/api/shared/namespace/'):
            ns = r.path.split('/')[5]; ids = r.query['id'][0].split(','); out = {}
            img = lambda t, p: {'type': t, 'url': 'https://%s/offer/%s/%s' % (CDN, ns, p)}
            items = {'1' * 32: {'id': '1' * 32, 'title': 'Gra Pierwsza', 'keyImages': [img('DieselGameBoxTall', 'tall.jpg'), img('DieselGameBox', 'wide.jpg')],
                                'description': 'Krótko o grze', 'longDescription': '<p>Długi <b>opis</b></p><ul><li>Punkt</li></ul>',
                                'categories': [{'path': 'games'}], 'customAttributes': {'CanRunOffline': {'type': 'STRING', 'value': 'true'},
                                'CloudSaveFolder': {'type': 'STRING', 'value': '{AppData}/Sugar/Saved'}, 'AdditionalCommandLine': {'type': 'STRING', 'value': '-dx11'}}},
                     '2' * 32: {'id': '2' * 32, 'title': 'Gra Ubisoft', 'keyImages': [img('DieselGameBoxTall', 'ubi.jpg')], 'categories': [{'path': 'games'}],
                                'customAttributes': {'ThirdPartyManagedApp': {'type': 'STRING', 'value': 'Ubisoft Connect'}}},
                     '3' * 32: {'id': '3' * 32, 'title': 'Dodatek Pierwszy', 'keyImages': [], 'categories': [{'path': 'addons'}],
                                'mainGameItem': {'id': '1' * 32, 'namespace': NS1}},
                     '4' * 32: {'id': '4' * 32, 'title': 'Tylko Mac', 'keyImages': [], 'categories': [{'path': 'games'}]}}
            for i in ids:
                if i in items: out[i] = items[i]
            return response(200, out)
        if r.host == ECOM and r.method == 'POST' and r.path == '/ecommerceintegration/api/public/platforms/EPIC/identities/%s/ownershipToken' % ACC:
            if r.form().get('nsCatalogItemId') != NS1 + ':' + '1' * 32: return response(400, b'{}')
            return response(200, b'OVT-' + NS1.encode(), 'application/octet-stream')
        if r.host == CDN and r.path.startswith('/offer/'):
            if self.cover_status != 200: return response(self.cover_status, b'', 'image/jpeg')
            return response(200, self.hero if r.path.endswith('wide.jpg') else self.jpeg, 'image/jpeg')
        return response(404, b'{}')

    def close(self):
        self.stop = True; self.thread.join(8); self.sock.close(); assert not self.errors, self.errors

    def find(self, host, path, method=None):
        return [r for r in self.requests if r.host == host and r.path.startswith(path) and (method is None or r.method == method)]


def make_certs(work):
    openssl = shutil.which('openssl') or '/usr/bin/openssl'
    def run(*a): subprocess.run([openssl, *a], check=True, capture_output=True, cwd=work)
    run('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', 'ca.key')
    (work / 'ca.ext').write_text('basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n')
    run('req', '-new', '-key', 'ca.key', '-subj', '/CN=Epic account test CA', '-out', 'ca.csr')
    run('x509', '-req', '-in', 'ca.csr', '-signkey', 'ca.key', '-days', '30', '-sha256', '-extfile', 'ca.ext', '-out', 'ca.pem')
    sans = ','.join('DNS:' + h for h in HOSTS)
    run('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', 'leaf.key')
    (work / 'leaf.ext').write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=' + sans + '\n')
    run('req', '-new', '-key', 'leaf.key', '-subj', '/CN=' + HOSTS[0], '-out', 'leaf.csr')
    run('x509', '-req', '-in', 'leaf.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key', '-set_serial', '4242', '-days', '30', '-sha256', '-extfile', 'leaf.ext', '-out', 'leaf.pem')


def diag_names():
    header = (ROOT / 'src/diagnostics.h').read_text()
    names = re.findall(r'\bDIAG_[A-Z_]+\b', header.split('typedef enum {', 1)[1].split('}', 1)[0])
    table = re.findall(r'\{"([^" ]+)", "(?:INFO|WARN|ERROR)", [01]\}', (ROOT / 'src/diagnostics.c').read_text())
    assert len(names) == len(table)
    return table


class EpicAccountTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = cls.work = Path(cls.tmp.name); source, archive = network_deps.build(host=True)
        cls.certs = work / 'certs'; cls.certs.mkdir(); make_certs(cls.certs)
        (work / 'trust.c').write_text('#include <stddef.h>\nstatic const unsigned char pem[]=' + json.dumps((cls.certs / 'ca.pem').read_text()) +
                                      ';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        config = {'BACKEND_NATIVE': 1, 'SERVICE_HOST': '127.0.0.1', 'TLS_NAME': '127.0.0.1', 'DNS_PROBE': 'localhost', 'SERVICE_CA': 'unused',
                  'SERVICE_PORT': 1, 'UNTRUSTED_PORT': 1, 'SLOW_PORT': 1, 'CONNECT_TIMEOUT_MS': 500, 'REQUEST_TIMEOUT_MS': 1000, 'COVER_DELAY_MS': 0}
        (work / 'network_config.h').write_text('\n'.join('#define PS5PCGL_' + k + ' ' + json.dumps(v) for k, v in config.items()) + '\n')
        cls.exe = work / 'epic_account_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                        '-pthread', '-DSTEAM_TRANSPORT_TEST=1', '-DEPIC_AUTH_TEST=1', '-DNETWORK_CLIENT_TEST', '-I', str(work), '-I', str(ROOT / 'src'),
                        '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"', str(work / 'trust.c'), str(ROOT / 'tests/epic_account_harness.c'),
                        str(ROOT / 'tests/native_adapter_fake.c'), str(ROOT / 'tests/sgdb_fake.c'), *[str(ROOT / 'src' / f) for f in SOURCES], str(archive),
                        '-o', str(cls.exe)], check=True)
        cls.names = diag_names()

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def setUp(self):
        self.store = Path(tempfile.mkdtemp(dir=self.work)); os.chmod(self.store, 0o700)

    def server(self, **kw): return FakeEpic(self.certs, **kw)

    def harness(self, *ops, server=None, port=None, timeout=120):
        target = server.port if server else port
        r = subprocess.run([str(self.exe), str(self.store), 'connect', str(target), 'second', '50', *map(str, ops)], capture_output=True, text=True,
                           env=ENV, timeout=timeout)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-6000:])
        out = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(out[-1], {'memory_current': 0})
        diags = []
        for line in r.stderr.splitlines():
            d = json.loads(line)  # nothing but fixed diagnostics on stderr (no sanitizer report, no text)
            self.assertEqual(set(d), {'diag', 'result', 'error'}); diags.append((self.names[d['diag']], d['result'], d['error']))
        self.check_diagnostics(diags)
        return [o for o in out[:-1] if o['op'] not in ('connect', 'second')], diags

    def check_diagnostics(self, diags):
        sys.path.insert(0, str(ROOT / 'scripts'))
        from diagnostics import decode_packet  # the receiver accepts every Epic event emitted here
        base = {'app': 'ps5steam', 'schema': 1, 'build': '0' * 12, 'sdk': 'host', 'run': 'abc', 'seq': 1, 'elapsed_ms': 0, 'level': 'INFO',
                'simulated': False, 'udp_enabled': False, 'stdout_failures': 0, 'udp_failures': 0}
        for name, result, error in diags:
            if name.startswith('epic.'):
                decode_packet(json.dumps({**base, 'event': name, 'result': result, 'error': error}).encode())

    def ops_of(self, out, op): return [o for o in out if o['op'] == op]

    def test_qr_login_sync_covers_restart_resync_and_logout(self):
        srv = self.server(pending=12)
        out, diags = self.harness('commit', 'epic', 'wait', SIGNED_OUT, 3000, 'login', 'wait', WAITING, 3000, 'wait', SIGNED_IN, 15000,
                                  'waitattach', 3, 8000, 'catalog', 'status',
                                  'cover', GAME_A, 8000, 'large', GAME_A, 1, 8000, 'large', GAME_A, 3, 8000, 'cover', GAME_B, 8000,
                                  'noepic', 'epic', 'waitattach', 3, 8000, 'wait', SIGNED_IN, 15000,
                                  'uncommit', 'waitattach', 0, 3000, 'commit', 'waitattach', 3, 8000,
                                  'logout', 'wait', SIGNED_OUT, 8000, 'waitattach', 0, 5000, 'catalog', server=srv)
        srv.close()
        waits = self.ops_of(out, 'wait')
        self.assertEqual((waits[0]['state'], waits[0]['storage']), (SIGNED_OUT, 1))
        w = waits[1]   # QR shown: the verification URL and the user code; the countdown runs
        self.assertEqual((w['state'], w['qr'], w['user_code'], w['expires']), (WAITING, 'https://www.epicgames.com/activate?userCode=ABCD1234', 'ABCD1234', 1))
        w = waits[2]
        self.assertEqual((w['state'], w['error'], w['storage'], w['sync'], w['name'], w['qr'], w['user_code']), (SIGNED_IN, ERR_NONE, 2, SYNC_READY, NAME, '', ''))
        self.assertEqual((w['games'], w['dlc'], w['unsupported'], w['dropped'], w['attached']), (2, 1, 1, 1, 3))
        cat = self.ops_of(out, 'catalog')[0]
        epic = {r['id']: r for r in cat['rows'] if r['provider'] == 1}
        self.assertEqual(sorted(epic), [GAME_A, GAME_B, DLC_C])   # registry numbers 1.. in order of first sight
        self.assertEqual([(epic[i]['name'], epic[i]['type'], epic[i]['source'], epic[i]['playtime']) for i in (GAME_A, GAME_B, DLC_C)],
                         [('Gra Pierwsza', 0, 'game', 0), ('Gra Ubisoft', 0, 'third_party', 0), ('Dodatek Pierwszy', 1, 'dlc', 0)])
        self.assertEqual(sorted(r['id'] for r in cat['rows'] if r['provider'] == 0), [20, 30, 40])
        self.assertEqual((cat['total'], cat['providers'], cat['parts'], cat['epic_games']), (6, 3, 2, 2))
        covers, larges = self.ops_of(out, 'cover'), self.ops_of(out, 'large')
        self.assertEqual(covers[0]['state'], COVER_READY); self.assertGreater(covers[0]['g'], 150); self.assertLess(covers[0]['r'], 90)  # green.jpg
        self.assertEqual([(l['state'], l['w'], l['h']) for l in larges], [(COVER_READY, 420, 630), (COVER_READY, 960, 310)])
        self.assertEqual(covers[1]['state'], COVER_READY)
        thumbs = srv.find(CDN, '/offer/' + NS1 + '/tall.jpg')
        self.assertEqual(sorted({tuple(sorted((k, v[0]) for k, v in r.query.items())) for r in thumbs}),
                         sorted({(('h', '480'), ('quality', 'medium'), ('resize', '1'), ('w', '360')), (('h', '900'), ('quality', 'high'), ('resize', '1'), ('w', '675'))}))
        hero = srv.find(CDN, '/offer/' + NS1 + '/wide.jpg')[0]
        self.assertEqual({k: v[0] for k, v in hero.query.items()}, {'h': '540', 'quality': 'high', 'resize': '1', 'w': '960'})
        self.assertTrue(all('authorization' not in r.headers for r in srv.find(CDN, '/')))   # images never carry the token
        # Device flow: Switch client -> exchange -> launcher, Switch session killed; library calls carry the launcher token + UA.
        token_posts = [r.form()['grant_type'] for r in srv.find(ACCOUNT_HOST, '/account/api/oauth/token', 'POST')]
        self.assertEqual(token_posts[:2], ['client_credentials', 'device_code']); self.assertIn('exchange_code', token_posts)
        self.assertEqual(token_posts.count('refresh_token'), 1)                      # once, at the restart
        kills = [r.path for r in srv.find(ACCOUNT_HOST, '/account/api/oauth/sessions/kill/', 'DELETE')]
        self.assertEqual(kills, ['/account/api/oauth/sessions/kill/sw~ACCESS', '/account/api/oauth/sessions/kill/eg1~ACCESS-2'])
        lib = srv.find(LIB, '/library/api/public/items')
        # The restart keeps the cached library: no sync until the player asks (the player's decision 2026-10-26).
        self.assertEqual([r.headers['authorization'] for r in lib], ['bearer eg1~ACCESS-1'] * 2)
        self.assertTrue(all(r.headers['user-agent'] == UA for r in lib + srv.find(LAUNCHER, '/') + srv.find(CATALOG, '/')))
        self.assertTrue(all(r.query['locale'] == ['pl-PL'] and r.query['country'] == ['PL'] for r in srv.find(CATALOG, '/')))
        # Restart: the cached library is attached before the refresh answers. Steam's sign-out (uncommit) keeps the Epic games
        # (item 15: no provider depends on another); Epic's logout removes them.
        att = self.ops_of(out, 'waitattach'); self.assertEqual([a['entries'] for a in att], [3, 3, 3, 3, 0])
        self.assertIn(('epic.library', 4, 3), diags)                                   # cache loaded (3 entries)
        self.assertEqual(sum(1 for d in diags if d[0] == 'epic.library' and d[1] == 2), 1)  # one sync (login); the restart uses the cache
        self.assertGreaterEqual(sum(1 for d in diags if d[0] == 'epic.library' and d[1] == 6), 2)  # attached (login, restart)
        self.assertIn(('epic.library', 8, 1), diags); self.assertIn(('epic.library', 9, 1), diags)   # unsupported, dropped
        self.assertIn(('epic.library', 10, 0), diags)                                  # logout cleanup ok
        states = [d[1] for d in diags if d[0] == 'epic.state']
        self.assertEqual(states[:3], [SIGNED_OUT, WAITING, SIGNED_IN])
        # Logout: Epic leaves the library; session and Epic caches removed; the registry stays (numbers are never reused).
        last = self.ops_of(out, 'wait')[-1]; self.assertEqual((last['state'], last['name'], last['games'], last['attached']), (SIGNED_OUT, '', 0, 0))
        cat = self.ops_of(out, 'catalog')[-1]; self.assertEqual((cat['total'], cat['parts']), (3, 0))
        names = sorted(p.name for p in self.store.iterdir())
        self.assertFalse([n for n in names if n.startswith('metadata-epic') or n.startswith('epic-art.bin') or
                          n == 'epic-session.bin' or n == 'epic-logout.pending'], names)
        self.assertIn('epic-cover-index.bin', names)   # covers are public images: they stay after the logout (2026-10-28)
        self.assertIn('epic-ids.bin', names)
        for p in self.store.iterdir():
            if p.is_file(): self.assertEqual(stat.S_IMODE(p.stat().st_mode) & 0o077, 0, p.name)
        secrets = ['eg1~', 'sw~', 'cc~', 'dc_0123', 'ABCD1234', ACC, NAME, 'Gra Pierwsza', 'Sugar', EXCH]
        blob = json.dumps(diags)
        for s in secrets: self.assertNotIn(s, blob)
        for p in self.store.iterdir():   # session and caches never hold tokens in clear text
            if p.is_file():
                data = p.read_bytes()
                for s in ('eg1~', 'sw~'): self.assertNotIn(s.encode(), data, p.name)

    def test_launch_helpers_session_exchange_ownership_and_install_facts(self):
        """Epic B: other threads get a copy of the session (epic_account_session), a fresh exchange code and the ownership
        token without the worker; every sync writes epic-games.bin (facts for installs/launch/Cloud), logout removes it."""
        srv = self.server()
        out, _ = self.harness('commit', 'epic', 'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'session', 'exchange',
                              'ownership', NS1, '1' * 32, 'facts', GAME_A, 'facts', DLC_C, 'facts', GAME_B, 'describe', GAME_A, 'describe', GAME_B,
                              'logout', 'wait', SIGNED_OUT, 8000, 'session', 'facts', GAME_A, server=srv)
        srv.close()
        s = self.ops_of(out, 'session')
        self.assertEqual((s[0]['rc'], s[0]['ready'], s[0]['token'], s[0]['account'], s[0]['name']), (0, 1, srv.access, ACC, NAME))
        self.assertEqual((s[1]['rc'], s[1]['ready'], s[1]['token']), (-1, 0, ''))     # signed out: nothing handed out
        self.assertEqual(self.ops_of(out, 'exchange')[0], {'op': 'exchange', 'rc': 0, 'code': EXCH})
        self.assertEqual(srv.find(ACCOUNT_HOST, '/account/api/oauth/exchange')[-1].headers['authorization'], 'bearer ' + srv.access)
        o = self.ops_of(out, 'ownership')[0]
        self.assertEqual((o['rc'], o['token']), (0, 'OVT-' + NS1))
        ga, dlc, ubi, gone = self.ops_of(out, 'facts')
        self.assertEqual((ga['rc'], ga['app'], ga['ns'], ga['catalog'], ga['build'], ga['cloud'], ga['args'], ga['dlc']),
                         (0, 'Sugar', NS1, '1' * 32, '1.0.Sugar', '{AppData}/Sugar/Saved', '-dx11', [DLC_C]))
        self.assertTrue(ga['flags'] & 64 and ga['flags'] & 32 and (ga['flags'] & 12) == 12)   # Windows build, cloud saves, offline known+allowed
        self.assertEqual((dlc['rc'], dlc['main'], dlc['flags'] & 1), (0, GAME_A, 1))
        self.assertEqual((ubi['rc'], ubi['third']), (0, 1))
        self.assertEqual(gone['rc'], 1)                                               # logout removed epic-games.bin
        # Descriptions (docs/GAME_DESCRIPTIONS.md): the provider hook reads the catalog cache of the sync, no request.
        d = self.ops_of(out, 'describe')
        self.assertEqual((d[0]['rc'], d[0]['short'], d[0]['full']), (0, 'Krótko o grze', 'Długi opis\n\n– Punkt'))
        self.assertEqual(d[1]['rc'], -8)                                              # the catalog has none: "Brak opisu"
        self.assertFalse((self.store / 'epic-games.bin').exists())

    def test_authorization_code_fallback_and_refused_code(self):
        srv = self.server()
        out, diags = self.harness('commit', 'epic', 'wait', SIGNED_OUT, 3000, 'code', 'not-a-code', 'wait', DENIED, 5000,
                                  'code', 'f' * 32, 'wait', DENIED, 5000,
                                  'code', ' "' + CODE.upper() + '" ', 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, server=srv)
        srv.close()
        w = self.ops_of(out, 'wait')
        self.assertEqual([(x['state'], x['error']) for x in w], [(SIGNED_OUT, 0), (DENIED, ERR_CODE), (DENIED, ERR_CODE), (SIGNED_IN, ERR_NONE)])
        self.assertEqual((w[-1]['games'], w[-1]['storage']), (2, 2))
        posts = [r.form() for r in srv.find(ACCOUNT_HOST, '/account/api/oauth/token', 'POST')]
        self.assertEqual([(p['grant_type'], p.get('code')) for p in posts], [('authorization_code', 'f' * 32), ('authorization_code', CODE)])
        self.assertEqual(posts[1]['token_type'], 'eg1')
        self.assertIn(('epic.auth', 9, -22), diags)                                     # refused code: stage 9, rejected
        self.assertIn(('epic.auth', 109, 400), diags)
        self.assertEqual(self.ops_of(out, 'waitattach')[0]['entries'], 3)

    def test_rejected_refresh_at_start_drops_session_and_library(self):
        srv = self.server()
        self.harness('commit', 'epic', 'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, server=srv); srv.close()
        self.assertTrue((self.store / 'epic-session.bin').exists())
        srv = self.server(refresh_ok=False)
        out, diags = self.harness('commit', 'epic', 'wait', INVALID, 8000, 'waitattach', 0, 5000, 'catalog', server=srv); srv.close()
        w = self.ops_of(out, 'wait')[0]; self.assertEqual((w['state'], w['error'], w['attached']), (INVALID, ERR_SESSION, 0))
        self.assertEqual(self.ops_of(out, 'catalog')[0]['parts'], 0)
        self.assertFalse((self.store / 'epic-session.bin').exists())
        self.assertIn(('epic.auth', 6, -22), diags)
        self.assertFalse(srv.find(LIB, '/'))                                            # no library call with a dead session

    def test_offline_start_keeps_cached_library_and_reconnects(self):
        srv = self.server()
        self.harness('commit', 'epic', 'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'cover', GAME_A, 8000, server=srv); srv.close()
        s = socket.socket(); s.bind(('127.0.0.1', 0)); closed = s.getsockname()[1]; s.close()
        out, diags = self.harness('commit', 'epic', 'wait', RECONNECTING, 8000, 'waitattach', 3, 8000, 'cover', GAME_A, 8000, 'catalog', port=closed)
        w = self.ops_of(out, 'wait')[0]
        self.assertEqual((w['state'], w['error'], w['games'], w['attached']), (RECONNECTING, ERR_NETWORK, 2, 3))
        self.assertEqual(self.ops_of(out, 'cover')[0]['state'], COVER_READY)            # disk cache, owner-bound to the Epic account
        names = {r['name'] for r in self.ops_of(out, 'catalog')[0]['rows']}; self.assertIn('Gra Ubisoft', names)
        self.assertIn(('epic.library', 4, 3), diags)

    def test_playtime_after_session_is_reported_once_signed_in_also_without_cloud_and_dropped_by_logout(self):
        """B3: epic_account_playtime_after_session - a flag run by the account worker once signed in (the hook gets the
        session's token, account id and the store); a sign-out drops it; result 1 refreshes the attached Epic part."""
        srv = self.server()
        out, diags = self.harness('commit', 'epic', 'pthook', 1, 'wait', SIGNED_OUT, 3000, 'ptsession', 'logout', 'wait', SIGNED_OUT, 5000,
                                  'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'ptwait', 1, 1500,
                                  'ptsession', 'ptwait', 1, 8000, 'ptsession', 'ptwait', 2, 8000, server=srv)
        srv.close()
        waits = self.ops_of(out, 'ptwait')
        self.assertEqual(waits[0]['calls'], 0)                                   # the pending flag went with the sign-out
        self.assertEqual((waits[1]['calls'], waits[1]['valid']), (1, 1))
        self.assertGreater(waits[1]['revision'], waits[0]['revision'])            # changed total: the Epic part again
        self.assertEqual(waits[2]['calls'], 2)

    def test_restored_session_fetches_uncached_covers_without_a_sync(self):
        """Item 3: a restored session keeps the cached library (no sync at start); the cover URLs of the last sync come from
        epic-art.bin, so a cover the disk cache does not hold (past its quota, or never shown) is still fetched."""
        srv = self.server()   # one server: the refresh token rotates across the restarts
        self.harness('epic', 'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'cover', GAME_A, 8000, server=srv)
        self.assertTrue((self.store / 'epic-art.bin').is_file())
        self.assertNotIn(ACC.encode(), (self.store / 'epic-art.bin').read_bytes())     # bound by a hash, no account id
        synced = len(srv.find(LIB, '/library/api/public/items'))
        out, diags = self.harness('epic', 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'cover', GAME_B, 8000, 'large', GAME_B, 1, 8000,
                                  server=srv)
        self.assertEqual(self.ops_of(out, 'cover')[0]['state'], COVER_READY)
        self.assertEqual(self.ops_of(out, 'large')[0]['state'], COVER_READY)
        self.assertEqual(len(srv.find(LIB, '/library/api/public/items')), synced)     # no sync: the URLs came from the file
        self.assertFalse([d for d in diags if d[0] == 'epic.library' and d[1] == 1])
        # A damaged file adds no URLs (covers wait for the next sync), and nothing crashes.
        art = self.store / 'epic-art.bin'; data = bytearray(art.read_bytes()); data[-1] ^= 0xff; art.write_bytes(bytes(data)); art.chmod(0o600)
        for p in self.store.glob('epic-cover*'): p.unlink()
        out, _ = self.harness('epic', 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'cover', GAME_B, 8000, server=srv); srv.close()
        self.assertEqual(self.ops_of(out, 'cover')[0]['state'], COVER_UNAVAILABLE)

    def test_epic_only_without_steam_account_library_covers_offline_and_logout(self):
        """Item 15: no Steam account at all - the Epic library alone is the catalog (names, covers), also after an offline
        start from the cache; Epic's logout leaves no library (signed out, not empty)."""
        srv = self.server()
        out, _ = self.harness('epic', 'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'catalog', 'cover', GAME_A, 8000,
                              'large', GAME_A, 1, 8000, server=srv); srv.close()
        cat = self.ops_of(out, 'catalog')[0]
        self.assertEqual((cat['rc'], cat['total'], cat['providers'], cat['parts']), (3, 3, 2, 2))
        self.assertEqual(sorted(r['name'] for r in cat['rows']), ['Dodatek Pierwszy', 'Gra Pierwsza', 'Gra Ubisoft'])
        self.assertEqual(self.ops_of(out, 'cover')[0]['state'], COVER_READY)
        self.assertEqual(self.ops_of(out, 'large')[0]['state'], COVER_READY)
        s = socket.socket(); s.bind(('127.0.0.1', 0)); closed = s.getsockname()[1]; s.close()
        out, _ = self.harness('epic', 'wait', RECONNECTING, 8000, 'waitattach', 3, 8000, 'cover', GAME_A, 8000, 'catalog', port=closed)
        self.assertEqual(self.ops_of(out, 'waitattach')[0]['entries'], 3)
        self.assertEqual(self.ops_of(out, 'cover')[0]['state'], COVER_READY)            # offline: the disk cache, no Steam account
        self.assertIn('Gra Pierwsza', {r['name'] for r in self.ops_of(out, 'catalog')[0]['rows']})
        srv = self.server()
        out, _ = self.harness('epic', 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'logout', 'wait', SIGNED_OUT, 8000,
                              'waitattach', 0, 5000, 'catalog', server=srv); srv.close()
        cat = self.ops_of(out, 'catalog')[-1]
        self.assertEqual((cat['rc'], cat['total'], cat['parts']), (-1, 0, 0))           # no catalog at all

    def test_installed_title_cover_and_sign_in_gate_survive_logout_and_epic_cache_clear(self):
        """Backlog defect: an installed game of a signed-out provider kept no name. Its title (titles.bin) and cover (disk
        cache) stay after Epic's logout; a launch asks to sign in to Epic. "Wyczyść cache" of Epic drops only its caches."""
        srv = self.server()
        out, diags = self.harness('epic', 'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'title', GAME_A, 'cover', GAME_A, 8000,
                                  'gate', GAME_A, 'gate', 20, 'clearcache', 'status', 'title', GAME_A, server=srv)
        t, g = self.ops_of(out, 'title'), self.ops_of(out, 'gate')
        self.assertEqual((t[0]['keep'], t[0]['rc'], t[0]['name']), (0, 0, 'Gra Pierwsza'))
        self.assertEqual((g[0]['known'], g[0]['sign_in']), (1, -1))
        self.assertEqual(g[1]['sign_in'], 0)                                            # a Steam game without a Steam account: sign in to Steam
        self.assertEqual(self.ops_of(out, 'clearcache')[0], {'op': 'clearcache', 'rc': 0, 'state': 2})
        names = sorted(p.name for p in self.store.iterdir())
        self.assertFalse([n for n in names if n in ('epic-art.bin', 'metadata-epic.bin') or n == 'epic-catalog.bin'], names)
        self.assertIn('epic-session.bin', names); self.assertIn('titles.bin', names); self.assertIn('epic-cover-index.bin', names)
        self.assertEqual(self.ops_of(out, 'status')[0]['attached'], 3)                  # the library in RAM stays
        self.assertEqual(self.ops_of(out, 'title')[1]['rc'], 0)
        self.assertIn(('epic.library', 14, 0), diags)
        out, _ = self.harness('epic', 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000, 'logout', 'wait', SIGNED_OUT, 8000, 'waitattach', 0, 5000,
                              'title', GAME_A, 'gate', GAME_A, 'cover', GAME_A, 8000, server=srv)
        srv.close()
        t, g = self.ops_of(out, 'title')[0], self.ops_of(out, 'gate')[0]
        self.assertEqual((t['rc'], t['name']), (2, 'Gra Pierwsza'))                     # kept title, the provider is signed out
        self.assertEqual((g['known'], g['sign_in']), (0, 1))                            # launch: "Zaloguj się do Epic Games"
        self.assertEqual(self.ops_of(out, 'cover')[0]['state'], COVER_READY)            # the disk cache, no account
        self.assertIn('titles.bin', [p.name for p in self.store.iterdir()])

    def test_expired_and_cancelled_device_codes(self):
        srv = self.server(pending=1000, device_expires=[1, 600])
        out, _ = self.harness('commit', 'epic', 'login', 'wait', EXPIRED, 8000, 'login', 'wait', WAITING, 3000, 'cancel', 'wait', CANCELLED, 3000,
                              server=srv)
        srv.close()
        w = self.ops_of(out, 'wait')
        self.assertEqual([x['state'] for x in w], [EXPIRED, WAITING, CANCELLED])
        self.assertEqual([x['qr'] for x in w], ['', 'https://www.epicgames.com/activate?userCode=ABCD1234', ''])
        self.assertFalse((self.store / 'epic-session.bin').exists())

    def test_queued_logout_is_never_replaced(self):
        """Regression: a command queued right after the confirmed logout (sync, login) used to replace it, so the player
        stayed signed in. The logout runs; a later sync is dropped, a later login runs after it."""
        srv = self.server(pending=1000)
        out, diags = self.harness('commit', 'epic', 'code', CODE, 'wait', SIGNED_IN, 15000, 'waitattach', 3, 8000,
                                  'logout', 'sync', 'wait', SIGNED_OUT, 8000, 'waitattach', 0, 5000,
                                  'code', CODE, 'wait', SIGNED_IN, 15000, 'logout', 'login', 'wait', WAITING, 8000, 'cancel', 'wait', CANCELLED, 3000,
                                  server=srv)
        srv.close()
        w = self.ops_of(out, 'wait')
        self.assertEqual([x['state'] for x in w], [SIGNED_IN, SIGNED_OUT, SIGNED_IN, WAITING, CANCELLED])
        self.assertEqual((w[1]['attached'], w[1]['games'], w[1]['error']), (0, 0, ERR_NONE))
        self.assertEqual(self.ops_of(out, 'waitattach')[-1]['entries'], 0)
        self.assertEqual(sum(1 for d in diags if d == ('epic.library', 10, 0)), 2)   # both logouts completed
        self.assertEqual(len(srv.find(ACCOUNT_HOST, '/account/api/oauth/sessions/kill/', 'DELETE')), 2)
        self.assertFalse((self.store / 'epic-session.bin').exists())

    def test_cancelled_code_login_is_cancelled_not_failed(self):
        """Regression: cancelling an authorization-code login in flight ended as FAILED with a service error."""
        srv = self.server(code_delay=3)
        out, _ = self.harness('commit', 'epic', 'code', CODE, 'wait', SIGNED_IN, 600, 'cancel', 'wait', CANCELLED, 6000, server=srv)
        srv.close()
        w = self.ops_of(out, 'wait')
        self.assertEqual(w[0]['phase'], 3)                                              # the code request is in flight (EPIC_PHASE_CODE)
        self.assertEqual((w[1]['state'], w[1]['error'], w[1]['phase']), (CANCELLED, ERR_NONE, 0))
        self.assertFalse((self.store / 'epic-session.bin').exists())


if __name__ == '__main__':
    unittest.main()
