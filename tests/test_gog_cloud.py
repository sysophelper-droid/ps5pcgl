"""GOG Cloud saves through the download manager (docs/GOG_CLOUD.md, src/gog_cloud.c + the GOG Cloud thread of
download_manager.c): the game's client secret from the build meta, the game client token (auth.gog.com, refresh_token grant
with without_new_session=1), remote-config locations (<?SAVED_GAMES?>, <?INSTALL?>, __default, enabled false), the listing
(404 = empty, the deleted-file marker skipped), uploads (gzip, Etag = MD5 of the body, X-Object-Meta-LocalLastModified,
Galaxy user agent), downloads (gzip decoded, backups, local files the Cloud lacks removed after a backup, mtime from the
header), DELETE of saves removed on the console, the GCB1 baseline (no baseline with saves on both sides = conflict, a later
change on one side = automatic transfer, both sides = conflict) and the decision screen (keep console / keep Cloud).
A GOG game is installed first by the same fake as tests/test_gog_install.py. ASan/UBSan; memory back to 0; no token,
user id, client secret or file name in the output."""
import gzip
import hashlib
import json
import os
from pathlib import Path
import threading
import time
import unittest
import urllib.parse

from tests import test_gog_install as gi
from tests.test_gog_install import FakeGog, GogInstallTests, md5, payload, GAME, BASE, INTERNAL, DONE, TOKEN, REFRESH

AUTH, CONFIG, STORE = 'auth.gog.com', 'remote-config.gog.com', 'cloudstorage.gog.com'
CLIENT = '51153410217180642'
GAME_TOKEN, GAME_USER = 'gameClientAccessTok', '48628349957132247'
CLOUD_IDLE, CLOUD_RUNNING, CLOUD_DECISION, CLOUD_DONE, CLOUD_FAILED = range(5)
S_NONE, S_UP_TO_DATE, S_READY, S_CONFLICT = 0, 2, 3, 4
KEEP_LOCAL, KEEP_CLOUD = 1, 2
BEFORE, AFTER = 1, 2
gi.HOSTS[:] = gi.HOSTS + [AUTH, CONFIG, STORE]


class FakeCloud(FakeGog):
    def __init__(self, *a, **k):
        super().__init__(*a, **k)
        self.store = {}            # name -> (gzip body, hash, last_modified header)
        self.config = {'content': {'Windows': {'cloudStorage': {'enabled': True, 'locations': [
            {'name': 'saves', 'location': '<?SAVED_GAMES?>/Sugar Game'}, {'name': 'cfg', 'location': '<?INSTALL?>/config'}]}}}}
        self.cloud_log = []

    def serve(self, conn):   # PUT bodies: read Content-Length bytes after the head
        import ssl
        try:
            conn.settimeout(10)
            with conn, self.ctx.wrap_socket(conn, server_side=True) as tls:
                data = b''
                while b'\r\n\r\n' not in data:
                    part = tls.recv(4096)
                    if not part: return
                    data += part
                head, body = data.split(b'\r\n\r\n', 1)
                lines = head.decode('latin-1').split('\r\n')
                method, target, _ = lines[0].split(' ')
                headers = {k.strip().lower(): v.strip() for k, v in (l.split(':', 1) for l in lines[1:])}
                need = int(headers.get('content-length', '0'))
                while len(body) < need:
                    part = tls.recv(65536)
                    if not part: return
                    body += part
                status, payload_, extra = self.route2(method, target, headers, body)
                tls.sendall(('HTTP/1.1 %d X\r\nContent-Length: %d\r\nConnection: close\r\n%s\r\n' % (status, len(payload_), ''.join(h + '\r\n' for h in extra))).encode() + payload_)
        except (OSError, ssl.SSLError):
            pass
        except Exception as e:  # noqa: BLE001
            self.errors.append(e)

    def route2(self, method, target, headers, body):
        host = headers.get('host'); path, _, query = target.partition('?')
        if host == AUTH and path == '/token':
            q = dict(urllib.parse.parse_qsl(query))
            with self.lock: self.cloud_log.append(('token', q))
            if q.get('client_id') == CLIENT and q.get('client_secret') == 'c' * 64 and q.get('refresh_token') == REFRESH and q.get('without_new_session') == '1':
                return 200, json.dumps({'access_token': GAME_TOKEN, 'refresh_token': REFRESH, 'user_id': GAME_USER, 'expires_in': 3600, 'token_type': 'bearer'}).encode(), []
            return 401, b'{}', []
        if host == CONFIG:
            if path == '/components/galaxy_client/clients/' + CLIENT: return 200, json.dumps(self.config).encode(), []
            return 404, b'', []
        if host == STORE:
            prefix = '/v1/%s/%s' % (GAME_USER, CLIENT)
            with self.lock: self.cloud_log.append((method, path, dict(headers), body))
            if headers.get('authorization') != 'Bearer ' + GAME_TOKEN or GOG_AGENT not in headers.get('user-agent', ''): return 401, b'', []
            if path == prefix and method == 'GET':
                if not self.store: return 404, b'', []
                items = [{'name': n, 'hash': h, 'last_modified': '2026-10-20T10:00:00+00:00'} for n, (b, h, lm) in sorted(self.store.items())]
                items.append({'name': 'saves/ghost.sav', 'hash': 'aadd86936a80ee8a369579c3926f1b3c', 'last_modified': '2026-10-20T10:00:00+00:00'})
                return 200, json.dumps(items).encode(), []
            if path.startswith(prefix + '/'):
                name = urllib.parse.unquote(path[len(prefix) + 1:])
                if method == 'PUT':
                    self.store[name] = (body, md5(body), headers.get('x-object-meta-locallastmodified', '')); return 201, b'', []
                if method == 'DELETE': return (204, b'', []) if self.store.pop(name, None) else (404, b'', [])
                if method == 'GET' and name in self.store:
                    b, h, lm = self.store[name]
                    return 200, b, ['Content-Encoding: gzip', 'X-Object-Meta-LocalLastModified: ' + (lm or '2026-10-21T08:30:00+00:00')]
            return 404, b'', []
        status, data = self.route(method, target, headers)
        return status, data, []

    def put_cloud(self, name, data, lm='2026-10-21T08:30:00+00:00'):
        b = gzip.compress(data, 6, mtime=0); self.store[name] = (b, md5(b), lm)


GOG_AGENT = 'GOGGalaxyCommunicationService/2.0.13.27'


class GogCloudTests(GogInstallTests):
    """Reuses the install fixture (binary, certificates, builds); only the Cloud tests below run here."""
    def server(self, build=None):
        self.srv = FakeCloud(self.certs, build or self.v1, self.deps); return self.srv

    def install(self):
        srv = self.server()
        out = self.run_dm('gogready:1', 'start', 'install:%d:%d' % (GAME, INTERNAL), 'wait:%d:%d:60000' % (GAME, DONE), 'end')
        self.assertEqual(self.find(out, 'wait')['state'], DONE)
        return srv

    def saves_dir(self):
        return self.work / 'prospero/prefixes/gog-1/drive_c/users/prospero/Saved Games/Sugar Game'

    def cloud(self, *cmds):
        out = self.run_dm('gogready:1', 'start', *cmds, 'end')
        for secret in (GAME_TOKEN, GAME_USER, CLIENT, 'slot1.sav', 'game.ini'):
            self.assertNotIn(secret, json.dumps(out))
        return out

    def test_first_upload_then_download_conflict_and_choices(self):
        srv = self.install()
        saves = self.saves_dir(); saves.mkdir(parents=True)
        (saves / 'slot1.sav').write_bytes(payload(3000, 's1'))
        (saves / 'deep').mkdir(); (saves / 'deep/slot2.sav').write_bytes(b'two')
        (self.game() / 'config').mkdir(); (self.game() / 'config/game.ini').write_bytes(b'[video]\nw=1920\n')
        # 1. Cloud empty (404): the console's saves go up, gzip with the Galaxy headers.
        out = self.cloud('cloud:%d:%d' % (GAME, AFTER), 'cloudwait:%d:60000' % CLOUD_DONE)
        w = self.find(out, 'cloudwait'); self.assertEqual((w['state'], w['failure'], w['uploaded']), (CLOUD_DONE, 0, 3), w)
        self.assertEqual(sorted(srv.store), ['cfg/game.ini', 'saves/deep/slot2.sav', 'saves/slot1.sav'])
        self.assertEqual(gzip.decompress(srv.store['saves/slot1.sav'][0]), payload(3000, 's1'))
        put = next(e for e in srv.cloud_log if e[0] == 'PUT' and e[1].endswith('slot1.sav'))
        self.assertEqual(put[2]['content-encoding'], 'gzip'); self.assertEqual(put[2]['etag'], md5(put[3]))
        self.assertIn(GOG_AGENT, put[2]['x-object-meta-user-agent']); self.assertRegex(put[2]['x-object-meta-locallastmodified'], r'^\d{4}-\d\d-\d\dT')
        token = next(q for k, q in ((e[0], e[1]) for e in srv.cloud_log if e[0] == 'token'))
        self.assertEqual(token['grant_type'], 'refresh_token')
        # 2. Nothing changed: up to date, nothing sent.
        n = len([e for e in srv.cloud_log if e[0] in ('PUT', 'DELETE')])
        out = self.cloud('cloud:%d:%d' % (GAME, BEFORE), 'cloudwait:%d:60000' % CLOUD_DONE)
        self.assertEqual(self.find(out, 'cloudwait')['status'], S_UP_TO_DATE)
        self.assertEqual(len([e for e in srv.cloud_log if e[0] in ('PUT', 'DELETE')]), n)
        # 3. Another device changed a save and removed one: downloaded before the start, the removed one backed up and gone.
        srv.put_cloud('saves/slot1.sav', b'from the PC'); del srv.store['saves/deep/slot2.sav']
        out = self.cloud('cloud:%d:%d' % (GAME, BEFORE), 'cloudwait:%d:60000' % CLOUD_DONE)
        w = self.find(out, 'cloudwait'); self.assertEqual((w['state'], w['downloaded']), (CLOUD_DONE, 1), w)
        self.assertEqual((saves / 'slot1.sav').read_bytes(), b'from the PC')
        self.assertFalse((saves / 'deep/slot2.sav').exists())
        self.assertEqual(int((saves / 'slot1.sav').stat().st_mtime), 1792571400)   # 2026-10-21T08:30:00Z
        backup = next(self.work.rglob('cloud/gog-1/backup'))
        self.assertEqual((backup / 'saves/slot1.sav').read_bytes(), payload(3000, 's1'))
        self.assertEqual((backup / 'saves/deep/slot2.sav').read_bytes(), b'two')
        # 4. The console removed a save: DELETE in the Cloud.
        (self.game() / 'config/game.ini').unlink()
        out = self.cloud('cloud:%d:%d' % (GAME, AFTER), 'cloudwait:%d:60000' % CLOUD_DONE)
        self.assertEqual(self.find(out, 'cloudwait')['state'], CLOUD_DONE)
        self.assertNotIn('cfg/game.ini', srv.store)
        # 5. Both sides changed: the decision; "keep console" uploads, then both changed again and "keep Cloud" downloads.
        (saves / 'slot1.sav').write_bytes(b'console 2'); srv.put_cloud('saves/slot1.sav', b'pc 2')
        out = self.cloud('cloud:%d:%d' % (GAME, BEFORE), 'cloudwait:%d:60000' % CLOUD_DECISION, 'resolve:%d:1' % KEEP_LOCAL, 'cloudwait:%d:60000' % CLOUD_DONE)
        d = self.find(out, 'cloudwait', 0); self.assertEqual((d['state'], d['status']), (CLOUD_DECISION, S_CONFLICT), d)
        self.assertEqual(self.find(out, 'cloudwait', 1)['state'], CLOUD_DONE)
        self.assertEqual(gzip.decompress(srv.store['saves/slot1.sav'][0]), b'console 2')
        (saves / 'slot1.sav').write_bytes(b'console 3'); srv.put_cloud('saves/slot1.sav', b'pc 3')
        out = self.cloud('cloud:%d:%d' % (GAME, BEFORE), 'cloudwait:%d:60000' % CLOUD_DECISION, 'resolve:%d:1' % KEEP_CLOUD, 'cloudwait:%d:60000' % CLOUD_DONE)
        self.assertEqual(self.find(out, 'cloudwait', 1)['state'], CLOUD_DONE)
        self.assertEqual((saves / 'slot1.sav').read_bytes(), b'pc 3')

    def test_first_sync_with_saves_on_both_sides_is_a_conflict_and_disabled_cloud(self):
        srv = self.install()
        saves = self.saves_dir(); saves.mkdir(parents=True); (saves / 'slot1.sav').write_bytes(b'console')
        srv.put_cloud('saves/slot1.sav', b'cloud')
        out = self.cloud('cloud:%d:%d' % (GAME, BEFORE), 'cloudwait:%d:60000' % CLOUD_DECISION, 'dismiss')
        self.assertEqual(self.find(out, 'cloudwait')['state'], CLOUD_DECISION)
        self.assertEqual((saves / 'slot1.sav').read_bytes(), b'console')   # nothing changed before the choice
        srv.config = {'content': {'Windows': {'cloudStorage': {'enabled': False}}}}
        out = self.cloud('cloud:%d:%d' % (GAME, BEFORE), 'cloudwait:%d:60000' % CLOUD_DONE)
        w = self.find(out, 'cloudwait'); self.assertEqual((w['state'], w['status']), (CLOUD_DONE, S_NONE), w)

    def test_default_location_and_signed_out(self):
        srv = self.install()
        srv.config = {'content': {'Windows': {'cloudStorage': {'enabled': True, 'locations': []}}}}
        d = self.work / ('prospero/prefixes/gog-1/drive_c/users/prospero/AppData/Local/GOG.com/Galaxy/Applications/%s/Storage/Shared/Files' % CLIENT)
        d.mkdir(parents=True); (d / 'auto.sav').write_bytes(b'auto')
        out = self.cloud('cloud:%d:%d' % (GAME, AFTER), 'cloudwait:%d:60000' % CLOUD_DONE)
        self.assertEqual(self.find(out, 'cloudwait')['uploaded'], 1)
        self.assertEqual(list(srv.store), ['__default/auto.sav'])
        out = self.run_dm('start', 'cloud:%d:%d' % (GAME, BEFORE), 'end')
        self.assertEqual(self.find(out, 'cloud')['rc'], -1)   # ENOTCONN: GOG not signed in



def load_tests(loader, tests, pattern):
    """Only the Cloud tests (the inherited install tests run in tests.test_gog_install)."""
    suite = unittest.TestSuite()
    for name in sorted(n for n in vars(GogCloudTests) if n.startswith('test_')): suite.addTest(GogCloudTests(name))
    return suite


if __name__ == '__main__':
    unittest.main()
