"""Game tiles: "Usuń kafelek", the persistent opt-out and tile detection (src/psfwd_tile.c,
docs/GAME_TILES.md). ShadowMountPlus is a stateful fake that, like the real scanner, registers every
tile folder under /data/homebrew that is missing from app.db - the reason removed tiles came back."""
import errno
import json
import os
from pathlib import Path
import shutil
import socket
import tempfile
import threading
import unittest

from tests.test_psfwd_tile import ENV, FWD, build_services, re_header
import subprocess

READY, PENDING, UNREGISTERED, UNKNOWN, COLLISION, LEFTOVER, NONE = 1, 2, 3, 4, 5, 6, 0
SMP_ABSENT, SMP_PENDING, SMP_READY, SMP_COLLISION, SMP_UNAVAILABLE = 1, 2, 3, 4, 0
STAGE_DONE = 8


class FakeSmp:
    """ShadowMountPlus API on 127.0.0.1: games, manual/add, manual/remove, scan, games/uninstall."""
    def __init__(self, homebrew):
        self.homebrew = homebrew; self.rows = {}; self.sources = set(); self.log = []; self.errors = []; self.lock = threading.Lock()
        self.sock = socket.socket(); self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(('127.0.0.1', 0)); self.sock.listen(16); self.sock.settimeout(0.2); self.port = self.sock.getsockname()[1]
        self.stop = False; self.thread = threading.Thread(target=self.run, daemon=True); self.thread.start()
    def close(self):
        self.stop = True; self.thread.join(5); self.sock.close()
    def run(self):
        while not self.stop:
            try: conn, _ = self.sock.accept()
            except OSError: continue
            with conn:
                try: self.handle(conn)
                except Exception as e: self.errors.append(e)
    # --- SMP model -------------------------------------------------------------------------
    def row(self, title, installed, managed=True, available=True):
        path = f'{self.homebrew}/{title}'
        return {'title_id': title, 'path': path, 'runtime_path': path, 'managed': managed, 'installed': installed,
                'mounted': installed, 'source_available': available, 'source_type': 'folder'}
    def scan(self):
        """Every folder with sce_sys/param.json not installed in app.db is registered (sm_scan.c)."""
        if not self.homebrew.exists(): return
        for d in self.homebrew.iterdir():
            if d.name.startswith('.') or not (d / 'sce_sys/param.json').is_file(): continue
            r = self.rows.get(d.name)
            if r and r['installed'] and r['managed']: continue
            self.rows[d.name] = self.row(d.name, True)
    def menu_delete(self, title):
        """The user deletes the tile in the PS5 menu: app.db row gone, the folder stays."""
        with self.lock: self.rows[title] = self.row(title, False)
    def handle(self, conn):
        data = b''
        while b'\r\n\r\n' not in data: data += conn.recv(4096)
        head, _, body = data.partition(b'\r\n\r\n')
        length = int(re_header(head, b'content-length'))
        while len(body) < length: body += conn.recv(4096)
        path = head.split(b' ')[1].decode(); doc = json.loads(body)
        with self.lock:
            self.log.append((path, doc)); reply = {'status': 0}
            if path == '/api/v1/games': reply = {'status': 0, 'games': list(self.rows.values())}
            elif path == '/api/v1/manual/add':
                self.sources.add(doc['path']); t = doc['path'].rsplit('/', 1)[1]
                self.rows[t] = self.row(t, False)
            elif path == '/api/v1/scan': self.scan()
            elif path == '/api/v1/manual/remove': self.sources.discard(doc['path'])
            elif path == '/api/v1/games/uninstall':
                t = doc['title_id']
                if t in self.rows: self.rows[t] = self.row(t, False, managed=False, available=False)
        payload = json.dumps(reply).encode()
        conn.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n' % len(payload) + payload)
    def calls(self): return [p for p, _ in self.log]


class TileRemovalTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.bin = Path(cls.tmp.name) / 'services'; build_services(cls.bin)
    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()
    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name)); self.homebrew = self.work / 'homebrew'; self.private = self.work / 'private'
        self.smp = None
    def tearDown(self):
        if self.smp: self.smp.close(); self.assertEqual(self.smp.errors, [])
        shutil.rmtree(self.work, ignore_errors=True)
    def start_smp(self):
        self.smp = FakeSmp(self.homebrew); return self.smp
    def run_bin(self, *args, smp=True):
        env = dict(ENV)
        if smp and self.smp: env['WPF_PORT_10101'] = str(self.smp.port)
        out = subprocess.run([str(self.bin), *map(str, args), f'--homebrew={self.homebrew}', f'--private={self.private}'],
                             capture_output=True, env=env, timeout=60)
        self.assertEqual(out.returncode, 0, out.stderr.decode(errors='replace'))
        r = json.loads(out.stdout); self.assertEqual(r['managed_end'], 0); return r
    def tile(self, action, appid, extra='-', name='Half-Life 2', user=False, smp=True):
        args = ['tile', action, appid, FWD / 'template' if action in ('create', 'install') else extra, name, '180x270']
        if user: args.append('--user')
        return self.run_bin(*args, smp=smp)
    def status(self, appid, smp=True):
        return self.run_bin('tile', 'status' if smp else 'status-offline', appid, '-', smp=smp)
    def optout(self): return (self.private / 'tiles-optout.lst').read_text()

    # ---- opt-out list ------------------------------------------------------------------------
    def test_optout_list_format_and_limits(self):
        self.assertEqual(self.tile('optout-get', 220)['rc'], 0)
        self.assertFalse((self.private / 'tiles-optout.lst').exists())
        self.assertEqual(self.tile('optout-clear', 220)['rc'], 0)   # clearing nothing writes nothing
        self.assertFalse((self.private / 'tiles-optout.lst').exists())
        self.assertEqual(self.tile('optout-set', 220, 'PPSA99200')['rc'], 0)
        self.assertEqual(self.tile('optout-set', 0x10000005)['rc'], 0)   # any provider's game id
        self.assertEqual(self.optout(), 'ps5pcgl-tile-optout/1\n220 PPSA99200\n268435461 -\n')
        self.assertEqual(oct((self.private / 'tiles-optout.lst').stat().st_mode & 0o777), '0o600')
        r = self.tile('optout-get', 220); self.assertEqual((r['rc'], r['title']), (1, 'PPSA99200'))
        r = self.tile('optout-get', 0x10000005); self.assertEqual((r['rc'], r['title']), (1, ''))
        self.assertEqual(self.tile('optout-set', 220, 'PPSA99201')['rc'], 0)   # replaced, not duplicated
        self.assertEqual(self.optout().count('\n220 '), 1)
        self.assertEqual(self.tile('optout-clear', 220)['rc'], 0)
        self.assertEqual(self.tile('optout-get', 220)['rc'], 0)
        self.assertEqual(self.optout(), 'ps5pcgl-tile-optout/1\n268435461 -\n')
        for bad in ('PPSA99587', 'PPSA99203', 'XX'):
            r = self.tile('optout-set', 221, bad); self.assertEqual((r['rc'], r['errno']), (-1, errno.EINVAL), bad)
        r = self.tile('optout-set', 0); self.assertEqual((r['rc'], r['errno']), (-1, errno.EINVAL))
        # Malformed lines are dropped, valid ones kept.
        (self.private / 'tiles-optout.lst').write_text('ps5pcgl-tile-optout/1\n7 PPSA99210\nx y\n0 -\n99999999999 -\n8 PPSA99587\n9 -\n')
        self.assertEqual((self.tile('optout-get', 7)['rc'], self.tile('optout-get', 8)['rc'], self.tile('optout-get', 9)['rc']), (1, 0, 1))
        self.assertEqual(self.tile('optout-set', 10)['rc'], 0)
        self.assertEqual(self.optout(), 'ps5pcgl-tile-optout/1\n7 PPSA99210\n9 -\n10 -\n')
        # A foreign/damaged list: get fails (auto creation treats it as opted out), set replaces it.
        (self.private / 'tiles-optout.lst').write_text('garbage\n')
        r = self.tile('optout-get', 7); self.assertEqual((r['rc'], r['errno']), (-1, errno.EBADMSG))
        self.assertEqual(self.tile('optout-set', 11)['rc'], 0)
        self.assertEqual(self.optout(), 'ps5pcgl-tile-optout/1\n11 -\n')
        self.assertFalse(any(p.name.endswith('.tmp') for p in self.private.iterdir()))

    # ---- automatic creation respects the opt-out ---------------------------------------------
    def test_automatic_creation_respects_the_user_removal(self):
        smp = self.start_smp()
        self.assertEqual(self.tile('optout-set', 220, 'PPSA99200')['rc'], 0)
        for action in ('create', 'install'):
            r = self.tile(action, 220); self.assertEqual((r['rc'], r['errno'], r['smp_state']), (-1, errno.ECANCELED, -1), action)
        self.assertFalse(self.homebrew.exists() and any(self.homebrew.iterdir()))
        self.assertEqual(smp.log, [])
        # Damaged list: fail safe, nothing created.
        (self.private / 'tiles-optout.lst').write_text('garbage\n')
        self.assertEqual(self.tile('install', 220)['errno'], errno.ECANCELED)
        self.tile('optout-set', 220, 'PPSA99200')
        # "Utwórz kafelek" (user) creates it and clears the opt-out; other games' entries stay.
        self.tile('optout-set', 221)
        r = self.tile('install', 220, user=True); self.assertEqual((r['rc'], r['title'], r['smp_state']), (0, 'PPSA99200', 0))
        self.assertEqual(self.tile('optout-get', 220)['rc'], 0); self.assertEqual(self.tile('optout-get', 221)['rc'], 1)
        # Automatic again after that (e.g. update finished): allowed, replaces in place.
        r = self.tile('install', 220); self.assertEqual((r['rc'], r['title'], r['replaced']), (0, 'PPSA99200', 1))
        r = self.tile('create', 221, user=True); self.assertEqual(r['rc'], 0)
        self.assertEqual(self.tile('optout-get', 221)['rc'], 0)

    # ---- detection ----------------------------------------------------------------------------
    def test_status_reports_folder_and_registration(self):
        r = self.status(220, smp=False)
        self.assertEqual((r['rc'], r['state'], r['smp'], r['user_removed'], r['title']), (0, NONE, SMP_UNAVAILABLE, 0, ''))
        self.assertEqual(self.tile('create', 220)['title'], 'PPSA99200')
        r = self.status(220, smp=False); self.assertEqual((r['state'], r['title']), (UNKNOWN, 'PPSA99200'))
        r = self.status(220); self.assertEqual((r['state'], r['smp']), (UNKNOWN, SMP_UNAVAILABLE))   # SMP not answering
        smp = self.start_smp()
        r = self.status(220); self.assertEqual((r['state'], r['smp'], r['title']), (UNREGISTERED, SMP_ABSENT, 'PPSA99200'))
        smp.rows['PPSA99200'] = smp.row('PPSA99200', False)
        self.assertEqual(self.status(220)['state'], PENDING)
        with smp.lock: smp.scan()
        r = self.status(220); self.assertEqual((r['state'], r['smp']), (READY, SMP_READY))
        smp.rows['PPSA99200']['path'] = '/user/app/PPSA99200'
        self.assertEqual(self.status(220)['state'], COLLISION)
        self.assertEqual(self.status(221)['state'], NONE)
        self.assertEqual([p for p in smp.calls() if p != '/api/v1/games'], [])   # detection never changes SMP

    # ---- "Usuń kafelek" -----------------------------------------------------------------------
    def test_user_removal_stops_the_rescan_from_bringing_it_back(self):
        smp = self.start_smp()
        self.assertEqual(self.tile('install', 220, user=True)['title'], 'PPSA99200')
        self.assertEqual(self.tile('install', 221, user=True)['title'], 'PPSA99201')
        foreign = self.homebrew / 'PPSA99204'; (foreign / 'sce_sys').mkdir(parents=True); (foreign / 'sce_sys/param.json').write_text('{}')
        games = self.work / 'games/steam-220'; games.mkdir(parents=True); (games / 'game.exe').write_bytes(b'MZ')
        self.assertEqual(self.status(220)['state'], READY)
        # The reported bug: deleted in the PS5 menu, the next SMP scan installs the folder again.
        smp.menu_delete('PPSA99200'); self.assertEqual(self.status(220)['state'], PENDING)
        with smp.lock: smp.scan()
        self.assertEqual(self.status(220)['state'], READY)
        # "Usuń kafelek": folder gone, SMP source removed and uninstalled, opt-out with its ID.
        smp.log.clear()
        r = self.tile('remove-user', 220); self.assertEqual((r['rc'], r['title'], r['smp_state']), (0, 'PPSA99200', STAGE_DONE))
        self.assertEqual(smp.log, [('/api/v1/manual/remove', {'path': f'{self.homebrew}/PPSA99200'}),
                                   ('/api/v1/games/uninstall', {'title_id': 'PPSA99200'})])
        self.assertFalse((self.homebrew / 'PPSA99200').exists())
        self.assertEqual(sorted(p.name for p in self.homebrew.iterdir()), ['PPSA99201', 'PPSA99204'])
        self.assertTrue((games / 'game.exe').is_file())
        self.assertEqual(self.optout(), 'ps5pcgl-tile-optout/1\n220 PPSA99200\n')
        with smp.lock: smp.scan()
        r = self.status(220); self.assertEqual((r['state'], r['user_removed'], r['smp']), (NONE, 1, SMP_ABSENT))
        self.assertEqual(self.status(221)['state'], READY)
        # Idempotent: nothing left, only a query; no mutating call.
        smp.log.clear()
        r = self.tile('remove-user', 220); self.assertEqual((r['rc'], r['title']), (1, ''))
        self.assertEqual(smp.calls(), ['/api/v1/games'])
        # And automatic creation keeps away from it.
        self.assertEqual(self.tile('install', 220)['errno'], errno.ECANCELED)
        self.assertFalse((self.homebrew / 'PPSA99200').exists())

    def test_leftover_registration_is_cleaned_by_a_second_removal(self):
        self.assertEqual(self.tile('create', 220, user=True)['title'], 'PPSA99200')
        smp = self.start_smp()
        with smp.lock: smp.scan()
        # SMP not answering during the removal: the folder goes, the registration stays.
        r = self.tile('remove-user', 220, smp=False); self.assertEqual((r['rc'], r['smp_state']), (0, 3))   # SMP_STAGE_UNCERTAIN
        self.assertEqual(self.optout(), 'ps5pcgl-tile-optout/1\n220 PPSA99200\n')
        r = self.status(220); self.assertEqual((r['state'], r['title'], r['user_removed']), (LEFTOVER, 'PPSA99200', 1))
        smp.log.clear()
        r = self.tile('remove-user', 220); self.assertEqual((r['rc'], r['title'], r['smp_state']), (0, 'PPSA99200', STAGE_DONE))
        self.assertEqual(smp.calls(), ['/api/v1/games', '/api/v1/manual/remove', '/api/v1/games/uninstall'])
        self.assertEqual(self.status(220)['state'], NONE)
        # Another app took the ID meanwhile: never deregistered by us.
        smp.rows['PPSA99200'] = smp.row('PPSA99200', True)
        other = self.homebrew / 'PPSA99200'; (other / 'sce_sys').mkdir(parents=True); (other / 'sce_sys/param.json').write_text('{}')
        smp.log.clear()
        self.assertEqual(self.tile('remove-user', 220)['rc'], 1)
        self.assertEqual(smp.log, []); self.assertTrue(other.exists())
        self.assertEqual(self.status(220)['state'], NONE)

    def test_user_removal_refused_when_the_choice_cannot_be_saved(self):
        self.assertEqual(self.tile('create', 220, user=True)['title'], 'PPSA99200')
        self.private.write_text('not a directory')
        r = self.tile('remove-user', 220, smp=False); self.assertEqual(r['rc'], -1)
        self.assertTrue((self.homebrew / 'PPSA99200/forwarder.json').is_file())
        self.private.unlink()
        self.assertEqual(self.tile('remove-user', 220, smp=False)['rc'], 0)
        self.assertEqual(self.tile('remove-user-offline', 220, smp=False)['rc'], 1)
        r = self.tile('remove-user', 0, smp=False); self.assertEqual((r['rc'], r['errno']), (-1, errno.EINVAL))

    def test_game_uninstall_removal_keeps_the_opt_out_untouched(self):
        # psfwd_tile_remove (game uninstall) neither sets nor clears the user's choice.
        self.tile('create', 220, user=True)
        self.assertEqual(self.tile('remove-offline', 220)['rc'], 0)
        self.assertFalse((self.private / 'tiles-optout.lst').exists())
        self.tile('optout-set', 221); self.tile('create', 221, user=True); self.tile('optout-set', 221, 'PPSA99200')
        self.assertEqual(self.tile('remove-offline', 221)['rc'], 0)
        self.assertEqual(self.tile('optout-get', 221)['rc'], 1)


if __name__ == '__main__':
    unittest.main()
