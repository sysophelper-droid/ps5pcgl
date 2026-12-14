"""Local games, stage 2 (docs/LOCAL_GAMES.md section 11): steam_appid.txt, local-meta.bin (rename, manual match, "Usuń
dopasowanie", automatic lookups with a negative cache), the number of a moved game, local_manage.c file work and the
game_meta.c worker (automatic unique exact search, descriptions with their disk cache, manual search/pick) against a fake
store.steampowered.com (throwaway CA, 127.0.0.1). ASan/UBSan; the managed memory counter returns to 0. No real network."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import urllib.parse

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts')); sys.path.insert(0, str(ROOT / 'tests'))
import network_deps  # noqa: E402
import make_test_pe as M  # noqa: E402
from gog_fake import FakeServer, make_certs, response, trust_source  # noqa: E402

SOURCES = ['local_games.c', 'local_batch.c', 'local_library.c', 'local_meta.c', 'local_manage.c', 'provider_local.c', 'provider.c', 'game_meta.c', 'steam_store.c','html_text.c',
           'gog_json.c', 'steam_transport.c', 'steam_wire.c', 'memory_budget.c', 'net_platform.c', 'tls_platform.c', 'private_store.c',
           'settings_platform.c', 'contract_json.c', 'pe_image.c', 'storage_targets.c', 'i18n.c', 'i18n_plural.c', 'app_paths.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
FILE, AUTO, MANUAL = 1, 2, 3
SEARCH, NAME = 1, 2
WEEK = 7 * 86400
DESC_LOADING, DESC_READY, DESC_MISSING, DESC_ERROR = 1, 2, 3, 4
ELLIPSIS = '…'
MIB = 1024 * 1024


def exe():
    return M.make_game(arch=64, imports=("kernel32.dll", "d3d11.dll")).build() + b'\0' * (2 * MIB)


class StoreRoute:
    """Answers storesearch by term and appdetails by AppID; records the requests."""
    def __init__(self, searches=None, details=None):
        self.searches, self.details, self.seen = searches or {}, details or {}, []

    def __call__(self, req):
        q = dict(req.pairs); self.seen.append((req.path, q))
        if req.path == '/api/storesearch/':
            items = [{'type': 'app', 'name': n, 'id': a} for a, n in self.searches.get(q.get('term'), [])]
            return response(200, {'total': len(items), 'items': items})
        if req.path == '/api/appdetails':
            appid = int(q['appids']); d = self.details.get(appid)
            if d is None:
                return response(200, {str(appid): {'success': False}})
            name, text = d[0], d[1]; about = d[2] if len(d) > 2 else {}
            return response(200, {str(appid): {'success': True, 'data': {'name': name, 'short_description': text.get(q.get('l'), ''),
                                                                         'about_the_game': about.get(q.get('l'), '')}}})
        return response(404, b'{}')


class LocalMetaTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = Path(cls.tmp.name); source, archive = network_deps.build(host=True)
        cls.certs = work / 'certs'; cls.certs.mkdir(); make_certs(cls.certs, ['store.steampowered.com'])
        trust = work / 'trust.c'; trust.write_text(trust_source(cls.certs))
        cls.exe = work / 'local_meta_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-D_DARWIN_C_SOURCE', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-DSTEAM_TRANSPORT_TEST=1', '-pthread', '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"', str(trust), str(ROOT / 'tests/local_meta_harness.c'),
                        *[str(ROOT / 'src' / f) for f in SOURCES], str(archive), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.case = tempfile.TemporaryDirectory(); self.w = Path(self.case.name)
        for d in ('data', 'mnt/usb0/Games', 'priv/local'):
            (self.w / d).mkdir(parents=True)
        os.chmod(self.w / 'priv', 0o700)
        self.games = self.w / 'mnt/usb0/Games'; self.local = self.w / 'priv/local'

    def tearDown(self):
        self.case.cleanup()

    def game(self, root, name, appid_text=None):
        d = root / name; d.mkdir(parents=True, exist_ok=True); (d / (name.split()[0].strip('_') + '.exe')).write_bytes(exe())
        if appid_text is not None:
            (d / 'steam_appid.txt').write_bytes(appid_text if isinstance(appid_text, bytes) else appid_text.encode())
        return d

    def h(self, *ops, server=None, env=None):
        r = subprocess.run([str(self.exe), 'open', self.w / 'priv', self.local, self.w / 'data', self.w / 'mnt', *map(str, ops)],
                           capture_output=True, text=True, env={**ENV, **(env or {})}, timeout=300)
        if server:
            server.close()
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-6000:])
        lines = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1], {'memory_current': 0})
        self.diags = [json.loads(x) for x in r.stderr.splitlines() if x.startswith('{"diag"')]
        self.stderr = r.stderr
        return [x for x in lines[:-1] if x['op'] != 'open']

    def listed(self, out, n=-1):
        return {g['folder']: g for g in [x for x in out if x['op'] == 'list'][n]['games']}

    # ---- steam_appid.txt ----
    def test_steam_appid_file_is_read_strictly(self):
        self.game(self.games, 'Portal2', b'\xef\xbb\xbf 620\r\n')
        self.game(self.games, 'Letters', 'abc')
        self.game(self.games, 'Zero', '0')
        self.game(self.games, 'Huge', '268435456')
        self.game(self.games, 'Long', '1' * 10)
        self.game(self.games, 'Nothing')
        link = self.game(self.games, 'Linked'); (self.w / 'appid.txt').write_text('70'); (link / 'steam_appid.txt').symlink_to(self.w / 'appid.txt')
        g = self.listed(self.h('list'))
        self.assertEqual((g['Portal2']['file'], g['Portal2']['appid'], g['Portal2']['match'], g['Portal2']['name']), (620, 620, FILE, 'Portal2'))
        for name in ('Letters', 'Zero', 'Huge', 'Long', 'Nothing', 'Linked'):
            self.assertEqual((g[name]['file'], g[name]['appid'], g[name]['match']), (0, 0, 0), name)

    # ---- local-meta.bin ----
    def test_rename_match_unmatch_persist_and_never_log_names(self):
        self.game(self.games, 'Foo_Game'); self.game(self.games, 'Bar', '440')
        out = self.h('rename', 'Foo_Game', 'Mój Foo\x01', 'match', 'Bar', '70', 'Half-Life', 'list')
        g = self.listed(out)
        self.assertEqual((g['Foo_Game']['name'], g['Foo_Game']['renamed']), ('Mój Foo', 1))
        self.assertEqual((g['Bar']['appid'], g['Bar']['match'], g['Bar']['name']), (70, MANUAL, 'Half-Life'))   # the pick beats the file
        self.assertGreaterEqual(out[-1]['attaches'], 2)                                                       # published again
        g = self.listed(self.h('list'))                                                                        # local-meta.bin read back
        self.assertEqual((g['Foo_Game']['name'], g['Bar']['name'], g['Bar']['appid']), ('Mój Foo', 'Half-Life', 70))
        g = self.listed(self.h('unmatch', 'Bar', 'rename', 'Foo_Game', '', 'list'))
        self.assertEqual((g['Bar']['appid'], g['Bar']['match'], g['Bar']['no_match'], g['Bar']['name']), (0, 0, 1, 'Bar'))   # no file either
        self.assertEqual((g['Foo_Game']['name'], g['Foo_Game']['renamed']), ('Foo_Game', 0))
        data = (self.w / 'priv/local-meta.bin').read_bytes()
        self.assertEqual(data[:4], b'LCMD'); self.assertEqual(oct((self.w / 'priv/local-meta.bin').stat().st_mode & 0o777), '0o600')
        for line in self.stderr.splitlines():
            self.assertNotIn('Foo', line); self.assertNotIn('Half', line)

    def test_offline_installed_game_keeps_its_metadata_after_rescan(self):
        games = self.w / 'data/ps5pcgamelauncher/games'
        installed = self.game(games, 'setup_fixture')
        (installed / '.ps5pcgl-offline').write_text('PCGL-INNO\nSynthetic Product')
        self.game(games, 'other-provider')
        initial = self.listed(self.h('list'))
        self.assertEqual(list(initial), ['Synthetic Product'])
        self.h('rename', 'Synthetic Product', 'My Local Game', 'match', 'Synthetic Product', '70', 'Half-Life')
        saved = self.listed(self.h('list'))['Synthetic Product']
        self.assertEqual((saved['id'], saved['name'], saved['appid']),
                         (initial['Synthetic Product']['id'], 'My Local Game', 70))

    def test_corrupt_meta_file_is_kept_aside(self):
        self.game(self.games, 'Foo')
        self.h('rename', 'Foo', 'X')
        path = self.w / 'priv/local-meta.bin'; data = bytearray(path.read_bytes()); data[14] ^= 0xff; path.write_bytes(bytes(data))
        g = self.listed(self.h('list'))
        self.assertEqual(g['Foo']['name'], 'Foo')
        self.assertTrue((self.w / 'priv/local-meta.bin.bad').exists())
        self.assertIn(15, [d['result'] for d in self.diags if d['diag'] == self.diag('DIAG_LOCAL_SCAN')])

    def diag(self, name):
        import re
        header = (ROOT / 'src/diagnostics.h').read_text()
        names = re.findall(r'\bDIAG_[A-Z_0-9]+\b', header.split('typedef enum {', 1)[1].split('}', 1)[0])
        return names.index(name)

    def test_lookup_queue_negative_cache_and_file_names(self):
        self.game(self.games, 'Plain'); self.game(self.games, 'Portal2', '620'); self.game(self.games, 'Renamed')
        out = self.h('rename', 'Renamed', 'X', 'next', 1000, 'done', 'Plain', 0, '-', 1000, 'next', 1001, 'next', 1000 + WEEK,
                     'done', 'Portal2', 620, 'Portal 2', 2000, 'next', 2001, 'list')
        nexts = [x['jobs'] for x in out if x['op'] == 'next']
        self.assertEqual(sorted((j['folder'], j['kind'], j['appid']) for j in nexts[0]), [('Plain', SEARCH, 0), ('Portal2', NAME, 620), ('Renamed', SEARCH, 0)])
        self.assertEqual(sorted(j['folder'] for j in nexts[1]), ['Portal2', 'Renamed'])            # no result: not again for 7 days
        self.assertIn('Plain', [j['folder'] for j in nexts[2]])
        self.assertNotIn('Portal2', [j['folder'] for j in nexts[3]])                              # its name is known now
        g = self.listed(out)
        self.assertEqual((g['Portal2']['name'], g['Portal2']['match']), ('Portal 2', FILE))
        self.assertEqual(g['Renamed']['name'], 'X')                                               # a rename always wins

    # ---- moves keep the number ----
    def test_move_keeps_id_and_metadata_copy_gets_new_id(self):
        src = self.game(self.games, 'Foo')
        before = self.listed(self.h('rename', 'Foo', 'Moje Foo', 'list'))['Foo']
        dest = self.local / 'Foo'; shutil.copytree(src, dest)
        self.assertEqual(self.h('placed', 'usb:Foo', 1, dest)[0]['rc'], 0)
        shutil.rmtree(src)
        g = self.listed(self.h('rescan', 'list'))
        self.assertEqual((g['Foo']['id'], g['Foo']['root'], g['Foo']['name']), (before['id'], 0, 'Moje Foo'))
        g = self.listed(self.h('list'))                                                            # registry saved: same after a restart
        self.assertEqual(g['Foo']['id'], before['id'])
        # back to the USB drive, and a copy there: the copy is another game with the player's name
        back = self.games / 'Foo'; shutil.copytree(dest, back)
        self.h('placed', 'data:Foo', 1, back); shutil.rmtree(dest)
        g = self.listed(self.h('rescan', 'list'))
        self.assertEqual((g['Foo']['id'], g['Foo']['root']), (before['id'], 1))
        copy = self.local / 'Foo'; shutil.copytree(back, copy)
        self.h('placed', 'usb:Foo', 0, copy)
        games = [x for x in self.h('rescan', 'list') if x['op'] == 'list'][-1]['games']
        self.assertEqual(sorted((x['root'], x['name']) for x in games), [(0, 'Moje Foo'), (1, 'Moje Foo')])
        self.assertEqual(len({x['id'] for x in games}), 2)
        self.assertIn(before['id'], {x['id'] for x in games if x['root'] == 1})

    # ---- local_manage.c ----
    def test_manage_copy_measure_remove_inside_cleanup(self):
        src = self.w / 'src' / 'G'; (src / 'a/b').mkdir(parents=True)
        (src / 'a/b/x.bin').write_bytes(os.urandom(3 * MIB + 5)); (src / 'top.txt').write_bytes(b'top'); (src / 'empty').mkdir()
        out = self.h('measure', src, 'copy', src, self.w / 'dst', 'copy', src, self.w / 'dst')
        self.assertEqual((out[0]['bytes'], out[0]['files'], out[0]['dirs']), (3 * MIB + 8, 2, 3))
        self.assertEqual((out[1]['rc'], out[2]['errno']), (0, 17))                                   # EEXIST: never into an existing folder
        self.assertEqual((self.w / 'dst/a/b/x.bin').read_bytes(), (src / 'a/b/x.bin').read_bytes()); self.assertTrue((self.w / 'dst/empty').is_dir())
        (src / 'ln').symlink_to(self.w)
        out = self.h('copy', src, self.w / 'dst2', 'measure', src)
        self.assertEqual(out[0]['rc'], -1); self.assertFalse((self.w / 'dst2').exists()); self.assertEqual(out[1]['rc'], -1)
        keep = self.w / 'keep.txt'; keep.write_bytes(b'k'); (self.w / 'dst' / 'ln').symlink_to(keep)
        out = self.h('remove', self.w / 'dst', 'inside', self.games / 'X', self.games, '--', 'inside', self.w / 'src' / 'G', self.games, '--',
                     'inside', self.games / '..' / 'Games', self.w / 'mnt/usb0', '--')
        self.assertEqual(out[0]['rc'], 0); self.assertFalse((self.w / 'dst').exists()); self.assertEqual(keep.read_bytes(), b'k')
        self.game(self.games, 'X')
        self.assertEqual([x['ok'] for x in self.h('inside', self.games / 'X', self.games, '--', 'inside', self.w / 'src' / 'G', self.games, '--')], [1, 0])
        (self.games / '.ps5pcgl-copy-00000001' / 'x').mkdir(parents=True); (self.games / '.ps5pcgl-trash-00000002').mkdir()
        # 1.4.2 review: only names local_manage_temp makes (prefix + 8 lowercase hex) are ours; look-alikes stay
        foreign = ['.ps5pcgl-copy-mine', '.ps5pcgl-trash-0000000G', '.ps5pcgl-copy-000000011']
        for name in foreign: (self.games / name).mkdir()
        self.assertEqual(self.h('cleanup', self.games)[0]['rc'], 2)
        self.assertEqual(sorted(p.name for p in self.games.iterdir()), sorted(foreign + ['X']))
        for name in foreign: (self.games / name).rmdir()

    # ---- game_meta.c ----
    def store(self, route):
        return FakeServer(self.certs, route)

    def test_automatic_lookup_unique_exact_match_only(self):
        self.game(self.games, 'Ori_and_the_Will_of_the_Wisps'); self.game(self.games, 'Doom'); self.game(self.games, 'Unknown')
        self.game(self.games, 'P2', '620')
        route = StoreRoute(searches={'Ori and the Will of the Wisps': [(387290, 'Ori and the Blind Forest'), (1057090, 'Ori and the Will of the Wisps™')],
                                     'Doom': [(1, 'DOOM'), (2, 'Doom')], 'Unknown': []},
                           details={620: ('Portal 2', {})})
        s = self.store(route)
        out = self.h('gm', s.port, 'auto', 'lookups', 4, 'list', 'stats', server=s)
        g = self.listed(out)
        self.assertEqual((g['Ori_and_the_Will_of_the_Wisps']['appid'], g['Ori_and_the_Will_of_the_Wisps']['match'], g['Ori_and_the_Will_of_the_Wisps']['name']),
                         (1057090, AUTO, 'Ori and the Will of the Wisps™'))
        self.assertEqual((g['Doom']['appid'], g['Unknown']['appid']), (0, 0))                       # ambiguous / nothing: no guess
        self.assertEqual((g['P2']['name'], g['P2']['match']), ('Portal 2', FILE))
        self.assertEqual([x for x in out if x['op'] == 'list'][-1]['covers'], 2)                    # artwork source changed twice
        self.assertEqual(sorted(q['term'] for p, q in route.seen if p == '/api/storesearch/'), ['Doom', 'Ori and the Will of the Wisps', 'Unknown'])
        # a second start: matches and negative answers are remembered (no request within 7 days)
        s = self.store(StoreRoute())
        out = self.h('gm', s.port, 'auto', 'stats', server=s)
        self.assertEqual(out[-1]['requests'], 0)
        for line in self.stderr.splitlines():
            self.assertNotIn('Ori', line); self.assertNotIn('Doom', line); self.assertNotIn('1057090', line)

    def test_descriptions_cache_and_missing(self):
        self.game(self.games, 'P2', '620'); self.game(self.games, 'Plain')
        route = StoreRoute(details={620: ('Portal 2', {'polish': 'Gra <b>logiczna</b>'}), 220: ('HL2', {'polish': '', 'english': 'Gordon &amp; co'})})
        s = self.store(route)
        env = {'GM_CACHE': str(self.w / 'priv')}
        out = self.h('gm', s.port, 'desc', 'P2', 'desc', 'steam:220', 'desc', 'Plain', 'desc', 'steam:999', server=s, env=env)
        d = [x for x in out if x['op'] == 'desc']
        self.assertEqual((d[0]['first'], d[0]['state'], d[0]['text']), (1, DESC_READY, 'Gra logiczna'))
        self.assertEqual((d[1]['state'], d[1]['text']), (DESC_READY, 'Gordon & co'))
        self.assertEqual((d[2]['state'], d[2]['text']), (DESC_MISSING, ''))                          # no AppID: "Brak opisu"
        self.assertEqual(d[3]['state'], DESC_MISSING)                                               # store has none
        self.assertEqual((self.w / 'priv/descriptions.bin').read_bytes()[:4], b'GMDS')
        s = self.store(StoreRoute())                                                                # from the disk, no request
        out = self.h('gm', s.port, 'desc', 'P2', 'desc', 'steam:220', 'stats', server=s, env=env)
        d = [x for x in out if x['op'] == 'desc']
        self.assertEqual([(x['state'], x['text']) for x in d], [(DESC_READY, 'Gra logiczna'), (DESC_READY, 'Gordon & co')])
        self.assertEqual(out[-1]['requests'], 0)

    def test_descriptions_follow_the_app_language(self):
        """2026-11-02: the description of the app language — English asks l=english only; a switch fetches the other
        language (the language is part of the cache key), switching back serves the language asked again."""
        self.game(self.games, 'P2', '620')
        route = StoreRoute(details={620: ('Portal 2', {'polish': 'Gra logiczna', 'english': 'A puzzle game'})})
        s = self.store(route); env = {'GM_CACHE': str(self.w / 'priv')}
        out = self.h('gm', s.port, 'desc', 'P2', 'lang', 'en', 'desc', 'P2', 'lang', 'pl', 'desc', 'P2', server=s, env=env)
        d = [x for x in out if x['op'] == 'desc']
        self.assertEqual([(x['state'], x['text']) for x in d], [(DESC_READY, 'Gra logiczna'), (DESC_READY, 'A puzzle game'),
                                                                 (DESC_READY, 'Gra logiczna')])
        self.assertEqual([q['l'] for p, q in route.seen if p == '/api/appdetails'], ['polish', 'english', 'polish'])

    def test_offline_description_is_error_not_loading(self):
        self.game(self.games, 'P2', '620')
        out = self.h('gm', 1, 'desc', 'P2', 'full', 'P2')                                           # nothing listens on port 1
        self.assertEqual([x['state'] for x in out if x['op'] in ('desc', 'full')], [DESC_ERROR, DESC_ERROR])
        self.assertIn(2, [d['result'] for d in self.diags if d['diag'] == self.diag('DIAG_GAME_META')])

    # ---- full descriptions (2026-10-30, the details tab "Opis") ----
    def test_full_description_from_steam_about_the_game(self):
        self.game(self.games, 'P2', '620'); self.game(self.games, 'Plain')
        about = '<h2 class="bb_tag">O grze</h2><p>Pierwszy <b>akapit</b>.<br><img src="x.avif"></p><ul><li>Jeden</li><li>Dwa</li></ul>'
        route = StoreRoute(details={620: ('Portal 2', {'polish': 'Gra logiczna'}, {'polish': about}),
                                    220: ('HL2', {'polish': '', 'english': 'Gordon'}, {'english': '<p>Long <i>story</i></p>'}),
                                    400: ('Portal', {'polish': ''}, {'polish': '<p>Tylko pełny</p><p>drugi</p>'})})
        s = self.store(route); env = {'GM_CACHE': str(self.w / 'priv')}
        out = self.h('gm', s.port, 'full', 'P2', 'desc', 'P2', 'full', 'steam:220', 'full', 'steam:400', 'desc', 'steam:400', 'full', 'Plain',
                     'stats', server=s, env=env)
        f = [x for x in out if x['op'] in ('full', 'desc')]
        self.assertEqual((f[0]['state'], f[0]['text']), (DESC_READY, 'O grze\n\nPierwszy akapit.\n\n– Jeden\n– Dwa'))
        self.assertEqual((f[1]['state'], f[1]['text']), (DESC_READY, 'Gra logiczna'))                 # the short one stays
        self.assertEqual((f[2]['state'], f[2]['text']), (DESC_READY, 'Long story'))                   # English with the short one
        self.assertEqual((f[3]['text'], f[4]['text']), ('Tylko pełny\n\ndrugi', 'Tylko pełny drugi'))  # short made from the full
        self.assertEqual((f[5]['state'], f[5]['text']), (DESC_MISSING, ''))
        self.assertEqual(out[-1]['requests'], 4)                                                     # one request per game (+ English)
        self.assertEqual((self.w / 'priv/descriptions-full.bin').read_bytes()[:4], b'GMDF')
        s = self.store(StoreRoute())                                                                 # from the disk, no request
        out = self.h('gm', s.port, 'full', 'P2', 'full', 'steam:400', 'stats', server=s, env=env)
        self.assertEqual([x['text'] for x in out if x['op'] == 'full'], ['O grze\n\nPierwszy akapit.\n\n– Jeden\n– Dwa', 'Tylko pełny\n\ndrugi'])
        self.assertEqual((out[-1]['requests'], out[-1]['full_entries']), (0, 4))           # P2, 220, 400, Plain (none)
        for line in self.stderr.splitlines():
            self.assertNotIn('akapit', line); self.assertNotIn('620', line)

    def test_old_cache_without_full_text_fetches_once(self):
        self.game(self.games, 'P2', '620')
        route = StoreRoute(details={620: ('Portal 2', {'polish': 'Gra'}, {'polish': '<p>Pełny</p>'})})
        env = {'GM_CACHE': str(self.w / 'priv')}
        s = self.store(route); self.h('gm', s.port, 'desc', 'P2', server=s, env=env)
        (self.w / 'priv/descriptions-full.bin').unlink()                                              # a cache of the previous version
        s = self.store(route)
        out = self.h('gm', s.port, 'desc', 'P2', 'full', 'P2', 'stats', server=s, env=env)
        d, f = [x for x in out if x['op'] in ('desc', 'full')]
        self.assertEqual((d['state'], d['text'], f['text']), (DESC_READY, 'Gra', 'Pełny'))            # the short one from the disk
        self.assertEqual(out[-1]['requests'], 1)

    def test_provider_hook_states_retry_and_revision(self):
        env = {'GM_CACHE': str(self.w / 'priv')}
        out = self.h('gm', 0, 'full', 'epic:1', 'desc', 'epic:1', 'full', 'epic:2', 'full', 'epic:3', 'desc', 'epic:3', 'retry', 'epic:3', 'full', 'epic:3',
                     'full', 'epic:4', 'desc', 'epic:4', 'full', 'epic:5', 'stats', env=env)
        f = [x for x in out if x['op'] in ('full', 'desc')]
        self.assertEqual((f[0]['state'], f[0]['text'], f[1]['text']), (DESC_READY, 'Pełny opis 1\n\n– punkt', 'Krótki 1'))
        self.assertGreater(f[0]['revision'], 0)
        self.assertEqual(f[2]['state'], DESC_MISSING)
        self.assertEqual((f[3]['state'], f[4]['state']), (DESC_ERROR, DESC_ERROR))                     # transient: error, not loading
        self.assertEqual((f[5]['state'], f[5]['text']), (DESC_READY, 'Pełny opis 3\n\n– punkt'))     # "Spróbuj ponownie"
        self.assertEqual((f[6]['state'], f[6]['len']), (DESC_READY, 16383))
        self.assertTrue(f[7]['text'].startswith('Długi tekst opisu Długi') and f[7]['text'].endswith(ELLIPSIS))
        self.assertLessEqual(len(f[7]['text'].encode()), 1023)
        self.assertEqual(f[8]['text'], 'Tylko krótki')                                                  # the tab shows the short one
        self.assertEqual(out[-1]['hook'], 6)                                                            # 1, 2, 3 twice, 4, 5
        self.assertIn(14, [d['result'] for d in self.diags if d['diag'] == self.diag('DIAG_GAME_META')])
        # The same revision: nothing copied; a stale one: copied again.
        out = self.h('gm', 0, 'full', 'epic:1', env=env)
        rev = out[-1]['revision']
        out = self.h('gm', 0, 'full', 'epic:1', rev, 'full', 'epic:1', rev + 1000, env=env)
        f = [x for x in out if x['op'] == 'full']
        self.assertEqual((f[0]['state'], f[0]['revision'], f[0]['text']), (DESC_READY, rev, '(nie ruszono)'))
        self.assertEqual(f[1]['text'], 'Pełny opis 1\n\n– punkt')

    def test_full_cache_limits_entries_and_bytes(self):
        env = {'GM_CACHE': str(self.w / 'priv')}
        ops = ['limit', 512, 'gm', 0] + [x for n in range(70) for x in ('full', 'epic:%d' % (10 * n + 1))] + ['stats']
        out = self.h(*ops, env=env)
        self.assertEqual((out[-1]['full_entries'], out[-1]['full_limit']), (64, 2 * MIB))
        ops = ['limit', 64, 'gm', 0] + [x for n in range(20) for x in ('full', 'epic:%d' % (10 * n + 4))] + ['stats']
        out = self.h(*ops, env=env)
        st = out[-1]
        self.assertEqual(st['full_limit'], 256 * 1024)
        self.assertLessEqual(st['full_bytes'], 256 * 1024); self.assertEqual(st['full_entries'], 16)    # 16 KiB texts: 16 fit
        self.assertTrue(all(x['state'] == DESC_READY for x in out if x['op'] == 'full'))
        data = (self.w / 'priv/descriptions-full.bin').read_bytes()
        self.assertLessEqual(len(data), 16 + 64 * 21 + 256 * 1024)
        # A damaged file is dropped (diagnostic 12), never trusted.
        p = self.w / 'priv/descriptions-full.bin'; b = bytearray(p.read_bytes()); b[40] ^= 0xff; p.write_bytes(bytes(b))
        out = self.h('gm', 0, 'stats', env=env)
        self.assertEqual(out[-1]['full_entries'], 0)
        self.assertIn(12, [d['result'] for d in self.diags if d['diag'] == self.diag('DIAG_GAME_META')])

    def test_manual_search_pick_unmatch_rename(self):
        self.game(self.games, 'Wiedzmin3')
        route = StoreRoute(searches={'Wiedźmin 3': [(292030, 'The Witcher® 3: Wild Hunt'), (499450, 'The Witcher 3: Hearts of Stone')]})
        s = self.store(route)
        out = self.h('gm', s.port, 'search', 'Wiedzmin3', 'Wiedźmin 3', 'pick', 'Wiedzmin3', 0, 'list', 'gunmatch', 'Wiedzmin3', 'list',
                     'grename', 'Wiedzmin3', 'W3', 'list', server=s)
        r = [x for x in out if x['op'] == 'search'][0]
        self.assertEqual((r['state'], [x['appid'] for x in r['results']]), (2, [292030, 499450]))
        lists = [x for x in out if x['op'] == 'list']
        g = {x['folder']: x for x in lists[0]['games']}['Wiedzmin3']
        self.assertEqual((g['appid'], g['match'], g['name']), (292030, MANUAL, 'The Witcher® 3: Wild Hunt'))
        g = {x['folder']: x for x in lists[1]['games']}['Wiedzmin3']
        self.assertEqual((g['appid'], g['no_match'], g['name']), (0, 1, 'Wiedzmin3'))
        g = {x['folder']: x for x in lists[2]['games']}['Wiedzmin3']
        self.assertEqual(g['name'], 'W3')
        self.assertEqual(lists[1]['covers'], 2)                                                     # pick and unmatch
        self.assertEqual([x['state'] for x in out if x['op'] in ('pick', 'gunmatch', 'grename')], [2, 2, 2])


    def test_ui_pick_saves_although_the_results_close_at_once(self):
        """1.4.3 on the console: Zarządzaj -> "Znajdź dane gry" found the game, but every pick failed (game.meta 11, error 35).
        The UI sends META_PICK and, leaving the results, META_CLOSE in the same frame; the worker read the chosen row only
        when it ran the job - after game_meta_search_clear - so it never called local_library_set_match and reported the
        stale EAGAIN of the search's non-blocking sockets. A game in /data and one on USB, each picked the UI's way."""
        self.game(self.local, 'DataGame'); self.game(self.games, 'UsbGame')
        route = StoreRoute(searches={'Data Game': [(70, 'Half-Life'), (220, 'Half-Life 2')], 'Usb Game': [(400, 'Portal'), (620, 'Portal 2')]})
        s = self.store(route)
        out = self.h('gm', s.port, 'search', 'DataGame', 'Data Game', 'uipick', 'DataGame', 1, 'lockfree', self.w / 'priv', 'local-meta.lock',
                     'search', 'UsbGame', 'Usb Game', 'uipick', 'UsbGame', 1, 'lockfree', self.w / 'priv', 'local-meta.lock', 'list', server=s)
        self.assertEqual([(x['rc'], x['state']) for x in out if x['op'] == 'uipick'], [(0, 2), (0, 2)])   # GAME_META_JOB_DONE
        self.assertEqual([x['ok'] for x in out if x['op'] == 'lockfree'], [1, 1])                         # no store left holding it
        g = self.listed(out)
        self.assertEqual((g['DataGame']['appid'], g['DataGame']['match'], g['DataGame']['name'], g['DataGame']['root']), (220, MANUAL, 'Half-Life 2', 0))
        self.assertEqual((g['UsbGame']['appid'], g['UsbGame']['match'], g['UsbGame']['name']), (620, MANUAL, 'Portal 2'))
        meta, scan = self.diag('DIAG_GAME_META'), self.diag('DIAG_LOCAL_SCAN')
        self.assertNotIn(11, [d['result'] for d in self.diags if d['diag'] == meta])
        self.assertEqual([d for d in self.diags if d['diag'] == scan and d['result'] == 16], [])
        self.assertEqual([d['error'] for d in self.diags if d['diag'] == meta and d['result'] == 10], [1, 1])   # JOB_PICK done twice
        g = self.listed(self.h('list'))                                                                         # local-meta.bin read back
        self.assertEqual((g['DataGame']['appid'], g['UsbGame']['appid'], g['UsbGame']['name']), (220, 620, 'Portal 2'))
        # A result list cleared before the pick is asked for still refuses it (EINVAL at once, no job).
        out = self.h('gm', 0, 'uipick', 'DataGame', 0)
        self.assertEqual(out[-1]['rc'], -1)


if __name__ == '__main__':
    unittest.main()
