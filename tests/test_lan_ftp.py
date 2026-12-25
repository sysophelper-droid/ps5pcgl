"""Real IPv4 sockets and ftplib against lan_ftp.c, lan_fs.c and the HTTP pairing owner (ASan/UBSan)."""
import errno
import ftplib
import io
import json
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time
import unittest
from scripts import lan_assets
from urllib.parse import urlsplit

from tests.test_storage_targets import Image
from tests.test_lan_web import ROOT, SOURCES, Server, free_port_block, parse


class LanFtpTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.exe = Path(cls.tmp.name) / 'lan_ftp_asan'
        lan_assets.generate(cls.exe.parent)
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-pthread', '-DLAN_WEB_TEST=1', *getattr(cls, 'fs_flags', ()),
                        '-I', str(cls.exe.parent), '-I', str(ROOT / 'src'), str(ROOT / 'tests/lan_web_harness.c'),
                        *[str(ROOT / 'src' / name) for name in SOURCES], '-o', str(cls.exe)], check=True)

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name).resolve()
        self.data, self.mnt = root / 'data', root / 'mnt'
        self.private = self.data / 'ps5pcgamelauncher'
        self.local = self.private / 'local'
        self.usb = self.mnt / 'usb0'
        self.extended = self.mnt / 'ext0'
        self.m2 = self.mnt / 'ext1'
        for path in (self.local, self.usb, self.extended, self.m2):
            path.mkdir(parents=True)
        self.imports = self.usb / 'ps5pcgl-import'
        self.games = self.usb / 'GaMeS'
        self.games.mkdir()
        (self.games / 'Game').mkdir()
        (self.games / 'Game' / 'Title.exe').write_bytes(b'game')
        (self.local / 'Internal Game').mkdir()

    def start(self, *, anchor='-', lock=0, reserve=0, rate_window=0, idle=0, data_idle=0, entries=0, ports_busy=False, strict=False):
        self.base = free_port_block(30)
        self.server = Server(self.exe)
        self.addCleanup(self.finish)
        self.server.cmd('config', '127.0.0.1', anchor, 0, 0, lock, self.base, 0)
        self.server.cmd('mounts' if strict else 'roots', self.data, self.mnt)
        self.server.cmd('paths', self.private, self.local)
        self.server.cmd('reserve', reserve)
        self.server.cmd('ftp-timeouts', rate_window, idle, data_idle)
        self.server.cmd('faults', 0, 0, entries)
        if ports_busy:
            for port in range(self.base + 10, self.base + 20):
                sock = socket.socket()
                self.addCleanup(sock.close)
                sock.bind(('127.0.0.1', port))
                sock.listen(1)
        started = self.server.cmd('start', 'en')
        self.assertEqual(started['rc'], 0, started)
        self.http_port = urlsplit(started['url']).port
        self.code = started['code']
        ftp = self.server.cmd('ftp')
        if ports_busy:
            self.assertEqual((ftp['rc'], ftp['errno'], ftp['url']), (-1, errno.EADDRINUSE, ''))
            return
        self.assertEqual(ftp['rc'], 0, ftp)
        endpoint = urlsplit(ftp['url'])
        self.assertEqual(endpoint.hostname, '127.0.0.1')
        self.assertIn(endpoint.port, range(self.base + 10, self.base + 20))
        self.ftp_port = endpoint.port

    def finish(self):
        out, err = self.server.close()
        self.assertEqual(err, '')
        self.assertEqual(json.loads(out.splitlines()[-1]), {'memory_current': 0})

    def connect(self, login=True):
        ftp = ftplib.FTP(timeout=3)
        self.addCleanup(ftp.close)
        ftp.connect('127.0.0.1', self.ftp_port)
        if login:
            self.assertTrue(ftp.login('ps5', self.code).startswith('230 '))
        return ftp

    def web_request(self, path, body=b'', cookie=None, token=None, method='POST'):
        headers = [f'{method} {path} HTTP/1.1', f'Host: 127.0.0.1:{self.http_port}', f'Content-Length: {len(body)}']
        if cookie:
            headers.extend((f'Cookie: {cookie}', f'X-PCGL-Token: {token}'))
        with socket.create_connection(('127.0.0.1', self.http_port), 3) as sock:
            sock.sendall('\r\n'.join(headers).encode() + b'\r\n\r\n' + body)
            with sock.makefile('rb') as response:
                head = response.readline()
                while (line := response.readline()) and line != b'\r\n':
                    head += line
                self.assertEqual(line, b'\r\n')
                _, fields, _ = parse(head)
                return parse(head + line + response.read(int(fields['content-length'])))

    def web_login(self, code):
        return self.web_request('/api/login', f'code={code}'.encode())

    def web_auth(self):
        status, headers, body = self.web_login(self.code)
        self.assertEqual(status, 200)
        return {'cookie': headers['set-cookie'].split(';')[0], 'token': json.loads(body)['token']}

    def upload_file(self, ftp, name='file.bin', contents=b'abc\x00\xff'):
        return ftp.storbinary(f'STOR {name}', io.BytesIO(contents))

    def begin_upload(self, ftp, name, writers=1):
        ftp.voidcmd('TYPE I')
        data = ftp.transfercmd(f'STOR {name}')
        self.addCleanup(data.close)
        data.sendall(b'x' * 32768)
        end = time.monotonic() + 2
        while self.server.cmd('ftp-stats')['uploading'] < writers and time.monotonic() < end:
            time.sleep(.01)
        self.assertEqual(self.server.cmd('ftp-stats')['uploading'], writers)
        return data

    def test_mounted_exfat_both_protocols_and_strict_mount_detection(self):
        # A plain unmounted usb0 slot must disappear. Exercise actual exFAT
        # semantics on the two mounted slots, including renaming after fsync.
        usb = self.mnt / 'usb2'
        with Image(self, self.mnt, usb, 'ExFAT'), Image(self, self.mnt, self.m2, 'ExFAT'):
            self.start(strict=True)
            ftp = self.connect()
            self.assertEqual(set(ftp.nlst()), {'internal', 'usb2', 'm2'})
            auth = self.web_auth()
            payload = bytes(range(256)) * 2200
            for volume, drive, root in [('usb2', 18, usb), ('m2', 33, self.m2)]:
                game = 'Example' + volume
                q = f'?d={drive}&f={game}'
                self.assertEqual(self.web_request('/api/folder' + q + '&n=1', **auth)[0], 201)
                self.assertEqual(self.web_request('/api/file' + q + '&p=bin%2Ftitle.exe', payload,
                                                  method='PUT', **auth)[0], 201)
                # macOS can create AppleDouble metadata on exFAT. It is
                # outside the upload manifest and must block publication.
                extra = list((root / 'ps5pcgl-import' / game).rglob('._*'))
                if extra:
                    self.assertEqual(self.web_request('/api/add' + q, **auth)[0], 409)
                    for sidecar in extra:
                        self.assertEqual(sidecar.read_bytes()[:4], bytes.fromhex('00051607'))
                        sidecar.unlink()
                self.assertEqual(self.web_request('/api/add' + q, **auth)[0], 200)
                ftp.cwd(f'/{volume}/Games/{game}/bin')
                self.assertEqual(ftp.nlst(), ['title.exe'])
                self.assertEqual((root / 'Games' / game / 'bin/title.exe').read_bytes(), payload)
                self.upload_file(ftp, 'new.dat', payload)
                self.assertRaisesRegex(ftplib.error_perm, '^550 ', self.upload_file, ftp, 'NEW.DAT')
                self.assertEqual((root / 'Games' / game / 'bin/new.dat').read_bytes(), payload)
                st, _, body = self.web_request(f'/api/list?d={drive}&t=Games&p={game}%2Fbin&offset=0',
                                                method='GET', **auth)
                self.assertEqual(st, 200)
                self.assertEqual({e['name'] for e in json.loads(body)['entries']}, {'new.dat', 'title.exe'})
            ftp.quit()
            self.server.cmd('stop')

    def test_local_steam_files_import_and_direct_upload(self):
        self.start()
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        ftp.mkd('Local')
        for path in ('/usb0/ps5pcgl-import/Local', '/usb0/Games/Game'):
            ftp.cwd(path)
            ftp.mkd('steam_settings')
            for name in ('steam_appid.txt', 'steam_settings/config.ini'):
                self.assertTrue(self.upload_file(ftp, name, b'data').startswith('226 '))
            self.assertIn('steam_appid.txt', dict(ftp.mlsd()))
            self.assertIn('config.ini', dict(ftp.mlsd('steam_settings')))
        ftp.quit()
        self.assertEqual((self.imports / 'Local/steam_appid.txt').read_bytes(), b'data')
        self.assertEqual((self.games / 'Game/steam_settings/config.ini').read_bytes(), b'data')

    def test_existing_game_uploads_both_drives(self):
        (self.m2 / 'Games/Other').mkdir(parents=True)
        self.start()
        ftp = self.connect()
        for volume, name, game in [('usb0', 'Game', self.games / 'Game'), ('m2', 'Other', self.m2 / 'Games/Other')]:
            ftp.cwd(f'/{volume}/Games/{name}')
            ftp.mkd('mods')
            self.assertTrue(self.upload_file(ftp, 'mods/a.bin', b'123').startswith('226 '))
            self.assertEqual(dict(ftp.mlsd('mods'))['a.bin']['size'], '3')
            self.assertRaisesRegex(ftplib.error_perm, '^550 ', self.upload_file, ftp, 'mods/a.bin')
            self.assertEqual((game / 'mods/a.bin').read_bytes(), b'123')
            for cmd in ('DELE mods/a.bin', 'RNFR mods/a.bin', 'RMD mods', 'MKD .config'):
                self.assertRaisesRegex(ftplib.error_perm, '^550 ', ftp.sendcmd, cmd)
            self.assertRaisesRegex(ftplib.error_perm, '^550 ', ftp.retrbinary, 'RETR mods/a.bin', lambda b: None)
            for path in ('mods/../file', 'mods/bad.pcgl-part', 'mods/' + 'a' * 121,
                         f'/{volume}/Games/new/game.exe', f'/{volume}/Games/new'):
                self.assertRaisesRegex(ftplib.error_perm, '^550 ', self.upload_file, ftp, path)
        (self.m2 / 'Games/Other/link').symlink_to(self.private)
        self.assertRaisesRegex(ftplib.error_perm, '^550 ', self.upload_file, ftp, 'link/escaped.bin')
        self.assertFalse((self.private / 'escaped.bin').exists())
        ftp.cwd('/')
        self.m2.rename(self.mnt / 'detached')
        self.assertNotIn('m2', ftp.nlst())
        self.assertRaisesRegex(ftplib.error_perm, '^550 ', self.upload_file, ftp, '/m2/Games/Other/bad.bin')
        ftp.quit()

    def test_login_and_shared_lockout(self):
        self.start(lock=1200)
        ftp = self.connect(login=False)
        self.assertRaisesRegex(ftplib.error_perm, '^530 ', ftp.pwd)
        self.assertIn('EPSV', ftp.sendcmd('FEAT'))
        self.assertTrue(ftp.sendcmd('SYST').startswith('215 '))
        wrong_code = '000000' if self.code != '000000' else '111111'
        self.assertRaisesRegex(ftplib.error_perm, '^530 ', ftp.login, 'anonymous', self.code)
        self.assertRaisesRegex(ftplib.error_perm, '^530 ', ftp.login, 'ps5', wrong_code)
        self.assertEqual(self.web_login(wrong_code)[0], 403)
        self.assertEqual(self.web_login(wrong_code)[0], 403)
        self.assertRaisesRegex(ftplib.error_perm, '^530 Pairing temporarily locked', ftp.login, 'ps5', wrong_code)
        ftp.close()
        self.assertEqual(self.web_login(self.code)[0], 429)
        self.assertEqual(self.server.cmd('stats')['bad_codes'], 5)
        self.assertEqual(self.server.cmd('stats')['lockouts'], 1)
        ftp = self.connect(login=False)
        self.assertRaisesRegex(ftplib.error_perm, '^530 Pairing temporarily locked', ftp.login, 'ps5', self.code)
        ftp.close()
        time.sleep(1.25)
        ftp = self.connect()
        self.assertEqual(self.web_login(self.code)[0], 200)
        ftp.quit()

    def test_list_virtual_roots_pwd_and_metadata(self):
        self.start()
        ftp = self.connect()
        self.assertEqual(ftp.pwd(), '/')
        self.assertEqual(set(ftp.nlst()), {'internal', 'usb0', 'extended', 'm2'})
        self.assertEqual(ftp.sendcmd('CWD /usb0/'), '250 Directory changed.')
        self.assertEqual(ftp.pwd(), '/usb0')
        entries = dict(ftp.mlsd())
        self.assertEqual(set(entries), {'Games', 'ps5pcgl-import'})
        self.assertEqual(entries['Games']['type'], 'dir')
        self.assertEqual(ftp.nlst('Games'), ['Game'])
        self.assertEqual(ftp.nlst('/internal/Games'), ['Internal Game'])
        self.assertEqual(ftp.nlst('ps5pcgl-import'), [])
        output = []
        ftp.retrlines('LIST -la Games/Game', output.append)
        self.assertEqual(len(output), 1)
        self.assertRegex(output[0], r'^-r--r--r-- .* Title\.exe$')
        ftp.cwd('Games/Game')
        ftp.sendcmd('CDUP')
        self.assertEqual(ftp.pwd(), '/usb0/Games')
        ftp.sendcmd('CDUP')
        self.assertEqual(ftp.pwd(), '/usb0')
        ftp.quit()

    def test_upload_download_rename_and_remove(self):
        self.start()
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        self.assertEqual(ftp.mkd('Game folder'), '/usb0/ps5pcgl-import/Game folder')
        ftp.cwd('Game folder')
        payload = bytes(range(256)) * 2600
        self.assertTrue(self.upload_file(ftp, 'game.bin', payload).startswith('226 '))
        self.assertEqual(ftp.size('game.bin'), len(payload))
        self.assertRegex(ftp.sendcmd('MDTM game.bin'), r'^213 \d{14}$')
        self.assertIn(f'size={len(payload)};', ftp.sendcmd('MLST game.bin'))
        data = io.BytesIO()
        ftp.retrbinary('RETR game.bin', data.write)
        self.assertEqual(data.getvalue(), payload)
        self.assertRaisesRegex(ftplib.error_perm, '^550 ', self.upload_file, ftp, 'game.bin', b'other')
        ftp.rename('game.bin', 'renamed.bin')
        self.assertEqual((self.imports / 'Game folder' / 'renamed.bin').read_bytes(), payload)
        self.upload_file(ftp, 'occupied.bin', b'other')
        self.assertRaisesRegex(ftplib.error_perm, '^550 ', ftp.rename, 'renamed.bin', 'occupied.bin')
        self.assertEqual((self.imports / 'Game folder' / 'occupied.bin').read_bytes(), b'other')
        ftp.delete('renamed.bin')
        ftp.delete('occupied.bin')
        ftp.sendcmd('CDUP')
        ftp.rename('Game folder', 'Renamed folder')
        ftp.rmd('Renamed folder')
        self.assertEqual(list(self.imports.iterdir()), [])
        ftp.quit()

    def test_refused_paths_traversal_and_active_mode(self):
        self.imports.mkdir()
        (self.imports / 'escape').symlink_to(self.games, target_is_directory=True)
        (self.imports / 'note.txt').symlink_to(self.games / 'Game' / 'Title.exe')
        (self.imports / 'on-disk').mkdir()
        (self.imports / 'on-disk' / 'one.bin').write_bytes(b'public')
        (self.imports / 'on-disk' / 'duplicate.bin').hardlink_to(self.imports / 'on-disk' / 'one.bin')
        (self.imports / '.pcgl-hidden').write_bytes(b'hidden')
        self.start()
        ftp = self.connect()
        for cmd in ('PORT 127,0,0,1,1,1', 'EPRT |1|127.0.0.1|7777|'):
            self.assertRaisesRegex(ftplib.error_perm, '^502 ', ftp.sendcmd, cmd)
        for cmd in ('CWD /data', 'CWD /usb0/../internal', 'CWD //usb0', 'CWD /usb0//Games',
                    'CWD /usb0/ps5pcgl-import/escape', 'CWD /usb0/ps5pcgl-import/%2e%2e',
                    'MKD /usb0/ps5pcgl-import', 'RMD /usb0/ps5pcgl-import', 'MKD /usb0/Games/new',
                    'DELE /usb0/Games/Game/Title.exe', 'RNFR /usb0/Games/Game',
                    'SIZE /usb0/Games/Game/Title.exe'):
            self.assertRaisesRegex(ftplib.error_perm, '^550 ', ftp.sendcmd, cmd)
        ftp.cwd('/usb0/ps5pcgl-import')
        self.assertEqual(ftp.nlst(), ['on-disk'])
        for name in ('../bad', 'CON.txt', '.dot', 'bad\\name', 'with:colon', 'a//file', 'bad.pcgl-part',
                     'x' * 121, 'x/' * 17 + 'file', 'Zółć.txt', 'escape/bad', '/usb0/Games/bad', '/usb0/nope'):
            self.assertRaisesRegex(ftplib.error_perm, '^550 ', self.upload_file, ftp, name)
        for name in ('note.txt', 'on-disk/one.bin', '/usb0/Games/Game/Title.exe'):
            self.assertRaisesRegex(ftplib.error_perm, '^550 ', ftp.retrbinary, f'RETR {name}', lambda b: None)
        self.assertRaisesRegex(ftplib.error_perm, '^550 ', ftp.rename, 'on-disk', '/m2/ps5pcgl-import/on-disk')
        self.assertEqual((self.games / 'Game' / 'Title.exe').read_bytes(), b'game')
        ftp.quit()

    def test_epsv_and_passive_peer_binding(self):
        self.start()
        ftp = self.connect()
        _, port = ftplib.parse229(ftp.sendcmd('EPSV'), ftp.sock.getpeername())
        self.assertIn(port, range(self.base + 20, self.base + 30))
        # A connection from another address in the same /24 cannot take this session's passive socket.
        try:
            stranger = socket.create_connection(('127.0.0.1', port), 2, source_address=('127.0.0.2', 0))
        except OSError as error:
            if error.errno != errno.EADDRNOTAVAIL:
                raise
            stranger = None  # Some hosts have only the primary loopback address configured.
        self.assertTrue(ftp.sendcmd('NLST').startswith('150 '))
        if stranger is not None:
            with stranger:
                try:
                    self.assertEqual(stranger.recv(1), b'')
                except ConnectionResetError:
                    pass
        with socket.create_connection(('127.0.0.1', port), 2) as data, data.makefile('rb') as listing:
            self.assertIn(b'usb0\r\n', listing.read())
            self.assertTrue(ftp.voidresp().startswith('226 '))
        # More transfers than passive ports can reuse the same bounded range.
        for _ in range(12):
            self.assertIn('usb0', ftp.nlst())
        ftp.quit()

    def test_outside_subnet(self):
        self.start(anchor='127.0.1.1')
        with socket.create_connection(('127.0.0.1', self.ftp_port), 2) as sock:
            self.assertEqual(sock.recv(100), b'')

    def test_oversized_and_timed_out_control(self):
        self.start(idle=150)
        ftp = self.connect()
        ftp.sock.sendall(b'NOOP ' + b'x' * 1024 + b'\r\n')
        self.assertRaisesRegex(ftplib.error_perm, '^500 ', ftp.getresp)
        ftp.close()
        ftp = self.connect()
        self.assertRaisesRegex(ftplib.error_temp, '^421 ', ftp.getresp)

    def test_active_session_has_no_absolute_timeout(self):
        self.start(rate_window=200, idle=350)
        ftp = self.connect()
        for _ in range(9):
            ftp.voidcmd('NOOP')
            time.sleep(.10)
        before = time.monotonic()
        self.assertRaisesRegex(ftplib.error_temp, '^421 ', ftp.getresp)
        self.assertLess(time.monotonic() - before, .50)

    def test_transfer_minimum_rate_allows_sustained_progress(self):
        self.start(rate_window=400, data_idle=2500)
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        data = self.begin_upload(ftp, 'Active.bin')
        for _ in range(24):
            data.sendall(b'x' * 32768)
            time.sleep(.05)
        data.close()
        ftp.voidresp()
        self.assertEqual(ftp.size('Active.bin'), 25 * 32768)
        with ftp.transfercmd('STOR Slow.bin') as slow:
            slow.sendall(b'x')
            self.assertRaisesRegex(ftplib.error_temp, '^426 ', ftp.getresp)
        self.assertFalse((self.imports / 'Slow.bin').exists())
        ftp.quit()

    def test_stop_during_upload_cleans_the_staging_file(self):
        self.start()
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        data = self.begin_upload(ftp, 'Stopped.bin')
        data_port = data.getpeername()[1]
        result = self.server.cmd('stop')
        self.assertEqual(result['rc'], 0)
        try:
            self.assertEqual(data.recv(1), b'')
        except ConnectionResetError:
            pass
        self.assertEqual(list(self.imports.iterdir()), [])
        self.assertEqual(self.server.cmd('mem')['memory_current'], 0)
        for port in (self.http_port, self.ftp_port, data_port):
            with self.assertRaises(ConnectionRefusedError):
                socket.create_connection(('127.0.0.1', port), 1)

    def test_abort_leaves_no_file(self):
        self.start()
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        data = self.begin_upload(ftp, 'Abort.bin')
        ftp.sock.sendall(b'\xff')
        ftp.sock.sendall(b'\xf4\xff\xf2ABOR\r\n')
        self.assertRaisesRegex(ftplib.error_temp, '^426 ', ftp.getresp)
        self.assertTrue(ftp.voidresp().startswith('226 '))
        data.close()
        self.assertEqual(list(self.imports.iterdir()), [])
        ftp.quit()

    def test_telnet_urgent_data_mark(self):
        self.start()
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        data = self.begin_upload(ftp, 'Urgent.bin')
        ftp.sock.sendall(b'\xff\xf4\xff')
        ftp.sock.sendall(b'\xf2', socket.MSG_OOB)
        ftp.putcmd('ABOR')
        self.assertRaisesRegex(ftplib.error_temp, '^426 ', ftp.getresp)
        self.assertTrue(ftp.voidresp().startswith('226 '))
        self.assertTrue(ftp.voidcmd('NOOP').startswith('200 '))
        data.close()

    def test_tcp_reset_leaves_no_file(self):
        self.start()
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        data = self.begin_upload(ftp, 'Reset.bin')
        data.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
        data.close()
        self.assertRaisesRegex(ftplib.error_temp, '^426 ', ftp.getresp)
        self.assertEqual(list(self.imports.iterdir()), [])
        ftp.quit()

    def test_upload_does_not_publish_to_a_swapped_directory(self):
        self.imports.mkdir()
        destination = self.imports / 'Directory'
        destination.mkdir()
        self.start()
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import/Directory')
        data = self.begin_upload(ftp, 'Swapped.bin')
        moved = self.imports / 'Moved'
        destination.rename(moved)
        destination.symlink_to(self.games, target_is_directory=True)
        data.close()
        self.assertRaisesRegex(ftplib.error_temp, '^426 ', ftp.getresp)
        self.assertEqual(list(moved.iterdir()), [])
        self.assertFalse((self.games / 'Swapped.bin').exists())
        self.assertFalse(any(self.imports.glob('*.pcgl-part')))
        ftp.quit()

    def test_reserve_is_checked_after_the_probe_interval_and_at_commit(self):
        self.start()
        ftp = self.connect()
        ftp.cwd('/internal/ps5pcgl-import')
        data = self.begin_upload(ftp, 'Reserve.bin')
        root = self.private / 'ps5pcgl-import'
        end = time.monotonic() + 2
        while not any(entry.stat().st_size for entry in root.glob('*.pcgl-part')):
            self.assertLess(time.monotonic(), end)
            time.sleep(.01)
        self.assertEqual(self.server.cmd('reserve', 2**63)['rc'], 0)
        chunk = b'x' * (1024 * 1024)
        try:
            for _ in range(64):
                data.sendall(chunk)
        except (BrokenPipeError, ConnectionResetError, TimeoutError):
            pass
        self.assertRaisesRegex(ftplib.error_temp, '^452 ', ftp.getresp)
        data.close()
        self.assertEqual(list((self.private / 'ps5pcgl-import').iterdir()), [])
        self.server.cmd('reserve', 0)
        data = self.begin_upload(ftp, 'Commit.bin')
        end = time.monotonic() + 2
        while not any(entry.stat().st_size for entry in root.glob('*.pcgl-part')):
            self.assertLess(time.monotonic(), end)
            time.sleep(.01)
        self.server.cmd('reserve', 2**63)
        data.close()
        self.assertRaisesRegex(ftplib.error_temp, '^452 ', ftp.getresp)
        self.assertEqual(list(root.iterdir()), [])
        ftp.quit()

    def test_idle_data_timeout_releases_writer(self):
        self.start(data_idle=300)
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        data = self.begin_upload(ftp, 'Timeout.bin')
        self.assertRaisesRegex(ftplib.error_temp, '^426 ', ftp.getresp)
        data.close()
        self.assertEqual(list(self.imports.iterdir()), [])
        self.upload_file(ftp, 'Complete.bin')
        ftp.quit()

    def test_no_space_and_no_concurrent_web_mutation(self):
        self.start(reserve=2**63)
        ftp = self.connect()
        ftp.cwd('/internal/ps5pcgl-import')
        self.assertRaisesRegex(ftplib.error_temp, '^452 ', self.upload_file, ftp, 'No room.bin')
        self.assertFalse((self.private / 'ps5pcgl-import').exists())
        ftp.cwd('/usb0/ps5pcgl-import')
        data = self.begin_upload(ftp, 'Busy.bin')
        status, headers, body = self.web_login(self.code)
        self.assertEqual(status, 200)
        cookie = headers['set-cookie'].split(';')[0]
        token = json.loads(body)['token']
        self.assertEqual(self.web_request('/api/folder?d=16&f=WhileBusy&n=1', cookie=cookie, token=token)[0], 429)
        ftp.putcmd('ABOR')
        self.assertRaisesRegex(ftplib.error_temp, '^426 ', ftp.getresp)
        ftp.voidresp()
        data.close()
        self.assertEqual(self.web_request('/api/folder?d=16&f=AfterAbort&n=1', cookie=cookie, token=token)[0], 201)
        ftp.quit()

    def test_three_sessions_parallel_uploads_and_one_writer_per_file(self):
        self.start()
        browse, first, second = [self.connect() for _ in range(3)]
        for ftp in (browse, first, second):
            ftp.cwd('/usb0/ps5pcgl-import')
        browse.mkd('Parallel')
        data1 = self.begin_upload(first, 'Parallel/First.bin')
        self.assertRaisesRegex(ftplib.error_temp, '^450 ', self.upload_file, second, 'Parallel/first.bin')
        data2 = self.begin_upload(second, 'Parallel/Second.bin', writers=2)
        self.assertEqual(browse.nlst('Parallel'), [])
        self.assertRaisesRegex(ftplib.error_temp, '^421 ', self.connect, False)
        data2.close()
        second.voidresp()
        data1.close()
        first.voidresp()
        self.assertEqual(sorted(browse.nlst('Parallel')), ['First.bin', 'Second.bin'])

    def test_auto_type_ini_and_add_ftp_manifest(self):
        self.start()
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        ftp.mkd('Imported')
        ftp.cwd('Imported')
        ftp.cwd('.')
        ftp.mkd('config')
        ftp.cwd('config')
        ftp.cwd('..')
        self.assertEqual(ftp.pwd(), '/usb0/ps5pcgl-import/Imported')
        payload = b'[settings]\r\nline=lf\nraw=\x00\xff\r'
        ftp.voidcmd('TYPE A')
        with ftp.transfercmd('STOR config/game.ini') as data:
            data.sendall(payload)
        ftp.voidresp()
        with ftp.transfercmd('RETR config/game.ini') as data, data.makefile('rb') as stream:
            self.assertEqual(stream.read(), payload)
        ftp.voidresp()
        ftp.rename('config', 'settings')
        ftp.mkd('Logs')
        ftp.mkd('Logs/Tmp')
        ftp.rename('Logs', 'Empty')
        ftp.mkd('Discard')
        ftp.rmd('Discard')
        self.upload_file(ftp, 'Title.exe', b'MZ')
        self.upload_file(ftp, 'Discard.bin')
        ftp.delete('Discard.bin')
        auth = self.web_auth()
        status, _, body = self.web_request('/api/state', method='GET', **auth)
        self.assertEqual(status, 200)
        usb = next(d for d in json.loads(body)['drives'] if d['id'] == 16)
        self.assertIn('Imported', usb['ftp_imports'])
        self.assertNotIn('Imported', usb['imports'])
        add = '/api/add?d=16&f=Imported'
        for suffix in ('', '&n=1', '&n=3'):
            self.assertEqual(self.web_request(add + suffix, **auth)[0], 409)
        root = self.imports / 'Imported'
        (root / 'extra.bin').write_bytes(b'external')
        self.assertEqual(self.web_request(add + '&n=2', **auth)[0], 409)
        (root / 'extra.bin').unlink()
        (root / 'external').mkdir()
        self.assertEqual(self.web_request(add + '&n=2', **auth)[0], 409)
        (root / 'external').rmdir()
        original = self.imports / 'Moved'
        (root / 'Empty/Tmp').rename(original)
        (root / 'Empty/Tmp').mkdir()
        self.assertEqual(self.web_request(add + '&n=2', **auth)[0], 409)
        (root / 'Empty/Tmp').rmdir()
        original.rename(root / 'Empty/Tmp')
        self.assertEqual(self.web_request(add + '&n=2', **auth)[0], 200)
        installed = self.games / 'Imported'
        self.assertEqual((installed / 'settings/game.ini').read_bytes(), payload)
        self.assertEqual((installed / 'Title.exe').read_bytes(), b'MZ')
        self.assertEqual(list((installed / 'Empty/Tmp').iterdir()), [])
        self.assertFalse((installed / 'Discard').exists())
        self.assertEqual(self.server.cmd('rescans')['rescans'], 1)

    def test_ftp_creations_share_the_web_entry_limit(self):
        self.start(entries=6)
        ftp = self.connect()
        ftp.cwd('/usb0/ps5pcgl-import')
        ftp.mkd('Bounded')
        ftp.mkd('Bounded/sub')
        self.upload_file(ftp, 'Bounded/one.bin')
        self.upload_file(ftp, 'Bounded/sub/two.bin')
        auth = self.web_auth()
        self.assertEqual(self.web_request('/api/folder?d=16&f=Last&n=1', **auth)[0], 201)
        self.assertRaisesRegex(ftplib.error_temp, '^452 ', ftp.mkd, 'Bounded/over')
        self.assertRaisesRegex(ftplib.error_temp, '^452 ', self.upload_file, ftp, 'Bounded/over.bin')

    def test_busy_ftp_ports_leave_web_online(self):
        self.start(ports_busy=True)
        auth = self.web_auth()
        self.assertEqual(self.web_request('/api/folder?d=16&f=WebOnly&n=1', **auth)[0], 201)
        self.assertEqual(self.server.cmd('stats')['error'], 0)


if __name__ == '__main__':
    unittest.main()
