"""Steam Cloud sync (WP-G, task 53): fake Cloud CM + local HTTP storage, conflicts, interruptions.

The C harness (tests/fixtures/steam_cloud/harness.c) runs src/steam_cloud.c under ASan/UBSan
with a fake "Cloud.*#1" service whose state is persisted in <work>/cloudstate, and talks plain
HTTP/1.1 to the FakeStorage server below. Every case checks that the managed memory returns to 0.
"""
import fcntl
import hashlib
import http.server
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading
import unittest
import zipfile

ROOT = Path(__file__).resolve().parent.parent
FIXTURE = ROOT / 'tests/fixtures/steam_cloud'
APPID = 4000
STEAMID = 76561198000000001
ACCOUNT = STEAMID & 0xffffffff
DOCS = 'prefix/drive_c/users/prospero/Documents'
REMOTE = f'prefix/drive_c/Program Files (x86)/Steam/userdata/{ACCOUNT}/{APPID}/remote'
# action codes (steam_cloud.h)
UNCHANGED, DOWNLOAD, UPLOAD, DELETE_LOCAL, DELETE_REMOTE, CONFLICTED, UNAVAILABLE = range(7)
NONE, UNSUPPORTED, UP_TO_DATE, READY, CONFLICT, NEEDS_ACCOUNT = range(6)
E = dict(ARGUMENT=1, TRANSPORT=2, REFUSED=3, PROTOCOL=4, LOCATION=5, TOO_LARGE=6, LOCAL_IO=7, CHANGED=8,
         LOCAL_CHANGED=9, DOWNLOAD=10, DAMAGED=11, UPLOAD=12, COMMIT=13, ENCRYPTED=14, NEEDS_CHOICE=15,
         NEEDS_ACCOUNT=16, ACCOUNT=17, BACKUP=18, STATE=19, CANCELLED=20, BUSY=21, MAPPING=22, NOT_READY=23)


class FakeStorage(http.server.BaseHTTPRequestHandler):
    """Signed-URL storage stand-in: checks the auth header Steam handed out, one-shot faults."""
    protocol_version = 'HTTP/1.0'

    def log_message(self, *args):
        pass

    def fault(self):
        path = Path(self.server.srv) / 'fault'
        if not path.exists():
            return None
        lines = path.read_text().splitlines()
        for i, line in enumerate(lines):
            method, prefix, action = line.split(' ')
            if method == self.command and self.path.startswith(prefix):
                path.write_text(''.join(x + '\n' for j, x in enumerate(lines) if j != i))
                return action
        return None

    def reply(self, code, body=b''):
        self.send_response(code)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.server.log.append((self.command, self.path, dict(self.headers)))
        parts = self.path.split('/')
        if len(parts) != 3 or parts[1] != 'dl' or self.headers.get('x-test-auth') != f'tok-dl-{parts[2]}':
            return self.reply(403)
        body = (Path(self.server.srv) / f'blob-dl-{parts[2]}').read_bytes()
        action = self.fault()
        if action == '500':
            return self.reply(500)
        if action == 'close':
            return
        if action == 'corrupt' and body:
            body = bytes([body[0] ^ 1]) + body[1:]
        if action == 'truncate':
            self.send_response(200)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body[:len(body) // 2])
            return
        self.reply(200, body)

    def upload(self):
        self.server.log.append((self.command, self.path, dict(self.headers)))
        parts = self.path.split('/')
        if 'Content-Length' not in self.headers:
            return self.reply(411)
        body = self.rfile.read(int(self.headers['Content-Length']))
        if len(parts) != 4 or parts[1] != 'up' or self.headers.get('x-test-auth') != f'tok-up-{parts[2]}':
            return self.reply(403)
        action = self.fault()
        if action and action.isdigit():   # any HTTP answer (500, 503, 403, 404 ...)
            return self.reply(int(action))
        if action == 'close':   # stored, but the reply is lost
            (Path(self.server.srv) / f'up-{parts[2]}-{parts[3]}').write_bytes(body)
            return
        (Path(self.server.srv) / f'up-{parts[2]}-{parts[3]}').write_bytes(body)
        self.reply(201)

    do_PUT = upload
    do_POST = upload


class Env:
    def __init__(self, case, work=None):
        self.case = case
        self.tmp = tempfile.TemporaryDirectory()
        self.work = Path(work or self.tmp.name)   # work: a case-sensitive volume (the console's file system)
        for d in ['prefix/drive_c/users/prospero/Documents', 'game', 'cloudstate', 'srv']:
            (self.work / d).mkdir(parents=True, exist_ok=True)
        case.server.srv = str(self.work / 'srv')
        case.server.log = []
        self.cloud([])

    def close(self):
        self.tmp.cleanup()

    # cloud state: list of (name, bytes, time, state, reupload)
    def cloud(self, files, change=100):
        cs = self.work / 'cloudstate'
        for old in cs.glob('blob-*'):
            old.unlink()
        (cs / 'change.txt').write_text(f'{change}\n')
        with open(cs / 'index.txt', 'w') as f:
            for i, entry in enumerate(files):
                name, data, t = entry[:3]
                state = entry[3] if len(entry) > 3 else 0
                reupload = entry[4] if len(entry) > 4 else 0
                f.write(f'{state}\t{t}\t{reupload}\t{name}\n')
                (cs / f'blob-{i}').write_bytes(data)

    def cloud_files(self):
        cs = self.work / 'cloudstate'
        out = {}
        for i, line in enumerate((cs / 'index.txt').read_text().splitlines()):
            state, t, _, name = line.split('\t', 3)
            out[name] = (int(state), (cs / f'blob-{i}').read_bytes(), int(t))
        return out

    def change(self):
        return int((self.work / 'cloudstate/change.txt').read_text())

    def put(self, rel, data, mtime=None):
        p = self.work / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
        if mtime:
            os.utime(p, (mtime, mtime))
        return p

    def read(self, rel):
        return (self.work / rel).read_bytes()

    def state(self):
        return self.work / f'state/cloud/{APPID}'

    def run(self, *lines, code=0):
        script = '\n'.join(lines) + '\nend\n'
        p = subprocess.run([str(self.case.harness), str(self.work), str(self.case.port), str(APPID), str(STEAMID)],
                           input=script, capture_output=True, text=True, timeout=120,
                           env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:abort_on_error=0'})
        self.case.assertEqual(p.returncode, code, p.stderr[-4000:])
        out = [json.loads(x) for x in p.stdout.splitlines()]
        if code == 0:
            self.case.assertEqual(out[-1]['cmd'], 'end')
            self.case.assertEqual(out[-1]['memory'], 0, 'managed memory must return to 0')
        return out


RULES = ['ufs\t1000000\t100',
         'rule\tWinMyDocuments\tMy Games/Foo\t*.sav\t0\t1\t0',
         'rule\tgameinstall\tsaves\t*.sav\t1\t1\t0']
DOC = '%WinMyDocuments%My Games/Foo/save1.sav'
GAME = '%GameInstall%saves/slot/slot.sav'
BARE = 'remote.dat'
DOC_PATH = f'{DOCS}/My Games/Foo/save1.sav'
GAME_PATH = 'game/saves/slot/slot.sav'
BARE_PATH = f'{REMOTE}/remote.dat'


def cmd(out, name, index=0):
    return [x for x in out if x['cmd'] == name][index]


class CloudFixture(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.harness = Path(cls.tmp.name) / 'cloud_harness'
        subprocess.run(['/usr/bin/clang', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-DSTEAM_CLOUD_TEST',
                        '-I', str(ROOT / 'src'), '-I', str(ROOT / '.toolchain/mbedtls-3.6.7/include'),
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"', str(FIXTURE / 'harness.c'),
                        *[str(ROOT / 'src' / f) for f in ['steam_cloud.c', 'i18n.c', 'i18n_plural.c', 'steam_wire.c', 'steam_inflate.c', 'memory_budget.c']],
                        str(ROOT / '.toolchain/tls/host/libmbedtls.a'), '-o', str(cls.harness)], check=True)

    def setUp(self):
        self.env = Env(self)

    def tearDown(self):
        self.env.close()


class OfflineCloudPaths(CloudFixture):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.server = type('Storage', (), {})()
        cls.port = 0  # mapping only, no HTTP transfers

    def test_149_prefix_paths_and_linked_saves_survive(self):
        env = self.env
        for rel in ['steam_settings/slot.sav', 'ps5pcgl/slot.sav', 'local.vdf']:
            env.put(DOCS + '/' + rel, b'save')
        save = env.put(DOCS + '/original.sav', b'linked')
        os.link(save, env.work / DOCS / 'second.sav')
        token = env.put('prefix/drive_c/ps5pcgl/online-session.txt', b'private')
        os.link(token, env.work / DOCS / 'alias.sav')
        out = env.run('ufs\t1000000\t100','rule\tWinMyDocuments\t\t*\t1\t1\t0','check')
        self.assertEqual({i['name'] for i in cmd(out,'check')['items']},
                         {'%WinMyDocuments%' + n for n in ('steam_settings/slot.sav','ps5pcgl/slot.sav',
                                                             'local.vdf','original.sav','second.sav')})

    def test_redirected_shell_rule_stops_before_entering_steam_common(self):
        env = self.env
        common = 'prefix/drive_c/Program Files (x86)/Steam/steamapps/common'
        env.put('prefix/user.reg', (
            '[Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Explorer\\\\User Shell Folders]\n'
            '"Personal"="C:\\\\Program Files (x86)\\\\Steam\\\\steamapps\\\\common\\\\Game"\n'
        ).encode())
        table = env.put(common + '/.pw-symlinks', f'Game\t{env.work}/game\n'.encode())
        game = env.put('game/bin/slot.sav', b'player')
        (table.parent / 'Game').symlink_to(env.work / 'game')
        result = env.run('ufs\t1000000\t100','rule\tWinMyDocuments\tbin\t*\t1\t1\t0','check')
        self.assertEqual(cmd(result,'check')['items'], [])
        self.assertEqual(game.read_bytes(),b'player')

    def test_online_private_files_never_uploaded_overwritten_or_backed_up(self):
        env = self.env
        paths = ['game/bin/online-session.txt', 'game/bin/steam-host.ready.say', 'game/bin/steam_appid.txt',
                 'game/steam-online/online.account', 'game/steam_settings/mods.json',
                 'game/bin/.pw-symlinks', 'game/bin/.pw-symlinks.new', 'game/bin/.ps5pcgl-online-appid',
                 'prefix/drive_c/Program Files (x86)/Steam/steamapps/common/.pw-symlinks',
                 'prefix/drive_c/users/prospero/AppData/Local/Steam/local.vdf',
                 'prefix/drive_c/ps5pcgl/online-launch.txt']
        for path in paths:
            env.put(path, b'refresh_token=synthetic-secret')
        env.put('game/saves/test.sav', b'good')
        env.cloud([('%GameInstall%bin/ONLINE-session.txt', b'bad', 1),
                   ('%GameInstall%bin/.PW-SYMLINKS', b'bad', 1),
                   ('%WinAppDataLocal%Steam/local.vdf', b'bad', 1)])
        result = env.run('ufs\t1000000\t100', 'rule\tgameinstall\t\t*\t1\t1\t0',
                         'rule\tWinAppDataLocal\t\t*\t1\t1\t0', 'check', 'resolve\t2\t1', 'apply')
        plan = cmd(result, 'check')
        self.assertEqual((plan['unmapped'], plan['downloads']), (3, 0), plan)
        self.assertEqual([x['name'] for x in plan['items']], ['%GameInstall%saves/test.sav'])
        for path in paths:
            self.assertEqual(env.read(path), b'refresh_token=synthetic-secret')
        self.assertFalse((env.state() / 'backup').exists())

class SteamCloudTests(CloudFixture):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), FakeStorage)
        cls.server.srv = ''
        cls.server.log = []
        cls.port = cls.server.server_address[1]
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.tmp.cleanup()

    def synced(self, local=b'v1'):
        """Cloud and console agree on DOC (baseline written by an apply)."""
        env = self.env
        env.cloud([(DOC, local, 1700000000)])
        out = env.run(*RULES, 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], 0, out)
        self.assertEqual(env.read(DOC_PATH), local)

    # ---------------- pure helpers ----------------
    def test_glob_and_name_normalisation(self):
        out = self.env.run('glob\t*.sav\tSlot1.SAV', 'glob\tsave?.dat\tsave1.dat', 'glob\t*.sav\tslot.sav.bak',
                           'glob\t*\t', 'glob\ta*b*c\taXXbYYc', 'glob\ta*b\taXXbYYc',
                           'norm\t%SteamCloudDocuments%Saves\\x.sav', 'norm\t%WinMyDocuments%/My Games/a.sav',
                           'norm\t%SteamUserData%sub/a.dat', 'norm\t%ROOT_MOD%a', 'norm\t../x', 'norm\t%Win%../x',
                           'norm\t/abs', 'norm\tC:x', 'norm\ta//b', 'norm\t%Bad Token%x', 'norm\tsave.', 'norm\t%NoEnd')
        globs = [x['match'] for x in out if x['cmd'] == 'glob']
        self.assertEqual(globs, [1, 1, 0, 1, 1, 0])
        norms = [(x['rc'], x['out']) for x in out if x['cmd'] == 'norm']
        self.assertEqual(norms[:4], [(0, '%WinMyDocuments%/Saves/x.sav'), (0, '%WinMyDocuments%/My Games/a.sav'),
                                     (0, 'sub/a.dat'), (0, '%Root%/a')])
        self.assertTrue(all(rc == -1 for rc, _ in norms[4:]), norms)

    def test_polish_messages_cover_every_code(self):
        out = self.env.run('messages')
        m = cmd(out, 'messages')
        self.assertEqual(m['ok'], 1)
        self.assertIn('Steam Cloud zmienił się', m['sample'])
        self.assertIn('Nieznany', m['unknown'])

    # ---------------- normal flows ----------------
    def test_first_sync_downloads_every_location_and_sets_cloud_times(self):
        env = self.env
        env.cloud([(DOC, b'doc-save', 1700000001), (GAME, b'game-save', 1700000002), (BARE, b'remote-storage', 1700000003)])
        out = env.run(*RULES, 'check', 'apply', 'check')
        first, applied, again = cmd(out, 'check', 0), cmd(out, 'apply'), cmd(out, 'check', 1)
        self.assertEqual((first['rc'], first['status'], first['downloads'], first['needs_account']), (0, READY, 3, 1))
        self.assertEqual((applied['rc'], applied['failure'], applied['downloaded'], applied['uploaded']), (0, 0, 3, 0))
        self.assertEqual(applied['progress_total'], len(b'doc-save') + len(b'game-save') + len(b'remote-storage'))
        self.assertEqual(applied['progress_done'], applied['progress_total'])
        self.assertEqual(env.read(DOC_PATH), b'doc-save')
        self.assertEqual(env.read(GAME_PATH), b'game-save')
        self.assertEqual(env.read(BARE_PATH), b'remote-storage')
        self.assertEqual(int((env.work / DOC_PATH).stat().st_mtime), 1700000001)
        self.assertEqual((again['status'], again['needs_account'], again['unchanged']), (UP_TO_DATE, 0, 3))
        baseline = (env.state() / 'baseline.txt').read_text().splitlines()
        self.assertEqual(baseline[0], 'version=1')
        self.assertNotIn(str(STEAMID), '\n'.join(baseline), 'baseline binds an account hash, not the SteamID')
        self.assertIn('uploaded=0', baseline)
        self.assertEqual(len([x for x in baseline if '\t' in x]), 3)
        self.assertFalse((env.state() / 'backup').exists(), 'nothing was replaced, nothing backed up')
        self.assertTrue(all(h.get('x-test-auth', '').startswith('tok-dl-') for _, _, h in self.server.log))
        end = out[-1]
        self.assertGreaterEqual(end['forgets'], 3, 'signed download tickets are wiped after use')
        diag = end['diag']
        self.assertTrue(diag and all(0 <= r <= 1000000 for _, r, _ in diag))

    def test_upload_after_play_multi_block_and_explicit_block(self):
        env = self.env
        self.synced(b'v1')
        new = os.urandom(10000)
        env.put(DOC_PATH, new, mtime=1700000500)
        out = env.run(*RULES, 'opt\tblock\t3000', 'opt\texplicit_block\t1', 'check', 'apply', 'check')
        check, applied, again = cmd(out, 'check', 0), cmd(out, 'apply'), cmd(out, 'check', 1)
        self.assertEqual((check['status'], check['uploads'], check['first_overwrite']), (CONFLICT, 0, 1),
                         'download-only history: first upload over Cloud data asks first')
        self.assertEqual(applied['failure'], E['NEEDS_CHOICE'])
        out = env.run(*RULES, 'opt\tblock\t3000', 'opt\texplicit_block\t1', 'check', 'resolve\t1\t0', 'apply', 'check')
        applied, again = cmd(out, 'apply'), cmd(out, 'check', 1)
        self.assertEqual((applied['failure'], applied['uploaded'], applied['batch_result'], applied['backed_up']), (0, 1, 1, 1))
        state, data, t = env.cloud_files()[DOC]
        self.assertEqual((state, data, t), (0, new, 1700000500))
        puts = [x for x in self.server.log if x[0] == 'PUT']
        self.assertEqual(len(puts), 5, 'four 3000-byte windows plus the explicit block list')
        self.assertTrue(all(int(h['Content-Length']) <= 3000 for _, _, h in puts))
        self.assertEqual(again['status'], UP_TO_DATE)
        self.assertIn('uploaded=1', (env.state() / 'baseline.txt').read_text())
        backups = list((env.state() / 'backup').rglob('save1.sav'))
        self.assertEqual([b.read_bytes() for b in backups], [b'v1'], 'replaced Cloud copy kept')
        # Once this console uploaded, later uploads go without asking.
        env.put(DOC_PATH, b'v3')
        out = env.run(*RULES, 'opt\tpost\t1', 'check', 'apply')
        self.assertEqual((cmd(out, 'check')['status'], cmd(out, 'apply')['uploaded']), (READY, 1))
        self.assertEqual(env.cloud_files()[DOC][1], b'v3')
        self.assertTrue(any(x[0] == 'POST' for x in self.server.log))

    def test_new_local_save_on_unknown_account_needs_confirmation(self):
        env = self.env
        env.put(BARE_PATH, b'fresh')
        out = env.run(*RULES, 'check', 'apply', 'resolve\t0\t1', 'apply')
        check, refused, applied = cmd(out, 'check'), cmd(out, 'apply', 0), cmd(out, 'apply', 1)
        self.assertEqual((check['status'], check['uploads'], check['needs_account']), (NEEDS_ACCOUNT, 1, 1))
        self.assertEqual(refused['failure'], E['NEEDS_ACCOUNT'])
        self.assertEqual((applied['failure'], applied['uploaded']), (0, 1))
        self.assertEqual(env.cloud_files()[BARE][1], b'fresh')

    def test_conflict_keep_local_backs_up_cloud_copy(self):
        env = self.env
        self.synced(b'v1')
        env.put(DOC_PATH, b'local-v2')
        env.cloud([(DOC, b'cloud-v3', 1700000900)], change=150)
        out = env.run(*RULES, 'check', 'apply', 'resolve\t1\t0', 'apply')
        check, refused, applied = cmd(out, 'check'), cmd(out, 'apply', 0), cmd(out, 'apply', 1)
        self.assertEqual((check['status'], check['conflicts'], check['local_files'], check['remote_files']), (CONFLICT, 1, 1, 1))
        self.assertEqual(check['remote_latest'], 1700000900)
        self.assertEqual(refused['failure'], E['NEEDS_CHOICE'])
        self.assertEqual((applied['failure'], applied['uploaded']), (0, 1))
        self.assertEqual(env.cloud_files()[DOC][1], b'local-v2')
        kept = [p.read_bytes() for p in (env.state() / 'backup').rglob('save1.sav')]
        self.assertEqual(kept, [b'cloud-v3'])

    def test_conflict_keep_cloud_backs_up_local_copy(self):
        env = self.env
        self.synced(b'v1')
        env.put(DOC_PATH, b'local-v2')
        env.cloud([(DOC, b'cloud-v3', 1700000900)], change=150)
        out = env.run(*RULES, 'check', 'resolve\t2\t0', 'apply', 'check')
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['downloaded']), (0, 1))
        self.assertEqual(env.read(DOC_PATH), b'cloud-v3')
        local = [p for p in (env.state() / 'backup').rglob('save1.sav') if '/local/' in str(p)]
        self.assertEqual([p.read_bytes() for p in local], [b'local-v2'])
        self.assertEqual(cmd(out, 'check', 1)['status'], UP_TO_DATE)

    def test_deleted_locally_asks_and_keep_local_deletes_in_cloud(self):
        env = self.env
        self.synced(b'v1')
        (env.work / DOC_PATH).unlink()
        out = env.run(*RULES, 'check', 'resolve\t1\t0', 'apply')
        self.assertEqual(cmd(out, 'check')['status'], CONFLICT)
        applied = cmd(out, 'apply')
        self.assertEqual((applied['failure'], applied['removed_remote']), (0, 1))
        self.assertEqual(env.cloud_files()[DOC][0], 2, 'deleted in Cloud')
        self.assertEqual([p.read_bytes() for p in (env.state() / 'backup').rglob('save1.sav')], [b'v1'])

    def test_deleted_in_cloud_asks_and_keep_cloud_deletes_locally_with_backup(self):
        env = self.env
        self.synced(b'v1')
        env.cloud([(DOC, b'v1', 1700000000, 2)], change=160)
        out = env.run(*RULES, 'check', 'resolve\t2\t0', 'apply')
        self.assertEqual(cmd(out, 'check')['status'], CONFLICT)
        self.assertEqual(cmd(out, 'apply')['removed_local'], 1)
        self.assertFalse((env.work / DOC_PATH).exists())
        self.assertEqual([p.read_bytes() for p in (env.state() / 'backup').rglob('save1.sav')], [b'v1'])

    def test_timestamps_never_decide(self):
        env = self.env
        self.synced(b'v1')
        os.utime(env.work / DOC_PATH, (1, 1))
        env.cloud([(DOC, b'v1', 1999999999)], change=170)
        out = env.run(*RULES, 'check')
        self.assertEqual((cmd(out, 'check')['status'], cmd(out, 'check')['unchanged']), (UP_TO_DATE, 1))

    def test_reupload_requested_uploads_identical_file(self):
        env = self.env
        self.synced(b'v1')
        env.cloud([(DOC, b'v1', 1700000000, 0, 1)], change=171)
        out = env.run(*RULES, 'check', 'resolve\t0\t1', 'apply')
        self.assertEqual(cmd(out, 'check')['uploads'], 1)
        self.assertEqual(cmd(out, 'apply')['uploaded'], 1)

    def test_empty_save_uploads_and_deleted_everywhere_is_quiet(self):
        env = self.env
        env.put(BARE_PATH, b'')
        env.cloud([('%WinMyDocuments%My Games/Foo/gone.sav', b'x', 5, 2)])
        out = env.run(*RULES, 'check', 'resolve\t0\t1', 'apply', 'check')
        check = cmd(out, 'check')
        self.assertEqual((check['uploads'], check['downloads'], check['conflicts']), (1, 0, 0))
        self.assertEqual(cmd(out, 'apply')['uploaded'], 1)
        self.assertEqual(env.cloud_files()[BARE][:2], (0, b''))
        self.assertEqual(cmd(out, 'check', 1)['status'], UP_TO_DATE)

    def test_three_thousand_local_saves_scale(self):
        env = self.env
        for i in range(3000):
            env.put(f'{REMOTE}/d{i % 30}/s{i}.dat', b'%d' % i)
        out = env.run(*RULES, 'check')
        check = cmd(out, 'check')
        self.assertEqual((check['status'], check['uploads'], check['local_files']), (NEEDS_ACCOUNT, 3000, 3000))

    # ---------------- guards ----------------
    def test_cloud_changed_since_check_aborts_before_touching_files(self):
        env = self.env
        env.cloud([(DOC, b'cloud', 1700000000)])
        out = env.run(*RULES, 'opt\tbump_on_list\t2', 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['CHANGED'])
        self.assertFalse((env.work / DOC_PATH).exists())
        self.assertFalse((env.state() / 'baseline.txt').exists())

    def test_local_changed_since_check_aborts_upload_and_download(self):
        env = self.env
        self.synced(b'v1')
        env.put(DOC_PATH, b'v2')
        out = env.run(*RULES, 'check', 'resolve\t1\t1', 'write\t' + DOC_PATH + '\tv2-edited', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['LOCAL_CHANGED'])
        self.assertEqual(env.cloud_files()[DOC][1], b'v1')
        env.put(DOC_PATH, b'v1')
        env.put(GAME_PATH, b'')
        (env.work / GAME_PATH).unlink()
        env.cloud([(DOC, b'v1', 1700000000), (GAME, b'g', 5)], change=180)
        out = env.run(*RULES, 'check', 'write\t' + GAME_PATH + '\tmade-after-check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['LOCAL_CHANGED'])
        self.assertEqual(env.read(GAME_PATH), b'made-after-check', 'a newer local save is never overwritten')

    def test_batch_change_number_mismatch_closes_batch_as_failed(self):
        env = self.env
        env.put(BARE_PATH, b'x')
        out = env.run(*RULES, 'opt\tbatch_off\t5', 'check', 'resolve\t0\t1', 'apply')
        applied = cmd(out, 'apply')
        self.assertEqual((applied['failure'], applied['batch_result']), (E['CHANGED'], 2))
        self.assertNotIn(BARE, env.cloud_files())

    def test_other_account_and_wrong_location_are_refused(self):
        env = self.env
        env.cloud([(DOC, b'c', 1)])
        out = env.run(*RULES, 'check', 'apply\tother-account', 'apply', 'apply')
        self.assertEqual(cmd(out, 'apply', 0)['failure'], E['ACCOUNT'])
        self.assertEqual(cmd(out, 'apply', 1)['failure'], 0)
        self.assertEqual(cmd(out, 'apply', 2)['failure'], E['NOT_READY'], 'a plan is used once')

    def test_cancel_during_upload_still_closes_the_batch(self):
        env = self.env
        env.put(BARE_PATH, b'u' * 9000)
        out = env.run(*RULES, 'opt\tblock\t3000', 'check', 'resolve\t0\t1', 'fault\tupload-block\talways', 'apply')
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['batch_result']), (E['UPLOAD'], 2))
        self.assertEqual(out[-1]['fault_hits'], 5, 'a block failing on the network is tried five times, then the batch closes')
        env.put(f'{REMOTE}/second.dat', b'2')
        out = env.run(*RULES, 'check', 'resolve\t0\t1', 'opt\tcancel_on_progress\t1', 'apply')
        applied = cmd(out, 'apply')
        self.assertEqual((applied['failure'], applied['uploaded'], applied['batch_result']), (E['CANCELLED'], 1, 2))
        self.assertFalse((env.state() / 'baseline.txt').exists())

    def test_cancel_mid_file_still_commits_failure_honestly(self):
        """Verifier: a cancel during an HTTP block must still send ClientCommitFileUpload(false)."""
        env = self.env
        env.put(BARE_PATH, b'c' * 9000)
        out = env.run(*RULES, 'opt\tblock\t3000', 'check', 'resolve\t0\t1', 'opt\tcancel_on_http\t2', 'apply')
        applied = cmd(out, 'apply')
        self.assertEqual((applied['rc'], applied['failure'], applied['uploaded'], applied['batch_result']), (-2, E['CANCELLED'], 0, 2))
        self.assertEqual(out[-1]['calls'].get('Cloud.ClientCommitFileUpload#1'), 1, 'transfer_succeeded=false reached Steam')
        self.assertNotIn(BARE, env.cloud_files())
        self.assertFalse((env.state() / 'baseline.txt').exists())
        out = env.run(*RULES, 'check', 'resolve\t0\t1', 'apply')
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['uploaded']), (0, 1))

    def test_empty_cloud_save_downloads_without_http(self):
        """Verifier: a 0-byte Cloud file needs no URL; its SHA-1 is still checked."""
        env = self.env
        env.put(DOC_PATH, b'old')
        env.cloud([(DOC, b'', 1700000042)])
        out = env.run(*RULES, 'check', 'resolve\t2\t0', 'apply', 'check')
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['downloaded']), (0, 1))
        self.assertEqual(env.read(DOC_PATH), b'')
        self.assertEqual(int((env.work / DOC_PATH).stat().st_mtime), 1700000042)
        self.assertEqual(out[-1]['http'], 0)
        self.assertEqual(cmd(out, 'check', 1)['status'], UP_TO_DATE)
        self.assertEqual([p.read_bytes() for p in (env.state() / 'backup').rglob('save1.sav')], [b'old'])

    def test_cancel_and_busy_lock(self):
        env = self.env
        out = env.run(*RULES, 'cancel\t1', 'check', 'cancel\t0', 'check')
        self.assertEqual(cmd(out, 'check', 0)['failure'], E['CANCELLED'])
        self.assertEqual(cmd(out, 'check', 1)['rc'], 0)
        with open(env.state() / 'cloud.lock', 'a') as f:
            fcntl.flock(f, fcntl.LOCK_EX)
            out = env.run(*RULES, 'check')
            self.assertEqual(cmd(out, 'check')['failure'], E['BUSY'])

    # ---------------- transport faults ----------------
    def test_download_http_faults_leave_local_file_intact(self):
        env = self.env
        self.synced(b'v1')
        env.cloud([(DOC, b'cloud-v2' * 100, 1700000100)], change=200)
        for action, failure in [('500', 'DOWNLOAD'), ('truncate', 'DOWNLOAD'), ('corrupt', 'DAMAGED')]:
            with self.subTest(action=action):
                out = env.run(*RULES, 'check', f'httpfault\tGET /dl/ {action}', 'apply')
                self.assertEqual(cmd(out, 'apply')['failure'], E[failure])
                self.assertEqual(env.read(DOC_PATH), b'v1')
                self.assertFalse(list((env.work / DOCS / 'My Games/Foo').glob('.*tmp')))
        # A connection dropped before any byte is a network failure: sent again into a fresh part file.
        out = env.run(*RULES, 'check', 'httpfault\tGET /dl/ close', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], 0)
        self.assertEqual([err for _, res, err in out[-1]['diag'] if res == 12], [-1])
        self.assertEqual(env.read(DOC_PATH), b'cloud-v2' * 100)

    def test_network_failures_are_retried_longer_and_cancel_stops_them(self):
        """Console (Car Mechanic Simulator 2021 after a session): cloud.failed 11/-4 three times within ~2 s, then
        cloud.failed 7/12 - the DNS outage outlasted the 3 short attempts. Network failures now get 5 attempts
        1, 2, 4, 8 s apart (ms scale in this harness); HTTP answers keep the short policy, 4xx stay final."""
        env = self.env
        self.synced(b'v1')
        env.cloud([(DOC, b'cloud-v3' * 50, 1700000200)], change=300)
        # Download GET: a DNS failure once, then the file arrives.
        out = env.run(*RULES, 'check', 'fault\tdownload-get\tfail', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], 0)
        self.assertEqual([err for _, res, err in out[-1]['diag'] if res == 12], [-4])
        self.assertEqual(env.read(DOC_PATH), b'cloud-v3' * 50)
        # DNS failing the whole time: 5 attempts, then the download step fails; the save is untouched.
        env.cloud([(DOC, b'cloud-v4' * 50, 1700000300)], change=400)
        out = env.run(*RULES, 'check', 'fault\tdownload-get\talways', 'apply')
        applied = cmd(out, 'apply')
        self.assertEqual(applied['failure'], E['DOWNLOAD'])
        self.assertEqual(out[-1]['fault_hits'], 5)
        self.assertEqual([err for _, res, err in out[-1]['diag'] if res == 12], [-4] * 4)
        self.assertEqual(env.read(DOC_PATH), b'cloud-v3' * 50)
        # Upload blocks: a transport failure the whole time -> 5 attempts (4 pauses), then an honest commit.
        env.put(BARE_PATH, b'net' * 3000)
        out = env.run(*RULES, 'opt\tblock\t4000', 'check', 'resolve\t0\t1', 'fault\tupload-block\talways', 'apply')
        applied = cmd(out, 'apply')
        self.assertEqual((applied['failure'], applied['batch_result']), (E['UPLOAD'], 2))
        self.assertEqual([err for _, res, err in out[-1]['diag'] if res == 11], [-1] * 5)
        self.assertNotIn(BARE, env.cloud_files())
        # HTTP 5xx keeps the short policy (3 attempts); a 4xx answer is never retried.
        out = env.run(*RULES, 'opt\tblock\t4000', 'check', 'resolve\t0\t1', *['httpfault\tPUT /up/ 503'] * 3, 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['UPLOAD'])
        self.assertEqual([err for _, res, err in out[-1]['diag'] if res == 11], [503] * 3)
        out = env.run(*RULES, 'opt\tblock\t4000', 'check', 'resolve\t0\t1', 'httpfault\tPUT /up/ 404', 'apply')
        self.assertEqual([err for _, res, err in out[-1]['diag'] if res == 11], [404])
        # A failure once, then fine: the upload goes through.
        out = env.run(*RULES, 'opt\tblock\t4000', 'check', 'resolve\t0\t1', 'fault\tupload-block\tfail', 'apply', 'check')
        self.assertEqual(cmd(out, 'apply')['failure'], 0)
        self.assertEqual(env.cloud_files()[BARE][1], b'net' * 3000)
        # The player cancels while the network is down (request 1 is the backup of the Cloud copy): the pause ends
        # at once, the batch is closed as failed.
        env.put(BARE_PATH, b'cancel' * 1000)
        out = env.run(*RULES, 'opt\tblock\t8000', 'opt\tcancel_on_http\t3', 'check', 'resolve\t0\t1',
                      *['httpfault\tPUT /up/ close'] * 2, 'apply')
        applied = cmd(out, 'apply')
        self.assertEqual((applied['failure'], applied['batch_result']), (E['CANCELLED'], 2))
        self.assertEqual([err for _, res, err in out[-1]['diag'] if res == 11], [-1], 'the retry stops on the cancel')
        self.assertEqual(env.cloud_files()[BARE][1], b'net' * 3000)

    def test_local_read_failure_mid_upload_is_final_and_reported_as_local_change(self):
        """Review: a save that shrank or failed to read during a block upload was retried 5 times as a network failure
        and reported as "upload failed". It is now final after one attempt and reported as a local change."""
        env = self.env
        env.put(BARE_PATH, b'read' * 3000)
        out = env.run(*RULES, 'opt\tblock\t4000', 'check', 'resolve\t0\t1', 'fault\tbody-read\talways', 'apply')
        applied = cmd(out, 'apply')
        self.assertEqual((applied['failure'], applied['batch_result']), (E['LOCAL_CHANGED'], 2))
        self.assertEqual(out[-1]['fault_hits'], 1)
        self.assertNotIn(BARE, env.cloud_files())
        self.assertEqual(out[-1]['calls'].get('Cloud.ClientCommitFileUpload#1'), 1, 'commit sent with transfer_succeeded=false')

    def test_upload_http_fault_commits_failure_honestly(self):
        env = self.env
        env.put(BARE_PATH, b'up' * 5000)
        out = env.run(*RULES, 'opt\tblock\t4000', 'check', 'resolve\t0\t1', *['httpfault\tPUT /up/1/1 500'] * 3, 'apply')
        applied = cmd(out, 'apply')
        self.assertEqual((applied['failure'], applied['batch_result'], applied['uploaded']), (E['UPLOAD'], 2, 0))
        self.assertNotIn(BARE, env.cloud_files())
        self.assertEqual(out[-1]['calls'].get('Cloud.ClientCommitFileUpload#1'), 1, 'commit sent with transfer_succeeded=false')
        self.assertEqual([err for _, res, err in out[-1]['diag'] if res == 11], [500, 500, 500])   # cloud.failed 11: status per attempt
        self.assertEqual(len([x for x in self.server.log if x[1] == '/up/1/1']), 3)

    def test_transient_upload_block_failures_are_retried(self):
        """Console (Trine 4, first sync after play): cloud.failed 7/12 - one HTTP upload block failed once
        and the whole upload batch was given up; the next launch uploaded the same file fine."""
        env = self.env
        env.put(BARE_PATH, b'up' * 5000)
        env.put(f'{REMOTE}/second.dat', b'second')
        out = env.run(*RULES, 'opt\tblock\t4000', 'check', 'resolve\t0\t1', 'httpfault\tPUT /up/1/1 500',
                      'httpfault\tPUT /up/1/2 close', 'fault\tupload-block\tfail', 'apply', 'check')
        applied = cmd(out, 'apply')
        self.assertEqual((applied['failure'], applied['batch_result'], applied['uploaded']), (0, 1, 2))
        self.assertEqual(env.cloud_files()[BARE][1], b'up' * 5000)
        self.assertEqual(env.cloud_files()['second.dat'][1], b'second')
        self.assertEqual(cmd(out, 'check', 1)['status'], UP_TO_DATE)
        self.assertEqual(sorted(err for _, res, err in out[-1]['diag'] if res == 11), [-1, -1, 500])   # fault, lost reply, 500
        # A final answer (403: signed URL refused) is not retried.
        env.put(BARE_PATH, b'v2' * 100)
        out = env.run(*RULES, 'check', 'httpfault\tPUT /up/ 403', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['UPLOAD'])
        self.assertEqual([err for _, res, err in out[-1]['diag'] if res == 11], [403])

    def test_commit_refused_and_refused_calls(self):
        env = self.env
        env.put(BARE_PATH, b'z')
        out = env.run(*RULES, 'opt\tcommit_false\t1', 'check', 'resolve\t0\t1', 'apply')
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['batch_result']), (E['COMMIT'], 2))
        out = env.run(*RULES, 'opt\trefuse\tCloud.GetAppFileChangelist#1\t15', 'check')
        self.assertEqual(cmd(out, 'check')['failure'], E['REFUSED'])
        out = env.run(*RULES, 'check', 'resolve\t0\t1', 'opt\trefuse\tCloud.BeginAppUploadBatch#1\t25', 'apply')
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['eresult']), (E['REFUSED'], 25))
        self.assertIn(25, [err for _, res, err in out[-1]['diag'] if res == 10], 'cloud.failed 10 carries the EResult')

    def test_encrypted_files_and_explicit_delete_tickets_are_refused(self):
        env = self.env
        env.cloud([(DOC, b'c', 1)])
        out = env.run(*RULES, 'opt\tencrypted\t1', 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['ENCRYPTED'])
        out = env.run(*RULES, 'opt\texplicit_delete\t1', 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['CHANGED'])
        out = env.run(*RULES, 'opt\twrong_sha\t2', 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['CHANGED'])
        self.assertFalse((env.work / DOC_PATH).exists(), 'refused tickets never write the save')
        env.put(BARE_PATH, b'u')
        out = env.run(*RULES, 'opt\tencrypt_upload\t1', 'check', 'resolve\t1\t1', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['ENCRYPTED'])
        out = env.run(*RULES, 'opt\tbad_method\t1', 'check', 'resolve\t1\t1', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['PROTOCOL'])
        out = env.run(*RULES, 'opt\tbad_method\t2', 'check', 'resolve\t1\t1', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['PROTOCOL'])
        self.assertNotIn(BARE, env.cloud_files())

    def test_zip_wrapped_downloads_stored_and_deflate(self):
        env = self.env
        data = (b'save line %d\n' * 1) * 1
        big = b''.join(b'record %06d: ' % i + bytes(range(40)) for i in range(3000))
        env.cloud([(DOC, data, 10), (BARE, big, 11)])
        with zipfile.ZipFile(env.work / 'cloudstate/zip-1', 'w', zipfile.ZIP_DEFLATED) as z:
            z.writestr('remote.dat', big)
        out = env.run(*RULES, 'opt\tzip\t1', 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], 0)
        self.assertEqual(env.read(DOC_PATH), data)
        self.assertEqual(env.read(BARE_PATH), big)
        self.assertEqual(out[-1]['zip'], 2)
        # A damaged archive (other content, valid CRC) never reaches the save folder.
        env.cloud([(DOC, data, 10), (BARE, big + b'!', 12)], change=300)
        with zipfile.ZipFile(env.work / 'cloudstate/zip-1', 'w', zipfile.ZIP_DEFLATED) as z:
            z.writestr('remote.dat', big + b'?')
        out = env.run(*RULES, 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['DAMAGED'])
        self.assertEqual(env.read(BARE_PATH), big)
        raw = bytearray((env.work / 'cloudstate/zip-1').read_bytes())
        raw[40] ^= 0xff
        (env.work / 'cloudstate/zip-1').write_bytes(bytes(raw))
        out = env.run(*RULES, 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['DAMAGED'])

    def test_ets2_profiles_download_with_steam_framing_headers_and_keep_their_spelling(self):
        """Euro Truck Simulator 2 (227300) as seen on the console (74 Cloud files there, 68 here) under
        %WinMyDocuments%Euro Truck Simulator 2/steam_profiles/<hex id>/..., nested save folders,
        zipped large saves, a name stored with backslashes, an other-OS rule, and download/upload
        tickets that name the request framing (Host = url_host, as Steam's S3 tickets do). The
        transport refuses framing headers (download_cloud_http_send), so they must never reach it:
        before the fix every download failed with E_DOWNLOAD (cloud.failed 6/10)."""
        env = self.env
        root = '%WinMyDocuments%Euro Truck Simulator 2/steam_profiles'
        local = f'{DOCS}/Euro Truck Simulator 2/steam_profiles'
        env.put(f'{DOCS}/Euro Truck Simulator 2/game.log.txt', b'log')   # the game ran once already
        big = b''.join(b'economy : _nameless.%06X {\n truck: %d\n}\n' % (i, i % 7) for i in range(12000))
        files = []
        for pid in ['4A6F686E', '50726F66696C6532']:
            files.append((f'{root}/{pid}/profile.sii', b'SiiNunit\n{ profile : ' + pid.encode() + b' }\n', 1700000100))
            files.append((f'{root}/{pid}/save/autosave/game.sii', big + pid.encode(), 1700000101))
            files.append((f'{root}/{pid}/save/autosave/info.sii', b'info ' + pid.encode(), 1700000102))
            for slot in range(1, 11):
                files.append((f'{root}/{pid}/save/{slot}/info.sii', b'slot %d' % slot, 1700000103))
                files.append((f'{root}/{pid}/save/{slot}/preview.tobj', bytes(range(256)) * 4, 1700000104))
                files.append((f'{root}/{pid}/save/{slot}/game.sii', b'game %d ' % slot + pid.encode(), 1700000105))
        files.append(('%WinMyDocuments%Euro Truck Simulator 2\\steam_profiles\\4A6F686E\\controls.sii', b'controls', 1700000106))
        files.append((f'{root}/4A6F686E/config_local.cfg', b'uset g_lang "pl_pl"', 1700000107))
        self.assertEqual(len(files), 66 + 2)
        env.cloud(files)
        for i, (name, data, _) in enumerate(files):
            if name.endswith('/game.sii') and 'autosave' in name:
                with zipfile.ZipFile(env.work / f'cloudstate/zip-{i}', 'w', zipfile.ZIP_DEFLATED) as z:
                    z.writestr(name.rsplit('/', 1)[1], data)
        rules = ['ufs\t1000000000\t500', 'rule\tWinMyDocuments\tEuro Truck Simulator 2/steam_profiles\t*\t1\t1\t0',
                 'rule\tMacAppSupport\tEuro Truck Simulator 2/steam_profiles\t*\t1\t0\t1']   # other OS: ignored
        out = env.run(*rules, 'opt\thost_header\t1', 'check', 'apply', 'check')
        first, applied, again = cmd(out, 'check', 0), cmd(out, 'apply'), cmd(out, 'check', 1)
        self.assertEqual((first['status'], first['downloads'], first['unmapped']), (READY, len(files), 0), first)
        self.assertEqual((applied['failure'], applied['downloaded']), (0, len(files)), applied)
        self.assertEqual(out[-1]['framing'], 0, 'framing headers never reach the transport')
        self.assertEqual(out[-1]['zip'], 2)
        self.assertEqual((again['status'], again['unchanged']), (UP_TO_DATE, len(files)))
        # Folders and files keep the Cloud spelling (hex profile ids are upper case; the
        # console file system is case-sensitive).
        self.assertEqual(sorted(os.listdir(env.work / local)), ['4A6F686E', '50726F66696C6532'])
        self.assertEqual(env.read(f'{local}/4A6F686E/save/autosave/game.sii'), big + b'4A6F686E')
        self.assertEqual(env.read(f'{local}/50726F66696C6532/save/10/preview.tobj'), bytes(range(256)) * 4)
        self.assertEqual(env.read(f'{local}/4A6F686E/controls.sii'), b'controls')
        self.assertEqual(env.read(f'{DOCS}/Euro Truck Simulator 2/game.log.txt'), b'log')
        # The game saves: the upload keeps Steam's name (backslashes included) and the ticket's
        # Host/Content-Length/Expect headers are honoured by the transport, not passed twice.
        env.put(f'{local}/4A6F686E/controls.sii', b'controls v2', mtime=1700000200)
        env.put(f'{local}/4A6F686E/save/2/game.sii', b'game 2 v2', mtime=1700000201)
        out = env.run(*rules, 'opt\thost_header\t1', 'check', 'resolve\t1\t1', 'apply')
        # first upload from this console replaces Cloud saves: the player confirms it (first-overwrite guard)
        self.assertEqual((cmd(out, 'check')['status'], cmd(out, 'check')['conflicts'], cmd(out, 'check')['first_overwrite']), (CONFLICT, 2, 1))
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['uploaded']), (0, 2))
        self.assertEqual(out[-1]['framing'], 0)
        cloud = env.cloud_files()
        self.assertEqual(cloud['%WinMyDocuments%Euro Truck Simulator 2\\steam_profiles\\4A6F686E\\controls.sii'][1], b'controls v2')
        self.assertEqual(cloud[f'{root}/4A6F686E/save/2/game.sii'][1], b'game 2 v2')
        self.assertEqual(len(cloud), len(files))

    def test_api_cloud_app_without_savefiles_syncs_gbe_remote_folder(self):
        """Trine (35700) and ETS2 use ISteamRemoteStorage only: appinfo "ufs" holds just quota and
        maxnumfiles. Cloud files are bare names, mapped 1:1 into gbe's local_save_path layout
        (<prefix>/.../Steam/userdata/<Steam3AccountID>/<appid>/remote), downloaded before the launch
        (folders created inside the Wine prefix) and uploaded after the session with Steam's names."""
        env = self.env
        self.assertFalse((env.work / 'prefix/drive_c/Program Files (x86)').exists())
        files = [('profile.dat', b'P' * 3000, 1700000001), ('Savegames/Slot1.trn', os.urandom(70000), 1700000002),
                 ('Savegames\\Slot2.trn', b'slot two', 1700000003), ('options.cfg', b'', 1700000004)]
        env.cloud(files)
        rules = ['ufs\t104857600\t1000']   # no savefiles rules
        out = env.run(*rules, 'opt\thost_header\t1', 'opt\tzip\t1', 'check', 'apply', 'check')
        first, applied, again = cmd(out, 'check', 0), cmd(out, 'apply'), cmd(out, 'check', 1)
        self.assertEqual((first['status'], first['downloads'], first['unmapped']), (READY, 4, 0), first)
        self.assertEqual((applied['failure'], applied['downloaded']), (0, 4), applied)
        self.assertEqual((again['status'], again['unchanged']), (UP_TO_DATE, 4))
        self.assertEqual(env.read(f'{REMOTE}/Savegames/Slot1.trn'), files[1][1])
        self.assertEqual(env.read(f'{REMOTE}/Savegames/Slot2.trn'), b'slot two')
        self.assertEqual(env.read(f'{REMOTE}/options.cfg'), b'')
        self.assertEqual(sorted(os.listdir(env.work / REMOTE)), ['Savegames', 'options.cfg', 'profile.dat'])
        # After the session (gbe wrote through Wine): changed and new saves go up under Steam's names.
        env.put(f'{REMOTE}/Savegames/Slot2.trn', b'slot two v2', mtime=1700000100)
        env.put(f'{REMOTE}/Savegames/Slot3.trn', b'slot three', mtime=1700000101)
        out = env.run(*rules, 'opt\thost_header\t1', 'check', 'resolve\t1\t1', 'apply')
        self.assertEqual(cmd(out, 'check')['conflicts'] + cmd(out, 'check')['uploads'], 2)
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['uploaded']), (0, 2))
        cloud = env.cloud_files()
        self.assertEqual(cloud['Savegames\\Slot2.trn'][1], b'slot two v2')
        self.assertEqual(cloud['Savegames/Slot3.trn'][1], b'slot three')
        self.assertEqual(out[-1]['framing'], 0)

    def test_ticket_naming_another_host_is_refused_and_local_case_wins(self):
        env = self.env
        env.cloud([(DOC, b'cloud', 10)])
        out = env.run(*RULES, 'opt\thost_header\t2', 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['PROTOCOL'])
        self.assertEqual((out[-1]['http'], out[-1]['framing']), (0, 0))
        self.assertFalse((env.work / DOC_PATH).exists())
        # A save folder already on disk in another spelling is the slot the Cloud file replaces
        # (no second folder that differs only in case).
        env.cloud([('%WinMyDocuments%My Games/Foo/Profile1/save.sav', b'new', 20)], change=200)
        env.put(f'{DOCS}/My Games/Foo/profile1/save.sav', b'old')
        rules = ['ufs\t1000000\t100', 'rule\tWinMyDocuments\tMy Games/Foo\t*.sav\t1\t1\t0']
        out = env.run(*rules, 'check', 'resolve\t2\t1', 'apply')
        self.assertEqual(cmd(out, 'check')['status'], CONFLICT)
        self.assertEqual(cmd(out, 'apply')['failure'], 0)
        self.assertEqual(os.listdir(env.work / f'{DOCS}/My Games/Foo'), ['profile1'])
        self.assertEqual(env.read(f'{DOCS}/My Games/Foo/profile1/save.sav'), b'new')

    def test_new_save_joins_an_existing_folder_spelled_in_another_case(self):
        """ETS2 on the console (2026-10-26): an older sync left profiles/626b72797374656b/config.cfg; the next one
        downloaded the profile's other files under the Cloud spelling 626B72797374656B, so the case-sensitive
        file system held two folders and the game (through Wine) saw a profile without profile.sii. New files go
        into the folder already on disk, as on Windows."""
        if not shutil.which('hdiutil'):
            self.skipTest('hdiutil niedostępny')
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        image, mount = Path(scratch.name) / 'cs.dmg', Path(scratch.name) / 'cs'
        try:
            subprocess.run(['hdiutil', 'create', '-size', '16m', '-fs', 'Case-sensitive APFS', '-volname', 'PS5CS', '-o', str(image)],
                           check=True, capture_output=True, timeout=90)
            mount.mkdir()
            subprocess.run(['hdiutil', 'attach', str(image), '-mountpoint', str(mount), '-nobrowse'], check=True, capture_output=True, timeout=90)
        except (subprocess.SubprocessError, OSError) as error:
            self.skipTest(f'hdiutil nie utworzył obrazu: {error}')
        self.addCleanup(subprocess.run, ['hdiutil', 'detach', str(mount), '-force'], capture_output=True, timeout=90)
        env = Env(self, mount / 'w')
        self.addCleanup(env.close)
        env.put(f'{REMOTE}/profiles/626b72797374656b/config.cfg', b'cfg', mtime=1700000001)
        env.cloud([('profiles/626B72797374656B/config.cfg', b'cfg', 1700000001),
                   ('profiles/626B72797374656B/profile.sii', b'profile', 1700000002),
                   ('profiles/626B72797374656B/save/1/game.sii', b'game', 1700000003)])
        out = env.run('ufs\t104857600\t1000', 'check', 'apply', 'check')
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['downloaded']), (0, 2))
        self.assertEqual(cmd(out, 'check', 1)['status'], UP_TO_DATE)
        self.assertEqual(os.listdir(env.work / f'{REMOTE}/profiles'), ['626b72797374656b'])
        self.assertEqual(env.read(f'{REMOTE}/profiles/626b72797374656b/profile.sii'), b'profile')
        self.assertEqual(env.read(f'{REMOTE}/profiles/626b72797374656b/save/1/game.sii'), b'game')

    # ---------------- malformed / unusual Cloud data ----------------
    def test_malformed_changelists_are_rejected(self):
        env = self.env
        env.cloud([(DOC, b'a', 1), ('%WinMyDocuments%My Games/Foo/b.sav', b'b', 2)])
        for opt in ['delta', 'missing_sha', 'dup', 'bad_prefix']:
            with self.subTest(opt=opt):
                out = env.run(*RULES, f'opt\t{opt}\t1', 'check')
                self.assertEqual((cmd(out, 'check')['rc'] != 0, cmd(out, 'check')['failure']), (True, E['PROTOCOL']))
        env.cloud([(DOC, b'a', 1), (DOC.upper(), b'b', 2)])
        out = env.run(*RULES, 'check')
        self.assertEqual(cmd(out, 'check')['failure'], E['PROTOCOL'], 'case-insensitive duplicate names')

    def test_unmapped_unsafe_and_forgotten_files_are_never_touched(self):
        env = self.env
        env.cloud([('%WinAppDataLocal%Other/x.bin', b'x', 1), ('%WinMyDocuments%My Games/Foo/../../evil.sav', b'e', 1),
                   ('%WinMyDocuments%My Games/Foo/forgot.sav', b'f', 1, 1), (DOC, b'ok', 3), ('%Unknown%x.sav', b'u', 1)])
        env.put(f'{DOCS}/My Games/Foo/forgot.sav', b'local-forgot')
        out = env.run(*RULES, 'check', 'apply')
        check = cmd(out, 'check')
        self.assertEqual((check['unmapped'], check['unavailable'], check['downloads']), (3, 1, 1))
        self.assertEqual(cmd(out, 'apply')['downloaded'], 1)
        self.assertEqual(env.read(f'{DOCS}/My Games/Foo/forgot.sav'), b'local-forgot')
        self.assertFalse((env.work / 'prefix/drive_c/users/prospero/evil.sav').exists())
        self.assertFalse(any('evil' in str(p) for p in env.work.rglob('*')))

    def test_symlink_in_save_slot_is_unavailable(self):
        env = self.env
        target = env.put('outside/secret.txt', b'secret')
        link = env.work / DOC_PATH
        link.parent.mkdir(parents=True)
        link.symlink_to(target)
        env.cloud([(DOC, b'cloud', 1)])
        out = env.run(*RULES, 'check', 'apply')
        self.assertEqual(cmd(out, 'check')['unavailable'], 1)
        self.assertEqual(target.read_bytes(), b'secret')
        self.assertTrue(link.is_symlink())

    def test_unsupported_rules_none_and_missing_prefix(self):
        env = self.env
        out = env.run('ufs\t100\t1', 'rule\tMacHome\tx\t*\t0\t1\t0', 'check')
        self.assertEqual(cmd(out, 'check')['status'], UNSUPPORTED)
        out = env.run('ufs\t100\t1', 'rule\tMacHome\tx\t*\t0\t0\t1', 'check')
        self.assertEqual(cmd(out, 'check')['status'], UP_TO_DATE, 'a Mac-only rule is ignored')
        out = env.run('ufs\t100\t1', 'rule\tWinMyDocuments\t../up\t*\t0\t1\t0', 'check')
        self.assertEqual(cmd(out, 'check')['status'], UNSUPPORTED)
        out = env.run('nocloud', 'check')
        self.assertEqual(cmd(out, 'check')['status'], NONE)
        self.assertEqual(out[-1]['calls'], {}, 'no Steam call for a game without Cloud')
        shutil.rmtree(env.work / 'prefix')
        out = env.run(*RULES, 'check')
        self.assertEqual(cmd(out, 'check')['failure'], E['LOCATION'])

    def test_ufs_without_quota_or_locations_is_no_cloud(self):
        # Wave 4: Cloud switched off in appinfo (quota 0, no savefiles) showed "not supported".
        out = self.env.run('ufs\t0\t0', 'check')
        self.assertEqual(cmd(out, 'check')['status'], NONE)

    def test_game_folder_rule_never_touches_ps5steam_metadata_or_steam_settings(self):
        # Wave 4: a GameInstall rule for the whole folder scanned and wrote .ps5steam/ and steam_settings/.
        env = self.env
        env.put('game/.ps5steam/install.rec', b'record')
        env.put('game/bin/steam_settings/configs.user.ini', b'account_name=secret')
        env.put('game/saves/a.sav', b'save')
        env.cloud([('%GameInstall%.ps5steam/install.rec', b'evil', 1), ('%GameInstall%bin/Steam_Settings/configs.user.ini', b'evil', 1)])
        out = env.run('ufs\t1000000\t100', 'rule\tgameinstall\t\t*\t1\t1\t0', 'check', 'resolve\t2\t1', 'apply')
        check = cmd(out, 'check')
        self.assertEqual((check['unmapped'], check['downloads']), (2, 0), check)
        names = [i['name'] for i in check['items']]
        self.assertTrue(any(n.endswith('saves/a.sav') for n in names), names)
        self.assertFalse(any('ps5steam' in n.lower() or 'steam_settings' in n.lower() for n in names), names)
        self.assertEqual(env.read('game/.ps5steam/install.rec'), b'record')
        self.assertEqual(env.read('game/bin/steam_settings/configs.user.ini'), b'account_name=secret')

    def test_game_not_installed_keeps_its_files_unavailable(self):
        env = self.env
        shutil.rmtree(env.work / 'game')
        env.cloud([(GAME, b'g', 1), (DOC, b'd', 2)])
        out = env.run(*RULES, 'check', 'apply')
        self.assertEqual((cmd(out, 'check')['unavailable'], cmd(out, 'check')['downloads']), (1, 1))
        self.assertFalse((env.work / 'game').exists())
        self.assertEqual(env.read(DOC_PATH), b'd')

    def test_placeholders_and_wine_shell_folders(self):
        env = self.env
        (env.work / 'prefix/user.reg').write_text(
            'WINE REGISTRY Version 2\n\n[Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Explorer\\\\User Shell Folders] 1700000000\n'
            '"Personal"=str(2):"%USERPROFILE%\\\\My Documents"\n"AppData"="C:\\\\users\\\\prospero\\\\Roaming2"\n"Bad"="D:\\\\x"\n' + 'x' * 9000 + '\n')
        name = f'%WinMyDocuments%Studio/{STEAMID}/a.sav'
        roam = f'%WinAppDataRoaming%Game/{ACCOUNT}.cfg'
        env.cloud([(name, b'A', 1), (roam, b'R', 2)])
        out = env.run('ufs\t0\t0', 'rule\tWinMyDocuments\tStudio/{64BitSteamID}\t*.sav\t0\t1\t0',
                      'rule\tWinAppDataRoaming\tGame\t*.cfg\t0\t0\t0', 'check', 'apply')
        self.assertEqual(cmd(out, 'apply')['downloaded'], 2)
        self.assertEqual(env.read(f'prefix/drive_c/users/prospero/My Documents/Studio/{STEAMID}/a.sav'), b'A')
        self.assertEqual(env.read(f'prefix/drive_c/users/prospero/Roaming2/Game/{ACCOUNT}.cfg'), b'R')

    def test_too_large_local_save_is_refused(self):
        env = self.env
        p = env.put(BARE_PATH, b'')
        os.truncate(p, 64 * 1024 * 1024 + 1)
        out = env.run(*RULES, 'check')
        self.assertEqual(cmd(out, 'check')['failure'], E['TOO_LARGE'])

    # ---------------- interruptions ("power loss") ----------------
    def test_power_loss_during_download_keeps_old_or_new_and_resumes(self):
        env = self.env
        self.synced(b'old-save')
        env.cloud([(DOC, b'new-save', 1700000777), (BARE, b'second', 5)], change=400)
        env.run(*RULES, 'check', 'fault\tbackup-rename\texit', 'apply', code=77)
        self.assertEqual(env.read(DOC_PATH), b'old-save', 'crash while backing up: save untouched')
        env.run(*RULES, 'check', 'fault\tsave-rename\texit', 'apply', code=77)
        self.assertIn(env.read(DOC_PATH), [b'old-save', b'new-save'])
        backups = [p.read_bytes() for p in (env.state() / 'backup').rglob('save1.sav')]
        self.assertEqual(set(backups), {b'old-save'}, 'replaced version backed up before the write')
        self.assertTrue(list((env.work / DOCS / 'My Games/Foo').glob('.save1.sav.ps5steam-tmp')), 'interrupted temp left')
        out = env.run(*RULES, 'check', 'apply', 'check')
        self.assertEqual(cmd(out, 'apply')['failure'], 0)
        self.assertEqual(env.read(DOC_PATH), b'new-save')
        self.assertEqual(env.read(BARE_PATH), b'second')
        self.assertFalse(list((env.work / DOCS / 'My Games/Foo').glob('.*tmp')), 'temp cleaned by the next scan')
        self.assertEqual(cmd(out, 'check', 1)['status'], UP_TO_DATE)

    def test_failure_between_downloads_keeps_baseline_and_finishes_later(self):
        env = self.env
        env.cloud([(DOC, b'a', 1), (BARE, b'b', 2)])
        out = env.run(*RULES, 'check', 'fault\tafter-download\tfail', 'apply')
        self.assertEqual((cmd(out, 'apply')['failure'], cmd(out, 'apply')['downloaded']), (E['LOCAL_IO'], 1))
        self.assertFalse((env.state() / 'baseline.txt').exists())
        out = env.run(*RULES, 'check', 'apply')
        self.assertEqual((cmd(out, 'check')['downloads'], cmd(out, 'check')['unchanged']), (1, 1))
        self.assertEqual(cmd(out, 'apply')['failure'], 0)

    def test_power_loss_during_upload_commit_and_baseline_write(self):
        env = self.env
        self.synced(b'v1')
        env.put(DOC_PATH, b'v2')
        env.run(*RULES, 'check', 'resolve\t1\t0', 'fault\tcommit\texit', 'apply', code=77)
        self.assertEqual(env.cloud_files()[DOC][1], b'v1', 'nothing committed')
        out = env.run(*RULES, 'check', 'resolve\t1\t0', 'fault\tbaseline\texit', 'apply', code=77)
        self.assertEqual(env.cloud_files()[DOC][1], b'v2')
        out = env.run(*RULES, 'check')
        self.assertEqual(cmd(out, 'check')['status'], UP_TO_DATE, 'both sides equal: no conflict after the crash')
        self.assertEqual(env.read(DOC_PATH), b'v2')

    def test_backup_failure_stops_before_replacing(self):
        env = self.env
        self.synced(b'v1')
        env.cloud([(DOC, b'v2', 9)], change=500)
        out = env.run(*RULES, 'check', 'fault\tbackup\tfail', 'apply')
        self.assertEqual(cmd(out, 'apply')['failure'], E['BACKUP'])
        self.assertEqual(env.read(DOC_PATH), b'v1')

    def test_backups_keep_newest_five(self):
        env = self.env
        self.synced(b'v0')
        for i in range(1, 8):
            env.cloud([(DOC, b'v%d' % i, 100 + i)], change=600 + i)
            out = env.run(*RULES, 'check', 'apply')
            self.assertEqual(cmd(out, 'apply')['failure'], 0)
        dirs = sorted(p.name for p in (env.state() / 'backup').iterdir())
        self.assertEqual(len(dirs), 5, dirs)
        kept = sorted(p.read_bytes() for p in (env.state() / 'backup').rglob('save1.sav'))
        self.assertEqual(kept, [b'v2', b'v3', b'v4', b'v5', b'v6'], dirs)

    # ---------------- other entry points ----------------
    def test_launch_intent_reports_pending_operations(self):
        out = self.env.run('opt\tpending\t2', 'intent', 'opt\tpending\t0', 'intent')
        self.assertEqual((cmd(out, 'intent', 0)['pending'], cmd(out, 'intent', 0)['mask']), (2, 0b110))
        self.assertEqual((cmd(out, 'intent', 1)['rc'], cmd(out, 'intent', 1)['pending']), (0, 0))
        self.assertTrue((self.env.state() / 'client-id.txt').read_text().strip().isdigit())

    def test_cm_adapter_uses_service_method_151(self):
        a = cmd(self.env.run('adapter'), 'adapter')
        self.assertEqual((a['rc'], a['eresult'], a['kind'], a['timeout'], a['method'], a['reply']), (0, 1, 151, 20000, 'Cloud.X#1', 2))
        self.assertEqual((a['forgets'], a['denied'], a['allowed'], a['steamid_ok']), (1, -6, 0, 1))

    def test_fuzzed_changelists_and_download_tickets(self):
        env = self.env
        env.cloud([(DOC, b'a' * 300, 1), (GAME, b'g', 2), (BARE, b'b', 3), ('%WinMyDocuments%My Games/Foo/z.sav', b'z', 4, 2)])
        out = env.run(*RULES, 'fuzz\t1\t400\tCloud.GetAppFileChangelist#1\t0', 'fuzz\t7\t60\tCloud.ClientFileDownload#1\t1')
        for f in [x for x in out if x['cmd'] == 'fuzz']:
            self.assertEqual(f['memory'], 0)
            self.assertGreater(f['ok'] + f['failed'], 0)


if __name__ == '__main__':
    unittest.main()
