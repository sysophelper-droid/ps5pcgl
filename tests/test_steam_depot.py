"""Depot protocol (task 41): appinfo parsing, depot selection, CM requests at the
CM boundary (depot key 5438/5439, request code, CDN servers, ownership ticket 857/858,
package depotids ownership), CM reply mapping and logon cell_id.

Request bodies are asserted byte for byte against the field numbers documented in
docs/research/STEAM_DEPOT_PROTOCOL.md (SteamDatabase/Protobufs 6c35e1ad)."""
import ctypes as C
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from tests.test_steam_catalog import v, b, var, Slice, Stats

ROOT = Path(__file__).resolve().parent.parent
TLS = ['-I', str(ROOT / '.toolchain/mbedtls-3.6.7/include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"']
TLS_LIB = str(ROOT / '.toolchain/tls/host/libmbedtls.a')
CC = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror']
PROTOCOL, TIMEOUT, NOT_FOUND, CANCELLED, LIMIT = -6, -5, -8, -2, -7
DEPOT_STAGE, DEPOT_FAILED = -1, -1  # enum positions read from the compiled fake in setUpClass
CODE = 'ContentServerDirectory.GetManifestRequestCode#1'
SERVERS = 'ContentServerDirectory.GetServersForSteamPipe#1'

APPINFO = r'''"appinfo"
{
	"appid"		"4000"
	"common"
	{
		"name"		"Przykładowa   Gra™"
		"type"		"Game"
	}
	"config"
	{
		"installdir"		" Example Game: Edition?. "
		"launch"
		{
			"0"
			{
				"executable"		"bin\\win64\\game.exe"
				"arguments"		"-windowed -lang=pl"
				"workingdir"		"bin\\win64"
				"type"		"default"
				"config"
				{
					"oslist"		"windows"
					"osarch"		"64"
				}
			}
			"1"
			{
				"executable"		"bin/game_x86.exe"
				"description"		"Wersja 32-bit"
				"type"		"option1"
				"config" { "oslist" "windows" "osarch" "32" "BetaKey" "legacy" }
			}
			"2" { "executable" "Game.app" "config" { "oslist" "macos" } }
			"3" { "arguments" "no executable" }
		}
	}
	"depots"
	{
		"4001" { "name" "base" "config" { "oslist" "windows" "osarch" "64" } "manifests" { "public" { "gid" "1111" "size" "1000" "download" "500" } } }
		"4002" { "config" { "oslist" "windows" "osarch" "32" } "manifests" { "public" { "gid" "2222" "size" "900" } } }
		"4003" { "config" { "oslist" "macos" } "manifests" { "public" { "gid" "3333" } } }
		"4004" { "config" { "oslist" "windows" "language" "Polish" } "manifests" { "public" { "gid" "4444" } } }
		"4005" { "config" { "language" "english" } "manifests" { "public" "5555" } }
		"4006" { "config" { "lowviolence" "1" } "manifests" { "public" { "gid" "6666" } } }
		"4007" { "dlcappid" "4100" "manifests" { "public" { "gid" "7777" } } }
		"4008" { "dlcappid" "4200" "config" { "optionaldlc" "4200" } "manifests" { "public" { "gid" "8888" } } }
		"4009" { "manifests" { } }
		"4010" { "depotfromapp" "4500" }
		"228983" { "name" "VC 2010 Redist" "config" { "oslist" "windows" } "depotfromapp" "228980" "sharedinstall" "1" }
		"branches" { "public" { "buildid" "123456" "timeupdated" "1700000000" } "beta" { "buildid" "2" "pwdrequired" "1" } }
		"baselanguages" "english"
	}
	"ufs"
	{
		"quota"		"100000000"
		"maxnumfiles"		"100"
		"savefiles"
		{
			"0" { "root" "WinMyDocuments" "path" "My Games/Example/{64BitSteamID}" "pattern" "*.sav" "recursive" "1" "platforms" { "1" "Windows" } }
			"1" { "root" "MacHome" "path" "Library" "pattern" "*" "platforms" { "1" "MacOS" } }
			"2" { "root" "gameinstall" "path" "saves" "pattern" "*.dat" }
		}
		"rootoverrides" { "0" { "root" "WinMyDocuments" "os" "MacOS" "oscompare" "=" "useinstead" "MacAppSupport" } }
	}
}
'''.encode() + b'\0\0'


def kv(pkg, apps=(), depots=()):
    def items(name, ids): return b'\0' + name + b'\0' + b''.join(b'\x02' + str(i).encode() + b'\0' + struct.pack('<I', x) for i, x in enumerate(ids)) + b'\x08'
    return struct.pack('<I', 1) + b'\0' + str(pkg).encode() + b'\0' + items(b'appids', apps) + items(b'depotids', depots) + b'\x08\x08'


def f32(f, value): return var(f * 8 + 5) + struct.pack('<f', value)


def server(kind='CDN', host='cache1-fra.steamcontent.com', vhost=None, https='mandatory', load=50.0, cell=4, china=0, proxy=0, allowed=()):
    out = b(1, kind) + v(2, 1) + v(3, cell) + v(4, 10) + f32(5, load) + v(6, 1) + b(8, host)
    if vhost is not None: out += b(9, vhost)
    if china: out += v(7, 1)
    if proxy: out += v(10, 1)
    if https is not None: out += b(12, https)
    out += b''.join(v(13, a) for a in allowed)
    return b(1, out)


class Node(C.Structure): _fields_ = [('depth', C.c_uint), ('path', C.POINTER(C.c_char_p)), ('key', C.c_char_p), ('value', C.c_char_p), ('truncated', C.c_int)]


VISIT = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_int, C.POINTER(Node))
OWNED = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint32)


class SteamDepotTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); d = Path(cls.tmp.name)
        out = d / 'depot.dylib'
        subprocess.run([*CC, '-dynamiclib', '-I', str(ROOT / 'src'), *[str(ROOT / p) for p in ['tests/steam_depot_fake.c', 'src/steam_depot.c', 'src/steam_catalog.c', 'src/steam_family.c', 'src/steam_vdf.c', 'src/steam_wire.c', 'src/steam_artwork.c', 'src/memory_budget.c']], '-o', str(out)], check=True)
        l = cls.lib = C.CDLL(str(out))
        global DEPOT_STAGE, DEPOT_FAILED
        DEPOT_STAGE, DEPOT_FAILED = l.test_diag_id(0), l.test_diag_id(1)
        l.test_session.restype = C.c_void_p
        l.test_enqueue.argtypes = [C.c_uint, C.c_char_p, C.c_size_t, C.c_char_p, C.c_char_p, C.c_size_t, C.c_int, C.c_int, C.c_int]
        l.test_licenses.argtypes = [C.POINTER(C.c_uint32), C.POINTER(C.c_uint64), C.c_size_t]
        l.test_info_size.restype = C.c_size_t; l.test_server_size.restype = C.c_size_t; l.test_owned_count.restype = C.c_size_t
        l.test_info_json.argtypes = [C.c_void_p, C.c_char_p, C.c_size_t]; l.test_servers_json.argtypes = [C.c_void_p, C.c_uint, C.c_char_p, C.c_size_t]
        l.test_advance.argtypes = [C.c_uint64]; l.test_cell.argtypes = [C.c_uint32]; l.test_cancel.argtypes = [C.c_void_p]; l.test_session_steamid.argtypes = [C.c_uint64]
        l.memory_stats.argtypes = [C.POINTER(Stats)]; l.memory_free.argtypes = [C.c_void_p]
        l.steam_appinfo_parse.argtypes = [C.c_char_p, C.c_size_t, C.c_uint32, C.c_void_p]
        l.steam_appinfo_branch.argtypes = [*l.steam_appinfo_parse.argtypes, C.c_char_p, C.c_void_p]
        l.steam_depot_select.argtypes = [C.c_void_p, C.c_char_p, OWNED, C.c_void_p, C.POINTER(C.c_uint32), C.c_uint]
        l.steam_native_app_info.argtypes = [C.c_void_p, C.c_uint32, C.c_void_p, C.POINTER(C.c_int)]
        l.steam_native_app_info_text.argtypes = [C.c_void_p, C.c_uint32, C.POINTER(C.c_void_p), C.POINTER(C.c_size_t)]
        l.steam_native_app_info_ex.argtypes = [C.c_void_p, C.c_uint32, C.c_void_p, C.POINTER(C.c_int), C.c_int]
        l.steam_native_app_branch.argtypes = [*l.steam_native_app_info_ex.argtypes, C.c_char_p, C.c_void_p]
        l.steam_native_depot_owner.argtypes = [C.c_void_p, C.c_uint32, C.c_void_p, C.c_char_p]
        l.steam_native_app_info_text_ex.argtypes = [C.c_void_p, C.c_uint32, C.POINTER(C.c_void_p), C.POINTER(C.c_size_t), C.c_int]
        l.steam_native_owns_depot.argtypes = [C.c_void_p, C.c_uint32]
        l.steam_native_owns_app.argtypes = [C.c_void_p, C.c_uint32]
        l.steam_native_depot_key.argtypes = [C.c_void_p, C.c_uint32, C.c_uint32, C.c_char_p, C.POINTER(C.c_int)]
        l.steam_native_manifest_code.argtypes = [C.c_void_p, C.c_uint32, C.c_uint32, C.c_uint64, C.c_char_p, C.POINTER(C.c_uint64), C.POINTER(C.c_int)]
        l.steam_native_cdn_servers.argtypes = [C.c_void_p, C.c_void_p, C.c_uint, C.POINTER(C.c_uint)]
        l.steam_native_ownership_ticket.argtypes = [C.c_void_p, C.c_uint32, C.POINTER(C.c_void_p), C.POINTER(C.c_size_t), C.POINTER(C.c_int)]
        l.steam_vdf_walk.argtypes = [Slice, C.c_size_t, VISIT, C.c_void_p]
        l.steam_kv_package_ids.argtypes = [Slice, C.c_uint32, C.POINTER(C.c_uint32), C.c_size_t, C.POINTER(C.c_size_t), C.POINTER(C.c_uint32), C.c_size_t, C.POINTER(C.c_size_t)]
        l.steam_kv_package.argtypes = [Slice, C.c_uint32, C.POINTER(C.c_uint32), C.c_size_t, C.POINTER(C.c_size_t)]

    @classmethod
    def tearDownClass(cls): cls.lib.test_reset(); cls.tmp.cleanup()

    def setUp(self): self.lib.test_reset(); self.s = self.lib.test_session()

    def tearDown(self):
        self.lib.test_reset(); st = Stats(); self.lib.memory_stats(C.byref(st)); self.assertEqual(st.current, 0)

    # ---- helpers ----
    def enqueue(self, kind, request, reply, result=1, rc=0, method=None, mutation=0):
        self.lib.test_enqueue(kind, request, len(request), method.encode() if method else None, reply, len(reply), result, rc, mutation)

    def info(self, text=APPINFO, appid=4000):
        buf = C.create_string_buffer(self.lib.test_info_size()); rc = self.lib.steam_appinfo_parse(text, len(text), appid, buf)
        out = C.create_string_buffer(1 << 20); self.lib.test_info_json(buf, out, len(out)); return rc, json.loads(out.value), buf

    def select(self, buf, language=None, owned=(), use_callback=True, capacity=64):
        out = (C.c_uint32 * 64)(); cb = OWNED(lambda ctx, appid: int(appid in owned)) if use_callback else OWNED()
        n = self.lib.steam_depot_select(buf, language.encode() if language else None, cb, None, out, capacity); return n if n < 0 else list(out[:n])

    def diags(self):
        return [(self.lib.test_diag(i, 0), self.lib.test_diag(i, 1), self.lib.test_diag(i, 2)) for i in range(min(64, self.lib.test_diag_count()))]

    # ---- appinfo ----
    def test_appinfo_install_subset_is_parsed_exactly(self):
        rc, info, _ = self.info(); self.assertEqual(rc, 0)
        self.assertEqual((info['appid'], info['name'], info['installdir'], info['build'], info['truncated']), (4000, 'Przykładowa Gra™', 'Example Game_ Edition_', 123456, 0))
        depots = {d['id']: d for d in info['depots']}
        self.assertEqual(list(depots), [4001, 4002, 4003, 4004, 4005, 4006, 4007, 4008, 4009, 4010, 228983])
        self.assertEqual({k: depots[4001][k] for k in ('gid', 'size', 'download', 'win', 'other', 'arch')}, {'gid': 1111, 'size': 1000, 'download': 500, 'win': 1, 'other': 0, 'arch': 64})
        self.assertEqual((depots[4002]['arch'], depots[4003]['win'], depots[4003]['other'], depots[4004]['language'], depots[4005]['gid']), (32, 0, 1, 'polish', 5555))
        self.assertEqual((depots[4006]['lowviolence'], depots[4007]['dlc'], depots[4008]['optional'], depots[4009]['gid'], depots[4010]['from']), (1, 4100, 1, 0, 4500))
        self.assertEqual((depots[228983]['shared'], depots[228983]['from']), (1, 228980))
        l = info['launch']; self.assertEqual(len(l), 3)
        self.assertEqual((l[0]['exe'], l[0]['args'], l[0]['dir'], l[0]['default'], l[0]['win'], l[0]['arch']), ('bin\\win64\\game.exe', '-windowed -lang=pl', 'bin\\win64', 1, 1, 64))
        self.assertEqual((l[1]['exe'], l[1]['default'], l[1]['beta'], l[1]['arch'], l[1]['desc']), ('bin/game_x86.exe', 0, 'legacy', 32, 'Wersja 32-bit'))
        self.assertEqual((l[2]['exe'], l[2]['win'], l[2]['other'], l[2]['default']), ('Game.app', 0, 1, 1))
        self.assertEqual((info['has_cloud'], info['quota'], info['maxfiles']), (1, 100000000, 100))
        self.assertEqual([(c['root'], c['path'], c['pattern'], c['recursive'], c['win'], c['other']) for c in info['cloud']],
                         [('WinMyDocuments', 'My Games/Example/{64BitSteamID}', '*.sav', 1, 1, 0), ('MacHome', 'Library', '*', 0, 0, 1), ('gameinstall', 'saves', '*.dat', 0, 0, 0)])

    def test_branches_filter_passwords_limits_and_same_public_result(self):
        class Row(C.Structure):
            _fields_ = [('name', C.c_char * 65), ('desc', C.c_char * 257), ('updated', C.c_uint32), ('build', C.c_uint32)]
        class Listing(C.Structure):
            _fields_ = [('count', C.c_uint), ('rows', Row * 40)]
        text = (b'"appinfo" { "depots" { "4001" { "manifests" { "legacy" { "gid" "99" "download" "4" "size" "9" } "public" "123" } } '
                b'"4002" { "manifests" { "public" "321" } } "4003" { "manifests" { "legacy" "345" } } '
                b'"branches" { "locked" { "buildid" "1" "pwdrequired" "1" } "legacy" { "timeupdated" "1700000000" '
                b'"description" "Older   game" "pwdrequired" "0" "buildid" "45" } "public" { "buildid" "88" } '
                b'"../escape" {} "bad..name" {} "unknown" { "pwdrequired" "yes" } } } }')
        listing = Listing()
        rc, public, old = self.info(text)
        buf = C.create_string_buffer(len(old))
        def parse(name, data=text):
            return self.lib.steam_appinfo_branch(data, len(data), 4000, buf, name, C.byref(listing))
        self.assertEqual((rc, parse(b'public'), buf.raw), (0, 0, old.raw))
        self.assertEqual([x.name for x in listing.rows[:listing.count]], [b'public', b'legacy'])
        row = listing.rows[1]
        self.assertEqual((row.desc, row.updated, row.build), (b'Older game', 1700000000, 45))
        self.assertEqual(parse(b'legacy'), 0)
        out = C.create_string_buffer(8192)
        self.lib.test_info_json(buf, out, len(out))
        info = json.loads(out.value)
        self.assertEqual((info['build'], [d['gid'] for d in info['depots']]), (45, [99, 0, 345]))
        self.assertEqual((info['depots'][0]['download'], info['depots'][0]['size']), (4, 9))
        self.assertEqual(self.select(buf), [0, 2])
        ref = text.replace(b'"4002" {', b'"4002" { "depotfromapp" "900" ')
        self.assertEqual(parse(b'legacy', ref), 0)
        self.assertEqual(self.select(buf), [0, 2])  # own public manifest, no inheritance
        self.assertEqual(parse(b'legacy', ref.replace(b'"manifests" { "public" "321" }', b'')), 0)
        self.assertEqual(self.select(buf), [0, 1, 2])  # pure reference, resolved by the worker
        for name in (b'locked', b'missing', b'unknown'):
            self.assertEqual(parse(name), -24)
        for name in (b'../a', b'.', b'a..b', b'x' * 65):
            self.assertEqual(parse(name), PROTOCOL)
        locked = text.replace(b'"manifests"', b'"encryptedmanifests" { "legacy" {} } "manifests"', 1)
        self.assertEqual(parse(b'legacy', locked), -24)
        self.assertEqual((parse(b'public', locked), listing.count), (0, 1))
        linux = locked.replace(b'"4001" {', b'"4001" { "config" { "oslist" "linux" } ')
        self.assertEqual((parse(b'legacy', linux), listing.count, self.select(buf)), (0, 2, [2]))
        self.assertEqual(parse(b'legacy', text.replace(b'"size" "9"', b'"size" "18446744073709551615"')), PROTOCOL)
        extra = b' '.join(b'"%d" {}' % i for i in range(64))
        self.assertEqual(parse(b'legacy', text.replace(b'"4001"', extra + b' "4001"')), PROTOCOL)
        many = b' '.join(b'"test%d" {}' % i for i in range(90))
        self.assertEqual(parse(b'test89', text.replace(b'"locked"', many + b' "locked"')), 0)
        self.assertEqual(listing.count, 40)

    def test_appinfo_ufs_without_quota_or_locations_is_no_cloud(self):
        # Wave 4: "ufs" { "quota" "0" "maxnumfiles" "0" } (Cloud off) showed "not supported" instead of "no Cloud".
        for body in [b'"ufs" { "quota" "0" "maxnumfiles" "0" }', b'"ufs" { "hidecloudui" "1" }']:
            rc, info, _ = self.info(b'"appinfo" { "appid" "4000" ' + body + b' }')
            self.assertEqual((rc, info['has_cloud']), (0, 0), body)
        rc, info, _ = self.info(b'"appinfo" { "appid" "4000" "ufs" { "quota" "0" "maxnumfiles" "5" } }')
        self.assertEqual((rc, info['has_cloud']), (0, 1))

    def test_appinfo_rejects_malformed_or_foreign_documents(self):
        for label, text in {
            'wrong appid': APPINFO.replace(b'"4000"', b'"4001x"', 1), 'other app': APPINFO.replace(b'"appid"\t\t"4000"', b'"appid" "9"'),
            'unbalanced': APPINFO[:-4], 'root name': APPINFO.replace(b'"appinfo"', b'"package"', 1), 'two roots': APPINFO[:-2] + b'"appinfo" { }',
            'duplicate depot': APPINFO.replace(b'"4002" {', b'"4001" {'), 'embedded NUL': APPINFO.replace(b'Game', b'Ga\0me', 1), 'empty': b'',
            'top-level value': b'"appid" "4000"',
        }.items():
            with self.subTest(label):
                rc, info, _ = self.info(text); self.assertEqual(rc, PROTOCOL); self.assertEqual((info['appid'], info['depots']), (0, []))

    def test_appinfo_limits_mark_truncation_instead_of_guessing(self):
        many = b''.join(b'"%d" { "manifests" { "public" { "gid" "1" } } }' % (5000 + i) for i in range(70))
        rc, info, _ = self.info(b'"appinfo" { "depots" { ' + many + b' } }'); self.assertEqual((rc, len(info['depots']), info['truncated']), (0, 64, 1))
        rc, info, _ = self.info(b'"appinfo" { "depots" { "1" { "dlcappid" "x1" } "2" { } } }'); self.assertEqual(([d['id'] for d in info['depots']], info['truncated']), ([2], 1))
        long_args = b'"appinfo" { "config" { "launch" { "0" { "executable" "a.exe" "arguments" "' + b'x' * 600 + b'" } "1" { "executable" "b.exe" } } } }'
        rc, info, _ = self.info(long_args); self.assertEqual(([l['exe'] for l in info['launch']], info['truncated']), (['b.exe'], 1))
        rc, info, _ = self.info(b'"appinfo" { "depots" { "1" { "config" { "language" "' + b'q' * 40 + b'" } "manifests" { "public" { "gid" "5" } } } } }')
        self.assertEqual(info['depots'][0]['language'], '?')  # never silently "all languages"
        rc, info, _ = self.info(b'"appinfo" { "common" { "name" "' + 'ż'.encode() * 200 + b'" } "config" { "installdir" ".." } }')
        self.assertEqual((rc, len(info['name'].encode()) <= 256, info['installdir']), (0, True, ''))

    def test_depot_selection_rules(self):
        _, info, buf = self.info()
        ids = lambda picks: [info['depots'][i]['id'] for i in picks]
        # 228983 "VC 2010 Redist" (shared, app 228980): installed with the game since 1.0.9 (docs/VC_REDIST.md).
        self.assertEqual(ids(self.select(buf, 'english', {4100})), [4001, 4005, 4007, 4010, 228983])
        self.assertEqual(ids(self.select(buf, 'polish', {4100})), [4001, 4004, 4007, 4010, 228983])
        self.assertEqual(ids(self.select(buf, 'german', {4100})), [4001, 4005, 4007, 4010, 228983])  # fallback english
        self.assertEqual(ids(self.select(buf, None, (), use_callback=False)), [4001, 4005, 4010, 228983])  # base only
        self.assertEqual(ids(self.select(buf, 'english', {4200})), [4001, 4005, 4010, 228983])  # optional DLC never auto
        self.assertEqual(self.select(buf, 'english', {4100}, capacity=3), -1)
        _, _, only32 = self.info(APPINFO.replace(b'"osarch" "64" } "manifests" { "public" { "gid" "1111"', b'"osarch" "32" } "manifests" { "public" { "gid" "1111"'))
        self.assertEqual(ids(self.select(only32, 'english')), [4001, 4002, 4005, 4010, 228983])  # 32-bit fallback when no 64-bit depot
        # Other shared redistributables (DirectX 228990, unnamed) and an oversized VC depot stay out; an unnamed 228988 (Horizon Zero Dawn: VC 2019/2022) is in.
        _, info4, hzd = self.info(APPINFO.replace(b'"228983" { "name" "VC 2010 Redist"', b'"228988" {'))
        self.assertIn(228988, [info4['depots'][i]['id'] for i in self.select(hzd, 'english')])
        _, info2, dx = self.info(APPINFO.replace(b'"228983" { "name" "VC 2010 Redist"', b'"228990" { "name" "DirectX Jun 2010 Redist"'))
        self.assertNotIn(228990, [info2['depots'][i]['id'] for i in self.select(dx, 'english')])
        _, info3, big = self.info(APPINFO.replace(b'"name" "VC 2010 Redist" "config" { "oslist" "windows" }', b'"name" "VC 2010 Redist" "config" { "oslist" "windows" } "manifests" { "public" { "gid" "9" "size" "999999999" } }'))
        self.assertNotIn(228983, [info3['depots'][i]['id'] for i in self.select(big, 'english')])

    def test_depot_level_optional_is_never_selected_as_base_content(self):
        """Console (Trine 2, appid 35720, public appinfo structure): depot 35724 has depot-level
        "optional" "1" (no dlcappid, no oslist). It was taken as base content, Steam refused its key
        (EResult 15) and the whole install failed with "Steam odmówił dostępu"."""
        text = (b'"appinfo" { "appid" "35720" "depots" {'
                b' "228990" { "config" { "oslist" "windows" } "depotfromapp" "228980" "sharedinstall" "1" }'
                b' "35723" { "optional" "1" "systemdefined" "1" "manifests" { "public" { "gid" "11" "size" "326400228" } } "dlcappid" "35723" }'
                b' "35724" { "optional" "1" "systemdefined" "1" "manifests" { "public" { "gid" "12" "size" "262795" } } }'
                b' "35722" { "config" { "oslist" "macos" } "systemdefined" "1" "manifests" { "public" { "gid" "13" } } }'
                b' "35721" { "config" { "oslist" "windows" } "systemdefined" "1" "manifests" { "public" { "gid" "14" "size" "4833883973" } } }'
                b' "35725" { "config" { "oslist" "windows" } "manifests" { "public" { "gid" "15" "size" "40" } } "dlcappid" "35725" }'
                b' "35726" { "config" { "oslist" "macos" } "manifests" { "public" { "gid" "16" } } }'
                b' "35727" { "config" { "oslist" "linux" } "systemdefined" "1" "manifests" { "public" { "gid" "17" } } }'
                b' "35728" { "optional" "0" "manifests" { "public" { "gid" "18" } } }'
                b' "branches" { "public" { "buildid" "21050656" } } } }')
        rc, info, buf = self.info(text, 35720); self.assertEqual(rc, 0)
        depots = {d['id']: d for d in info['depots']}
        self.assertEqual((depots[35724]['optional'], depots[35723]['optional'], depots[35721]['optional'], depots[35728]['optional']), (1, 1, 0, 0))
        ids = lambda picks: [info['depots'][i]['id'] for i in picks]
        self.assertEqual(ids(self.select(buf, 'polish', {35725})), [35721, 35725, 35728])   # never 35724 (refused key) nor 35723
        self.assertEqual(ids(self.select(buf, 'english', {35723, 35725})), [35721, 35725, 35728])   # optional DLC never automatic
        # "optional" "0" at depot level does not clear config/optionaldlc.
        rc, info, _ = self.info(b'"appinfo" { "appid" "35720" "depots" { "1" { "config" { "optionaldlc" "1" } "optional" "0" } } }', 35720)
        self.assertEqual(info['depots'][0]['optional'], 1)

    def test_depots_of_another_realm_are_never_installed(self):
        """Item 23b (PEERS_2026-11-16, idea from Playden RealmIsGlobal): Magicraft's Steam China depot ("realm"
        "steamchina") is that region's build of the same files; installed with the global one it overwrote them."""
        realm = self.lib.steam_depot_global_realm; realm.argtypes = [C.c_char_p]
        for value, ok in [(None, 1), (b'', 1), (b' , ', 1), (b'steamglobal', 1), (b'SteamGlobal', 1), (b'steamchina, steamglobal', 1),
                          (b' steamglobal ,steamchina', 1), (b'steamchina', 0), (b'steamglobalx', 0), (b'steam global', 0), (b'xsteamglobal', 0)]:
            with self.subTest(value=value):
                self.assertEqual(realm(value), ok)
        text = (b'"appinfo" { "appid" "2103140" "depots" {'
                b' "2103141" { "config" { "oslist" "windows" } "manifests" { "public" { "gid" "11" } } }'
                b' "2103142" { "config" { "oslist" "windows" "realm" "steamchina" } "manifests" { "public" { "gid" "12" } } }'
                b' "2103143" { "config" { "oslist" "windows" "realm" "steamglobal" } "manifests" { "public" { "gid" "13" } } }'
                b' "2103144" { "config" { "realm" "steamchina,steamglobal" "language" "schinese" } "manifests" { "public" { "gid" "14" } } }'
                b' "2103145" { "config" { "realm" "steamchina" "language" "schinese" } "manifests" { "public" { "gid" "15" } } }'
                b' } }')
        rc, info, buf = self.info(text, 2103140); self.assertEqual(rc, 0)
        self.assertEqual([(d['id'], d['realm_other']) for d in info['depots']],
                         [(2103141, 0), (2103142, 1), (2103143, 0), (2103144, 0), (2103145, 1)])
        ids = lambda picks: [info['depots'][i]['id'] for i in picks]
        self.assertEqual(ids(self.select(buf, 'english')), [2103141, 2103143])
        self.assertEqual(ids(self.select(buf, 'schinese')), [2103141, 2103143, 2103144])
        # The appinfo.bin launch cache layout is unchanged (src/steam_appinfo.h _Static_assert: SteamDepotInfo is 80 bytes).

    # ---- VDF walker / package parser ----
    def test_vdf_walker_events_paths_and_truncation(self):
        seen = []
        def visit(ctx, event, node):
            n = node.contents; seen.append((event, n.depth, [n.path[i].decode() for i in range(n.depth)], n.key.decode(), n.value.decode() if n.value else None, n.truncated)); return 0
        text = b'"a" { "b" "' + b'x' * 100 + b'" "C" { "d" "1" } }\0'
        buf = C.create_string_buffer(text); cb = VISIT(visit)
        self.assertEqual(self.lib.steam_vdf_walk(Slice(C.cast(buf, C.c_void_p), len(text)), 64, cb, None), 0)
        self.assertEqual(seen, [(1, 0, [], 'a', None, 0), (0, 1, ['a'], 'b', 'x' * 63, 1), (1, 1, ['a'], 'C', None, 0), (0, 2, ['a', 'C'], 'd', '1', 0), (2, 1, ['a'], 'C', None, 0), (2, 0, [], 'a', None, 0)])
        stop = VISIT(lambda ctx, e, n: 7 if e == 0 else 0)
        self.assertEqual(self.lib.steam_vdf_walk(Slice(C.cast(buf, C.c_void_p), len(text)), 64, stop, None), 7)
        deep = b'"a" {' * 33 + b'}' * 33
        dbuf = C.create_string_buffer(deep); self.assertEqual(self.lib.steam_vdf_walk(Slice(C.cast(dbuf, C.c_void_p), len(deep)), 64, cb, None), -1)
        self.assertEqual(self.lib.steam_vdf_walk(Slice(C.cast(buf, C.c_void_p), len(text)), 63, cb, None), -1)

    def test_package_depotids_are_collected_and_validated(self):
        def parse(data, cap=8):
            buf = C.create_string_buffer(data); apps = (C.c_uint32 * cap)(); deps = (C.c_uint32 * cap)(); na = C.c_size_t(); nd = C.c_size_t()
            rc = self.lib.steam_kv_package_ids(Slice(C.cast(buf, C.c_void_p), len(data)), 10, apps, cap, C.byref(na), deps, cap, C.byref(nd))
            return rc, list(apps[:na.value]), list(deps[:nd.value])
        self.assertEqual(parse(kv(10, [4000], [4001, 4002])), (0, [4000], [4001, 4002]))
        self.assertEqual(parse(kv(10, [4000], [4001, 4002]), cap=1)[0], -1)
        self.assertEqual(parse(kv(10, [], [0]))[0], -1)
        self.assertEqual(parse(kv(11, [], [1]))[0], -1)
        bad = kv(10, [], [5]).replace(b'\x02' + b'0\0' + struct.pack('<I', 5), b'\x01' + b'0\0x\0'); self.assertEqual(parse(bad)[0], -1)
        # Legacy entry point keeps its old behaviour: depotids ignored, appids still exact.
        data = kv(10, [20, 30], [0]); buf = C.create_string_buffer(data); ids = (C.c_uint32 * 4)(); n = C.c_size_t()
        self.assertEqual(self.lib.steam_kv_package(Slice(C.cast(buf, C.c_void_p), len(data)), 10, ids, 4, C.byref(n)), 0); self.assertEqual(list(ids[:n.value]), [20, 30])

    # ---- authenticated requests ----
    def app_info_calls(self, text=APPINFO, change=77):
        self.enqueue(8905, v(2, 4000), b(3, v(1, 4000) + v(2, 555)))
        self.enqueue(8903, b(2, v(1, 4000) + v(2, 555)), b(1, v(1, 4000) + v(2, change) + b(5, text)))

    def test_explicit_public_uses_the_same_pics_requests_and_response(self):
        old = C.create_string_buffer(self.lib.test_info_size())
        explicit = C.create_string_buffer(len(old))
        self.app_info_calls()
        self.assertEqual(self.lib.steam_native_app_info(self.s, 4000, old, None), 0)
        self.app_info_calls()
        self.assertEqual(self.lib.steam_native_app_branch(self.s, 4000, explicit, None, 0, b'public', None), 0)
        self.assertEqual(self.lib.test_remaining(), 0)
        self.assertEqual(explicit.raw, old.raw)

    def test_shared_manifests_use_one_pics_answer_and_keep_their_source(self):
        text = (b'"appinfo" { "depots" { "4001" { "manifests" { "legacy" "77" "public" "99" } } '
                b'"4002" { "manifests" { "public" { "gid" "123" "size" "15" "download" "9" } } } '
                b'"4003" { "manifests" { "public" "88" } "encryptedmanifests" { "legacy" {} } } } }')
        self.app_info_calls(text)
        buf = C.create_string_buffer(self.lib.test_info_size())
        self.assertEqual(self.lib.steam_native_depot_owner(self.s, 4000, buf, b'legacy'), 0)
        self.assertEqual(self.lib.test_remaining(), 0)
        out = C.create_string_buffer(8192)
        self.lib.test_info_json(buf, out, len(out))
        depots = json.loads(out.value)['depots']
        self.assertEqual([(d['gid'], d['public'], d['encrypted']) for d in depots], [(77, 0, 0), (123, 1, 0), (0, 0, 1)])
        self.assertEqual((depots[1]['size'], depots[1]['download']), (15, 9))

    def test_app_info_end_to_end(self):
        self.app_info_calls(); buf = C.create_string_buffer(self.lib.test_info_size()); er = C.c_int(-1)
        self.assertEqual(self.lib.steam_native_app_info(self.s, 4000, buf, C.byref(er)), 0); self.assertEqual(er.value, 1)
        out = C.create_string_buffer(1 << 20); self.lib.test_info_json(buf, out, len(out)); info = json.loads(out.value)
        self.assertEqual((info['change'], len(info['depots']), self.lib.test_remaining()), (77, 11, 0))
        self.assertIn((DEPOT_STAGE, 2, 11), self.diags())
        self.app_info_calls(); text = C.c_void_p(); size = C.c_size_t()
        self.assertEqual(self.lib.steam_native_app_info_text(self.s, 4000, C.byref(text), C.byref(size)), 0)
        self.assertEqual(C.string_at(text, size.value + 1), APPINFO + b'\0'); self.lib.memory_free(text)

    def test_app_info_of_one_play_asks_the_cm_once(self):
        # O2 (docs/research/PEERS_2026-12-12.md): the launch requests (reuse) of one "Graj" - install facts, languages, DLC -
        # share one PICS answer for 60 s of the same sign-in; plain calls (installs, update checks) always ask and never
        # replace it; another app, an expired copy or another account asks again.
        l = self.lib; self.app_info_calls(); buf = C.create_string_buffer(l.test_info_size()); er = C.c_int(-1)
        text = C.c_void_p(); size = C.c_size_t()
        self.assertEqual(l.steam_native_app_info_ex(self.s, 4000, buf, C.byref(er), 1), 0); self.assertEqual(l.test_remaining(), 0)
        self.assertEqual(l.steam_native_app_info_text_ex(self.s, 4000, C.byref(text), C.byref(size), 1), 0)
        self.assertEqual(C.string_at(text, size.value + 1), APPINFO + b'\0'); l.memory_free(text)
        self.assertEqual(l.steam_native_app_info_ex(self.s, 4000, buf, C.byref(er), 1), 0); self.assertEqual(er.value, 1)
        self.assertEqual(sum(1 for e in self.diags() if e[:2] == (DEPOT_STAGE, 1)), 3)
        self.assertIn((DEPOT_STAGE, 1, 1), self.diags())
        self.app_info_calls()                                                    # an update check: fresh, copy kept
        self.assertEqual(l.steam_native_app_info(self.s, 4000, buf, C.byref(er)), 0); self.assertEqual(l.test_remaining(), 0)
        self.assertEqual(l.steam_native_app_info_ex(self.s, 4000, buf, C.byref(er), 1), 0)
        l.test_advance(60000); self.app_info_calls()                             # expired: asked again
        self.assertEqual(l.steam_native_app_info_ex(self.s, 4000, buf, C.byref(er), 1), 0); self.assertEqual(l.test_remaining(), 0)
        self.app_info_calls(); l.test_session_steamid(76561198000000002)         # another account: never the old copy
        self.assertEqual(l.steam_native_app_info_ex(self.s, 4000, buf, C.byref(er), 1), 0); self.assertEqual(l.test_remaining(), 0)

    def test_app_info_refusals_unknown_and_transport(self):
        buf = C.create_string_buffer(self.lib.test_info_size()); er = C.c_int()
        for label, setup, rc, eresult, interrupts in [
            ('denied varint', lambda: self.enqueue(8905, v(2, 4000), v(4, 4000)), PROTOCOL, 15, 0),
            ('denied packed', lambda: self.enqueue(8905, v(2, 4000), b(4, var(4000))), PROTOCOL, 15, 0),
            ('missing token', lambda: (self.enqueue(8905, v(2, 4000), b(3, v(1, 4000) + v(2, 5))), self.enqueue(8903, b(2, v(1, 4000) + v(2, 5)), b(1, v(1, 4000) + v(3, 1)))), PROTOCOL, 15, 0),
            ('unknown', lambda: (self.enqueue(8905, v(2, 4000), b(3, v(1, 4000))), self.enqueue(8903, b(2, v(1, 4000)), v(2, 4000))), NOT_FOUND, 1, 0),
            ('unrequested', lambda: (self.enqueue(8905, v(2, 4000), b(3, v(1, 4000))), self.enqueue(8903, b(2, v(1, 4000)), b(1, v(1, 4001) + b(5, APPINFO)))), PROTOCOL, 0, 0),
            ('empty buffer', lambda: (self.enqueue(8905, v(2, 4000), b(3, v(1, 4000))), self.enqueue(8903, b(2, v(1, 4000)), b(1, v(1, 4000)))), PROTOCOL, 0, 0),
            ('token never answered', lambda: self.enqueue(8905, v(2, 4000), b''), PROTOCOL, 0, 0),
            ('timeout', lambda: self.enqueue(8905, v(2, 4000), b'', rc=TIMEOUT), TIMEOUT, 0, 1),
            ('malformed text', lambda: self.app_info_calls(APPINFO[:-5]), PROTOCOL, 1, 0),
        ]:
            with self.subTest(label):
                self.lib.test_reset(); setup(); er.value = -1
                self.assertEqual(self.lib.steam_native_app_info(self.s, 4000, buf, C.byref(er)), rc)
                self.assertEqual((er.value, self.lib.test_interrupts(), self.lib.test_remaining()), (eresult, interrupts, 0))
                self.assertIn(DEPOT_FAILED, [e for e, _, _ in self.diags()])

    def test_requests_require_authenticated_uncancelled_session(self):
        key = C.create_string_buffer(32); er = C.c_int()
        for state, logged in [(1, 0), (7, 0), (3, -1)]:
            self.lib.test_state(state, logged, 1)
            self.assertEqual(self.lib.steam_native_depot_key(self.s, 4000, 4001, key, C.byref(er)), PROTOCOL)
        self.lib.test_reset(); flag = C.c_int(1); self.lib.test_cancel(C.byref(flag))
        self.assertEqual(self.lib.steam_native_depot_key(self.s, 4000, 4001, key, C.byref(er)), CANCELLED)
        self.assertEqual(self.lib.test_remaining(), 0)

    def test_depot_key_success_wipes_reply_and_sends_heartbeat_when_due(self):
        secret = os.urandom(32); self.enqueue(5438, v(1, 4001) + v(2, 4000), v(1, 1) + v(2, 4001) + b(3, secret))
        self.lib.test_advance(31000); key = C.create_string_buffer(32); er = C.c_int()
        self.assertEqual(self.lib.steam_native_depot_key(self.s, 4000, 4001, key, C.byref(er)), 0)
        self.assertEqual((key.raw, er.value, self.lib.test_reply_wiped(0), self.lib.test_forgets(), self.lib.test_heartbeats()), (secret, 1, 1, 1, 1))
        self.assertIn((DEPOT_STAGE, 5, 0), self.diags())
        self.assertNotIn(secret.hex(), repr(self.diags()))

    def test_depot_key_refusals_never_leave_key_material(self):
        secret = os.urandom(32)
        for label, reply, rc, eresult in [
            ('access denied', v(1, 15) + v(2, 4001), PROTOCOL, 15), ('default eresult', v(2, 4001) + b(3, secret), PROTOCOL, 2),
            ('wrong depot', v(1, 1) + v(2, 9999) + b(3, secret), PROTOCOL, 1), ('short key', v(1, 1) + v(2, 4001) + b(3, secret[:31]), PROTOCOL, 1),
            ('malformed', v(1, 1) + v(1, 1) + b(3, secret), PROTOCOL, 0),
        ]:
            with self.subTest(label):
                self.lib.test_reset(); self.enqueue(5438, v(1, 4001) + v(2, 4000), reply); key = C.create_string_buffer(b'\xaa' * 32, 32); er = C.c_int(-1)
                self.assertEqual(self.lib.steam_native_depot_key(self.s, 4000, 4001, key, C.byref(er)), rc)
                self.assertEqual((key.raw, er.value, self.lib.test_reply_wiped(0)), (b'\0' * 32, eresult, 1))
                if eresult > 1: self.assertIn((DEPOT_FAILED, 5, eresult), self.diags())
        self.lib.test_reset(); self.enqueue(5438, v(1, 4001) + v(2, 4000), b'', rc=TIMEOUT); key = C.create_string_buffer(b'\xaa' * 32, 32)
        self.assertEqual(self.lib.steam_native_depot_key(self.s, 4000, 4001, key, None), TIMEOUT); self.assertEqual((key.raw, self.lib.test_interrupts()), (b'\0' * 32, 1))

    def test_manifest_request_code(self):
        code = C.c_uint64(); er = C.c_int(); gid = 1118032470228587934
        self.enqueue(151, v(1, 4000) + v(2, 4001) + v(3, gid), v(1, 987654321987), method=CODE)
        self.assertEqual(self.lib.steam_native_manifest_code(self.s, 4000, 4001, gid, None, C.byref(code), C.byref(er)), 0); self.assertEqual((code.value, er.value), (987654321987, 1))
        self.enqueue(151, v(1, 4000) + v(2, 4001) + v(3, gid), v(1, 5), method=CODE)
        self.assertEqual(self.lib.steam_native_manifest_code(self.s, 4000, 4001, gid, b'public', C.byref(code), C.byref(er)), 0)
        self.enqueue(151, v(1, 4000) + v(2, 4001) + v(3, gid) + b(4, 'beta_2'), v(1, 6), method=CODE)
        self.assertEqual(self.lib.steam_native_manifest_code(self.s, 4000, 4001, gid, b'beta_2', C.byref(code), C.byref(er)), 0); self.assertEqual(code.value, 6)
        self.assertEqual(self.lib.steam_native_manifest_code(self.s, 4000, 4001, gid, b'bad branch', C.byref(code), C.byref(er)), PROTOCOL)
        self.assertEqual(self.lib.steam_native_manifest_code(self.s, 4000, 4001, 0, None, C.byref(code), C.byref(er)), PROTOCOL)
        # Wave 4: OK without a code (0 or absent) is a refusal (AccessDenied), never a retried network error.
        for reply, result, eresult in [(v(1, 0), 1, 15), (b'', 1, 15), (v(1, 7), 15, 15)]:
            self.enqueue(151, v(1, 4000) + v(2, 4001) + v(3, gid), reply, result=result, method=CODE); code.value = 9
            self.assertEqual(self.lib.steam_native_manifest_code(self.s, 4000, 4001, gid, None, C.byref(code), C.byref(er)), PROTOCOL); self.assertEqual((code.value, er.value), (0, eresult))
        self.assertEqual(self.lib.test_remaining(), 0); self.assertEqual(self.lib.test_forgets(), 6)

    def servers(self, capacity=16):
        arr = C.create_string_buffer(self.lib.test_server_size() * capacity); n = C.c_uint(99)
        rc = self.lib.steam_native_cdn_servers(self.s, arr, capacity, C.byref(n)); out = C.create_string_buffer(1 << 16)
        self.lib.test_servers_json(arr, n.value, out, len(out)); return rc, json.loads(out.value)

    def test_cdn_servers_filtered_and_sorted(self):
        reply = (server(host='cache1-fra.steamcontent.com', load=50.0) + server('SteamCache', 'lancache.local', 'lancache.steamcontent.com', 'optional', 10.5) +
                 server(host='plain.steamcontent.com', https='unavailable', load=1.0) + server(host='china.steamcontent.com', china=1, load=0) +
                 server(host='unknown.steamcontent.com', https=None, load=2.0) +
                 server(host='proxy.steamcontent.com', proxy=1, load=0) + server(host='app.steamcontent.com', allowed=(1, 2), load=0) +
                 server('OpenCache', 'open.steamcontent.com', load=0) + server(host='bad host', load=0) + server(host='x..y', load=0) +
                 server(host='other.steamcontent.com', vhost='cache1-fra.steamcontent.com', load=1) + server(host='CACHE2.SteamContent.com', load=20.0) + v(2, 0))
        self.lib.test_cell(42); self.enqueue(151, v(1, 42) + v(2, 20), reply, method=SERVERS)
        rc, servers = self.servers(); self.assertEqual(rc, 0)
        # Wave 4: "unavailable" hosts are dropped (HTTPS-only client); an absent field is kept last.
        self.assertEqual([(s['vhost'], s['https'], s['load']) for s in servers], [('lancache.steamcontent.com', 1, 11), ('cache2.steamcontent.com', 1, 20), ('cache1-fra.steamcontent.com', 1, 50), ('unknown.steamcontent.com', 0, 2)])
        self.assertEqual((servers[0]['host'], servers[0]['type'], servers[0]['cell']), ('lancache.local', 'SteamCache', 4))
        self.enqueue(151, v(1, 42) + v(2, 20), reply, method=SERVERS); rc, servers = self.servers(2); self.assertEqual((rc, len(servers)), (0, 2))
        self.enqueue(151, v(1, 42) + v(2, 20), server(host='proxy.steamcontent.com', proxy=1), method=SERVERS); self.assertEqual(self.servers()[0], NOT_FOUND)
        self.enqueue(151, v(1, 42) + v(2, 20), reply, result=2, method=SERVERS); self.assertEqual(self.servers()[0], PROTOCOL)
        self.enqueue(151, v(1, 42) + v(2, 20), b(1, b'\xff'), method=SERVERS); self.assertEqual(self.servers()[0], PROTOCOL)
        self.enqueue(151, v(1, 42) + v(2, 20), server(host='h.steamcontent.com') * 300, method=SERVERS); self.assertEqual(self.servers()[0], PROTOCOL)
        self.assertIn((DEPOT_STAGE, 7, 4), self.diags())

    def test_cdn_server_reply_is_released_on_every_path(self):
        reply = server(host='cache1-fra.steamcontent.com')
        for label, body, result, rc in [('ok', reply, 1, 0), ('refused', reply, 2, PROTOCOL), ('malformed', b(1, b'\xff'), 1, PROTOCOL)]:
            with self.subTest(label):
                self.lib.test_reset(); self.enqueue(151, v(1, 0) + v(2, 20), body, result=result, method=SERVERS)
                self.assertEqual(self.servers()[0], rc); self.assertEqual((self.lib.test_forgets(), self.lib.test_reply_wiped(0)), (1, 1))

    def test_broken_stream_reconnects_but_rejected_frames_keep_session(self):
        # Verifier: WebSocket framing errors are STEAM_IO_PROTOCOL too; only the CM broken flag tells them apart.
        key = C.create_string_buffer(32); er = C.c_int(); buf = C.create_string_buffer(self.lib.test_info_size())
        for label, mutation, rc, interrupts in [('framing error', 3, PROTOCOL, 1), ('rejected complete frame', 0, PROTOCOL, 0),
                                                ('allocation failure', 0, LIMIT, 0), ('allocation failure mid-frame', 3, LIMIT, 1),
                                                ('timeout after logoff notification', 2, TIMEOUT, 0), ('timeout', 0, TIMEOUT, 1)]:
            with self.subTest(label):
                self.lib.test_reset(); self.enqueue(5438, v(1, 4001) + v(2, 4000), b'', rc=rc, mutation=mutation)
                self.assertEqual(self.lib.steam_native_depot_key(self.s, 4000, 4001, key, C.byref(er)), rc)
                self.assertEqual((self.lib.test_interrupts(), key.raw), (interrupts, b'\0' * 32))
        self.lib.test_reset(); self.enqueue(8905, v(2, 4000), b(3, v(1, 4000) + v(2, 555)))
        self.enqueue(8903, b(2, v(1, 4000) + v(2, 555)), b'', rc=PROTOCOL, mutation=3)
        self.assertEqual(self.lib.steam_native_app_info(self.s, 4000, buf, C.byref(er)), PROTOCOL); self.assertEqual(self.lib.test_interrupts(), 1)
        self.lib.test_reset(); self.licenses([(100, 0)]); self.enqueue(8903, b(1, v(1, 100)), b(3, v(1, 100) + b(5, b'junk')))
        self.assertEqual(self.lib.steam_native_owns_depot(self.s, 1), PROTOCOL); self.assertEqual(self.lib.test_interrupts(), 0)

    def test_ownership_ticket(self):
        ticket = os.urandom(170); out = C.c_void_p(); size = C.c_size_t(); er = C.c_int()
        self.enqueue(857, v(1, 4000), v(1, 1) + v(2, 4000) + b(3, ticket))
        self.assertEqual(self.lib.steam_native_ownership_ticket(self.s, 4000, C.byref(out), C.byref(size), C.byref(er)), 0)
        self.assertEqual((C.string_at(out, size.value), er.value, self.lib.test_reply_wiped(0)), (ticket, 1, 1)); self.lib.memory_free(out)
        for reply, eresult in [(v(1, 15) + v(2, 4000), 15), (v(1, 1) + v(2, 4001) + b(3, ticket), 1), (v(1, 1) + v(2, 4000) + b(3, b''), 1), (v(1, 1) + b(3, b'x' * 20000), 1)]:
            self.lib.test_reset(); self.enqueue(857, v(1, 4000), reply); out.value = None
            self.assertEqual(self.lib.steam_native_ownership_ticket(self.s, 4000, C.byref(out), C.byref(size), C.byref(er)), PROTOCOL)
            self.assertEqual((out.value, size.value, er.value, self.lib.test_reply_wiped(0)), (None, 0, eresult, 1))

    def licenses(self, items):
        ids = [i for i, _ in items]; tokens = [t for _, t in items]
        self.lib.test_licenses((C.c_uint32 * len(ids))(*ids), (C.c_uint64 * len(tokens))(*tokens), len(ids))

    def test_personal_and_unlisted_access_never_pumps_or_waits_for_licenses(self):
        l=self.lib;l.test_block(1);owner=C.c_uint32(55)
        l.steam_native_access.argtypes=[C.c_void_p,C.c_uint32,C.c_int,C.c_int,C.POINTER(C.c_uint32)]
        for state,logged,ready in [(3,1,1),(3,1,0),(7,0,0)]:
            l.test_state(state,logged,ready)
            for family in [0,-1]:
                for play in [0,1]:
                    self.assertEqual(l.steam_native_access(self.s,20,family,play,C.byref(owner)),0)
                    self.assertEqual(owner.value,0)
        self.assertEqual((l.test_requests(),l.test_interrupts()),(0,0))

    def test_family_refresh_once_per_generation_even_with_repeated_play_and_install_checks(self):
        from tests.test_steam_catalog import PLAYER, shared, family_requests, product, kv_billing
        l=self.lib;owner=C.c_uint32()
        l.test_foreign.argtypes=[C.c_uint32,C.c_uint32,C.c_uint64]
        l.steam_native_access.argtypes=[C.c_void_p,C.c_uint32,C.c_int,C.c_int,C.POINTER(C.c_uint32)]
        self.licenses([(0,0),(10,1)])
        l.test_foreign(PLAYER+1,11,2)
        self.enqueue(8903,product([0,10],True,[0,1]),b(3,v(1,0)+b(5,kv_billing(0,[25],0)))+b(3,v(1,10)+b(5,kv_billing(10,[26],12))))
        family_requests(self,shared(20)+shared(25)+shared(26))
        self.enqueue(8903,product([11],True,[2]),b(3,v(1,11)+b(5,kv(11,[20,25,26],[201]))))
        l.test_block(1)
        for app in [25,26]: # acquired personally since saving the Family row
            self.assertEqual(l.steam_native_access(self.s,app,1,1,C.byref(owner)),0)
            self.assertEqual(owner.value,0)
        self.assertEqual(l.steam_native_access(self.s,20,1,1,C.byref(owner)),-21)
        for playing in [0,0,1,1,0,0]:
            l.test_block(0)
            self.assertEqual(l.steam_native_access(self.s,20,1,playing,C.byref(owner)),0)
            self.assertEqual(owner.value,(PLAYER+1)&0xffffffff)
        self.assertEqual((l.test_requests(),l.test_remaining()),(4,0))
        self.assertEqual([l.test_timeout(i) for i in [1,2,3]],[10000,20000,15000])
        # A new licence list invalidates that copy. Now Play is the first caller.
        self.licenses([])
        family_requests(self,shared(20))
        self.enqueue(8903,product([11],True,[2]),b(3,v(1,11)+b(5,kv(11,[20],[201]))))
        for playing in [1,0,1]:
            self.assertEqual(l.steam_native_access(self.s,20,1,playing,C.byref(owner)),0)
        self.assertEqual((l.test_requests(),l.test_remaining()),(7,0))
        self.assertEqual([l.test_timeout(i) for i in [4,5,6]],[10000,20000,15000])
        l.test_block(1)
        self.assertEqual(l.steam_native_access(self.s,20,1,1,C.byref(owner)),-21)

    def test_family_online_ownership_copy_scoped_depots_dlc_and_revocation(self):
        from tests.test_steam_catalog import PLAYER, shared, family_requests, product, fixed
        l=self.lib
        l.test_foreign.argtypes=[C.c_uint32,C.c_uint32,C.c_uint64]
        l.steam_native_copy_content.argtypes=[C.c_void_p,C.c_uint32,C.c_uint32,C.c_uint32]
        l.steam_native_access.argtypes=[C.c_void_p,C.c_uint32,C.c_int,C.c_int,C.POINTER(C.c_uint32)]
        self.licenses([(10,123)])
        for i in [1,2]:l.test_foreign(PLAYER+i,12,1000+i)
        self.enqueue(8903,product([10],True,[123]),b(3,v(1,10)+b(5,kv(10,[15],[150]))))
        family_requests(self,shared(15)+shared(20,extra=fixed(2,PLAYER+2))+shared(40,kind=32)+shared(41,kind=32)+
                        shared(42,kind=32,owner=PLAYER+2)+shared(43,kind=32,reason=7)+shared(44,reason=999))
        for key,apps,depots in [(1001,[20,40,43,44,45],[201,401,411,431]),(1002,[20,42],[202,421])]:
            self.enqueue(8903,product([12],True,[key]),b(3,v(1,12)+b(5,kv(12,apps,depots))))
        owner=C.c_uint32()
        self.assertEqual(l.steam_native_access(self.s,15,1,1,C.byref(owner)),0);self.assertEqual(owner.value,0)
        self.assertEqual(l.steam_native_access(self.s,20,1,1,C.byref(owner)),0);self.assertEqual(owner.value,(PLAYER+1)&0xffffffff)
        self.assertEqual([l.steam_native_owns_app(self.s,i) for i in [15,20,40,44,45]],[1,1,0,0,0])
        self.assertEqual([l.steam_native_copy_content(self.s,20,d,a) for d,a in [(0,201),(0,202),(40,0),(41,411),(41,0),(42,421),(43,431)]],[1,0,1,1,0,0,0])
        self.assertEqual(l.steam_native_copy_content(self.s,15,40,0),0)
        self.assertEqual(l.steam_native_owns_depot(self.s,421),0)
        self.licenses([]);family_requests(self,None,v(2,1))
        self.assertEqual(l.steam_native_access(self.s,20,1,1,C.byref(owner)),-20)
        self.assertEqual(l.steam_native_copy_content(self.s,20,40,0),0)
        self.assertEqual(l.test_remaining(),0)

    def test_owned_depots_from_package_depotids_with_cache_and_generation(self):
        self.licenses([(10, 123), (11, 0), (0, 0)])
        request = b(1, v(1, 10) + v(2, 123)) + b(1, v(1, 11)) + b(1, v(1, 0))
        self.enqueue(8903, request, b(3, v(1, 10) + b(5, kv(10, [4000], [4001, 4002]))) + v(6, 1))
        self.enqueue(8903, request, b(3, v(1, 11) + b(5, kv(11, [], [4001, 4005]))) + v(4, 0))
        self.assertEqual([self.lib.steam_native_owns_depot(self.s, d) for d in (4001, 4002, 4005, 4003)], [1, 1, 1, 0])
        self.assertEqual((self.lib.test_remaining(), self.lib.test_owned_count()), (0, 3))
        self.assertIn((DEPOT_STAGE, 4, 3), self.diags())
        # The same packages' appids (DLC ownership without a library sync, 2026-10-27): from the cache, no request.
        self.assertEqual([self.lib.steam_native_owns_app(self.s, a) for a in (4000, 4001, 0)], [1, 0, PROTOCOL])
        self.licenses([(12, 1)]); self.enqueue(8903, b(1, v(1, 12) + v(2, 1)), b(3, v(1, 12) + b(5, kv(12, [], [7001]))))
        self.assertEqual([self.lib.steam_native_owns_depot(self.s, d) for d in (4001, 7001)], [0, 1])

    def test_owned_depots_batches_waits_for_licenses_and_fails_closed(self):
        items = [(100 + i, 0) for i in range(70)]; self.licenses(items)
        first = b''.join(b(1, v(1, 100 + i)) for i in range(64)); second = b''.join(b(1, v(1, 100 + i)) for i in range(64, 70))
        self.enqueue(8903, first, b''.join(b(3, v(1, 100 + i) + b(5, kv(100 + i, [], [9000 + i]))) for i in range(64)))
        self.enqueue(8903, second, b''.join(b(3, v(1, 100 + i) + b(5, kv(100 + i, [], [9000 + i]))) for i in range(64, 70)))
        self.assertEqual(self.lib.steam_native_owns_depot(self.s, 9069), 1); self.assertEqual(self.lib.test_owned_count(), 70)
        for label, reply, mutation in [('malformed package', b(3, v(1, 100) + b(5, b'junk')), 0), ('licenses changed', b(3, v(1, 100) + b(5, kv(100, [], [1]))), 1)]:
            with self.subTest(label):
                self.lib.test_reset(); self.licenses([(100, 0)]); self.enqueue(8903, b(1, v(1, 100)), reply, mutation=mutation)
                self.assertEqual(self.lib.steam_native_owns_depot(self.s, 1), PROTOCOL); self.assertEqual(self.lib.test_owned_count(), 0)
        self.lib.test_reset(); self.licenses([(100, 0)]); self.lib.test_state(3, 1, 0); self.enqueue(780, b'', b'')
        self.enqueue(8903, b(1, v(1, 100)), b(3, v(1, 100) + b(5, kv(100, [], [55]))))
        self.assertEqual(self.lib.steam_native_owns_depot(self.s, 55), 1)
        self.lib.test_reset(); self.lib.test_state(3, 1, 0)
        self.assertEqual(self.lib.steam_native_owns_depot(self.s, 55), TIMEOUT); self.assertEqual(self.lib.test_interrupts(), 1)

    # ---- CM reply map and native session fields (real steam_cm.c / steam_native.c) ----
    def test_cm_accepts_only_the_mapped_reply_for_new_requests(self):
        out = Path(self.tmp.name) / 'cm.dylib'
        subprocess.run([*CC, '-dynamiclib', '-I', str(ROOT / 'src'), *[str(ROOT / p) for p in ['tests/steam_cm_fake.c', 'src/steam_cm.c', 'src/steam_wire.c', 'src/steam_inflate.c', 'src/memory_budget.c', 'src/contract_json.c']], '-o', str(out)], check=True)
        l = C.CDLL(str(out)); l.steam_cm_create.restype = C.c_void_p; l.steam_cm_create.argtypes = [C.c_void_p, C.c_void_p, C.c_void_p]
        l.steam_cm_connect.argtypes = [C.c_void_p]; l.steam_cm_destroy.argtypes = [C.c_void_p]; l.cm_fake_queue.argtypes = [C.c_char_p, C.c_size_t]
        l.steam_cm_request.argtypes = [C.c_void_p, C.c_uint, Slice, C.c_char_p, C.c_uint, C.POINTER(Slice), C.POINTER(C.c_int)]; l.memory_stats.argtypes = [C.POINTER(Stats)]; l.steam_cm_broken.argtypes = [C.c_void_p]
        header = bytes([89]) + struct.pack('<Q', 2)
        for request, good, wrong in [(5438, 5439, 147), (857, 858, 5439), (5526, 5527, 858)]:
            for reply, expected in [(good, 0), (wrong, PROTOCOL)]:
                with self.subTest(request=request, reply=reply):
                    l.cm_fake_reset(); cancel = C.c_int(); cm = l.steam_cm_create(C.byref(cancel), None, None); self.assertEqual(l.steam_cm_connect(cm), 0)
                    body = v(1, 1) + v(2, 4001); data = struct.pack('<II', reply | 0x80000000, len(header)) + header + body; l.cm_fake_queue(data, len(data))
                    r = Slice(); result = C.c_int(); self.assertEqual(l.steam_cm_request(cm, request, Slice(None, 0), None, 100, C.byref(r), C.byref(result)), expected)
                    if not expected: self.assertEqual(C.string_at(r.data, r.size), body)
                    self.assertEqual(l.steam_cm_broken(cm), 0)  # a rejected complete frame keeps the stream usable
                    l.steam_cm_destroy(cm); l.cm_fake_reset()
        # Verifier: a failed receive (here: timeout, possibly mid-frame) marks the stream broken; no CM at all is broken too.
        l.cm_fake_reset(); cancel = C.c_int(); cm = l.steam_cm_create(C.byref(cancel), None, None); self.assertEqual(l.steam_cm_connect(cm), 0)
        r = Slice(); result = C.c_int(); self.assertEqual(l.steam_cm_request(cm, 5438, Slice(None, 0), None, 100, C.byref(r), C.byref(result)), TIMEOUT)
        self.assertEqual((l.steam_cm_broken(cm), l.steam_cm_broken(None)), (1, 1)); l.steam_cm_destroy(cm); l.cm_fake_reset()
        st = Stats(); l.memory_stats(C.byref(st)); self.assertEqual(st.current, 0)

    def test_logon_cell_id_and_owned_depot_cache_released_on_disconnect(self):
        out = Path(self.tmp.name) / 'native.dylib'
        subprocess.run([*CC, '-dynamiclib', '-I', str(ROOT / 'src'), *TLS, *[str(ROOT / p) for p in ['tests/steam_depot_native_stub.c', 'src/steam_native.c', 'src/steam_wire.c', 'src/steam_vdf.c', 'src/steam_artwork.c', 'src/memory_budget.c', 'src/contract_json.c']], TLS_LIB, '-o', str(out)], check=True)
        l = C.CDLL(str(out)); l.steam_native_create.restype = C.c_void_p; l.steam_native_create.argtypes = [C.c_void_p]
        l.steam_native_notify.argtypes = [C.c_void_p, C.c_uint, Slice, Slice]; l.steam_native_destroy.argtypes = [C.c_void_p]; l.steam_native_disconnect.argtypes = [C.c_void_p]
        for name in ['stub_cell', 'stub_logged_on', 'stub_owned_ready']: getattr(l, name).argtypes = [C.c_void_p]
        l.stub_fill_owned.argtypes = [C.c_void_p, C.c_size_t]; l.stub_memory.restype = C.c_uint64
        cancel = C.c_int()
        for body, cell in [(v(1, 1) + v(3, 30) + v(7, 123), 123), (v(1, 1) + v(3, 30), 0), (v(1, 1) + v(3, 30) + b(7, b'x'), 0), (v(1, 1) + v(3, 30) + v(7, 2**33), 0)]:
            with self.subTest(cell=cell):
                s = l.steam_native_create(C.byref(cancel)); buf = C.create_string_buffer(body)
                self.assertEqual(l.steam_native_notify(s, 751, Slice(None, 0), Slice(C.cast(buf, C.c_void_p), len(body))), 0)
                self.assertEqual((l.stub_logged_on(s), l.stub_cell(s)), (1, cell))
                self.assertEqual(l.stub_fill_owned(s, 1000), 0); self.assertEqual(l.stub_owned_ready(s), 3)
                l.steam_native_disconnect(s); self.assertEqual(l.stub_owned_ready(s), 0)
                l.steam_native_destroy(s); self.assertEqual(l.stub_memory(), 0)

    def test_asan_fuzz_appinfo_selection_and_package_parsers(self):
        d = Path(self.tmp.name); exe = d / 'depot_fuzz'
        subprocess.run([*CC, '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'), *[str(ROOT / p) for p in ['tests/steam_depot_fuzz.c', 'src/steam_depot.c', 'src/steam_vdf.c', 'src/steam_wire.c', 'src/memory_budget.c']], '-o', str(exe)], check=True)
        (d / 'app.vdf').write_bytes(APPINFO); (d / 'pkg.bin').write_bytes(kv(10, [4000, 4001], [4001, 4002, 4003]))
        r = subprocess.run([str(exe), str(d / 'app.vdf'), str(d / 'pkg.bin')], capture_output=True, text=True, timeout=600, env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
        self.assertEqual(r.returncode, 0, r.stderr[-3000:]); result = json.loads(r.stdout)
        self.assertEqual(result['runs'], 40000); self.assertGreater(result['parsed'], 100); self.assertNotIn('runtime error', r.stderr)


if __name__ == '__main__':
    unittest.main()
