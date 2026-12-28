"""Provider contract (item 65, docs/research/DESIGN_H.md 1.4 step 8, docs/PROVIDERS.md): one suite run against every
ProviderOps table - Steam (real steam_native.c/steam_catalog.c behind provider_steam.c, on a scripted CM) and a synthetic
second provider (tests/provider_fake.c, GOG-tagged ids). Also: game id identity (provider in the top 4 bits, Steam paths
byte for byte as before) and the per-provider session store."""
import ctypes as C
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from tests.test_steam_catalog import v, b, kv, product, appinfo, Stats
from tests.test_steam_session import token, ACCOUNT

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

STEAM, EPIC, GOG, LOCAL = 0, 1, 2, 3
KEYS = {STEAM: 'steam', EPIC: 'epic', GOG: 'gog', LOCAL: 'local'}
SIGNED_OUT, WAITING, CONNECTING, SIGNED_IN, DENIED, CANCELLED, EXPIRED, RECONNECTING, INVALID, FAILED = range(10)
STORE_RAM, STORE_EMPTY, STORE_SAVED, STORE_PENDING, STORE_ERROR = range(5)
PROTOCOL, NOT_FOUND = -6, -8
KIND_DETAIL, KIND_HERO = 1, 3
MAX_GAMES = 20000
SOURCES = ['provider.c', 'provider_steam.c', 'steam_native.c', 'steam_catalog.c', 'steam_family.c', 'steam_artwork.c', 'steam_vdf.c', 'steam_wire.c',
           'memory_budget.c', 'qr_code.c', 'contract_json.c', 'private_store.c', 'settings_platform.c', 'session_store.c',
           'steam_session_store.c', 'app_paths.c']
TESTS = ['provider_contract_fake.c', 'provider_fake.c', 'provider_contract_harness.c']


def gid(provider, local):
    return (provider << 28) | (local & 0x0fffffff)


class Status(C.Structure):
    _fields_ = [('state', C.c_int), ('result', C.c_int), ('storage', C.c_int), ('poll_ms', C.c_uint), ('expires_at', C.c_uint64),
                ('qr', C.c_char * 520), ('user_code', C.c_char * 33), ('owner', C.c_char * 65),
                ('display_name', C.c_char * 129)]


LIB = None
TMP = None
BUILD_ERROR = None


def _build():
    global TMP
    source, archive = network_deps.build(host=True)
    TMP = tempfile.TemporaryDirectory()
    out = Path(TMP.name) / 'provider_contract.dylib'
    subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-dynamiclib', '-DPROVIDER_TEST',
                    '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                    *[str(ROOT / 'tests' / f) for f in TESTS], *[str(ROOT / 'src' / f) for f in SOURCES], str(archive), '-o', str(out)],
                   check=True)
    lib = C.CDLL(str(out))
    P = C.c_void_p
    for name, args, res in [
        ('fake_enqueue', [C.c_uint, C.c_uint, C.c_void_p, C.c_size_t, C.c_char_p, C.c_void_p, C.c_size_t, C.c_int, C.c_int, C.c_uint64], None),
        ('fake_clock', [C.c_uint64], None), ('fake_now', [], C.c_uint64), ('fake_remaining', [], C.c_uint), ('fake_reset', [], None),
        ('fake_http_requests', [], C.c_uint), ('fake_http_path', [], C.c_char_p),
        ('fake_provider_reset', [], None), ('fake_provider_approve', [], None), ('fake_provider_deny', [], None),
        ('fake_provider_games', [C.c_uint], None), ('fake_provider_asset_requests', [], C.c_uint),
        ('contract_id', [C.c_int], C.c_int), ('contract_key', [C.c_int], C.c_char_p), ('contract_label', [C.c_int], C.c_char_p),
        ('contract_register', [C.c_int], C.c_int), ('contract_register_impostor', [C.c_int], C.c_int),
        ('contract_register_wrong_key', [C.c_int], C.c_int), ('contract_lookup_matches', [C.c_int, C.c_uint32], C.c_int),
        ('contract_ops_registered', [C.c_int], C.c_int), ('contract_registry_reset', [], None),
        ('contract_create', [C.c_int, C.c_char_p], P), ('contract_destroy', [C.c_int, P], None),
        ('contract_begin', [C.c_int, P], C.c_int), ('contract_poll', [C.c_int, P], C.c_int), ('contract_cancel', [C.c_int, P], None),
        ('contract_restore', [C.c_int, P], C.c_int), ('contract_reconnect', [C.c_int, P], C.c_int), ('contract_interrupt', [C.c_int, P], None),
        ('contract_logout', [C.c_int, P], C.c_int), ('contract_finish_logout', [C.c_int, P], C.c_int),
        ('contract_status', [C.c_int, P, C.POINTER(Status)], None),
        ('contract_library', [C.c_int, P, C.POINTER(C.c_uint32), C.c_uint, C.POINTER(C.c_uint), C.POINTER(C.c_int), C.POINTER(C.c_int)], C.c_int),
        ('contract_known', [C.c_int, C.c_char_p, C.c_uint32], C.c_int),
        ('contract_cover', [C.c_int, C.c_char_p, C.c_uint32, C.POINTER(C.c_size_t)], C.c_int),
        ('contract_asset', [C.c_int, C.c_uint32, C.c_char_p, C.POINTER(C.c_size_t)], C.c_int),
        ('contract_refs', [C.c_int, C.c_char_p, C.c_uint32, C.c_int, C.c_char_p, C.c_size_t], C.c_uint),
        ('contract_status_size', [], C.c_size_t),
        ('contract_game_id_stem', [C.c_uint32, C.c_char_p, C.c_size_t], C.c_int),
        ('contract_game_id_parse', [C.c_char_p, C.POINTER(C.c_uint32)], C.c_size_t),
        ('contract_game_id_valid', [C.c_uint32], C.c_int),
        ('session_store_load', [C.c_char_p, C.c_uint, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)], C.c_int),
        ('session_store_save', [C.c_char_p, C.c_uint, C.c_void_p, C.c_size_t], C.c_int),
        ('session_store_begin_logout', [C.c_char_p, C.c_uint], C.c_int),
        ('session_store_clear_credentials', [C.c_char_p, C.c_uint], C.c_int),
        ('session_store_finish_logout', [C.c_char_p, C.c_uint], C.c_int),
        ('steam_session_store_load', [C.c_char_p, C.c_void_p], C.c_int),
        ('steam_session_store_save', [C.c_char_p, C.c_char_p], C.c_int),
        ('app_paths_build', [C.c_int, C.c_uint32, C.c_char_p, C.c_char_p, C.c_size_t], C.c_int),
        ('app_paths_set_roots_for_test', [C.c_char_p] * 5, None),
        ('memory_stats', [C.POINTER(Stats)], None)]:
        fn = getattr(lib, name)
        fn.argtypes = args
        fn.restype = res
    return lib


def library():
    global LIB, BUILD_ERROR
    if BUILD_ERROR is not None:
        raise BUILD_ERROR
    if LIB is None:
        try:
            LIB = _build()
        except Exception as e:   # build once: every test reports the same error
            BUILD_ERROR = e
            raise
    return LIB


def tearDownModule():
    if TMP is not None:
        TMP.cleanup()
    if _GOG_TMP is not None:
        import shutil; shutil.rmtree(_GOG_TMP, ignore_errors=True)


class SteamDriver:
    """Scripts the CM for the real Steam provider (same wire as tests/test_steam_session.py, test_steam_catalog.py)."""
    which, provider, key, owner = 0, STEAM, 'steam', str(ACCOUNT).encode()
    games = (20, 30, 40)

    def __init__(self, lib):
        self.lib = lib
        self.token = None

    def step(self, op, kind, body=b'', reply=b'', result=1, rc=0, id=0, method=None):
        self.lib.fake_enqueue(op, kind, body, len(body), method.encode() if method else None, reply, len(reply), result, rc, id)

    def prepare_begin(self):
        self.step(0, 9804, b(3, b(1, 'PS5 PC Game Launcher') + v(2, 1) + v(3, 20) + v(4, 1)),
                  v(1, 123) + b(2, 'https://s.team/q/1/1234567890123456789') + b(3, b'private-request') + bytes([37]) + b'\0\0\x80?',
                  method='Authentication.BeginAuthSessionViaQR#1')

    def poll_reply(self, reply=b'', result=1):
        self.step(0, 9804, v(1, 123) + b(2, b'private-request'), reply, result=result, method='Authentication.PollAuthSessionStatus#1')

    def logon(self, credential):
        self.step(1, 5514, v(1, 65580) + b(6, 'english') + v(7, 20) + v(8, 1) + b(11, v(1, 0x11111111)) + b(96, 'PS5 PC Game Launcher') + v(102, 1) + b(108, credential))
        self.step(2, 751, reply=v(1, 1) + v(3, 30), id=ACCOUNT)

    def prepare_approval(self):
        self.token = token()
        self.poll_reply(b(3, self.token))
        self.logon(self.token)
        self.lib.fake_clock(self.lib.fake_now() + 1000)

    def prepare_denial(self):
        self.poll_reply(result=9)
        self.lib.fake_clock(self.lib.fake_now() + 1000)

    def expire(self):
        self.lib.fake_clock(self.lib.fake_now() + 121001)

    def prepare_reconnect(self):
        self.lib.fake_clock(self.lib.fake_now() + 5000)
        self.logon(self.token)

    prepare_restore = prepare_reconnect

    def prepare_library(self, ids=None):
        ids = tuple(sorted(ids or self.games))
        own = ACCOUNT & 0xffffffff
        self.step(2, 780, reply=v(1, 1) + b(2, v(1, 10) + v(12, own) + v(7, 0) + v(17, 123)))
        self.step(0, 8903, product([10], True, [123]), b(3, v(1, 10) + b(5, kv(10, ids))) + v(6, 0))
        kept = [i for i in ids if i < 1 << 28]
        self.step(0, 8905, b''.join(v(2, i) for i in kept), b''.join(b(3, v(1, i) + v(2, 456)) for i in kept))
        self.step(0, 8903, product(kept, tokens=[456] * len(kept)), b''.join(b(1, v(1, i) + b(5, appinfo(i))) for i in kept) + v(6, 0))
        self.step(0, 151, v(1, 0), b'', method='Player.ClientGetLastPlayedTimes#1')
        return kept

    def prepare_logout(self):
        self.step(1, 706)

    def expected_library(self):
        return list(self.games)

    def asset_requests(self):
        return self.lib.fake_http_requests()


class FakeDriver:
    which, provider, key, owner = 1, GOG, 'gog', b'fake-owner-1'

    def __init__(self, lib):
        self.lib = lib

    def prepare_begin(self):
        pass

    def prepare_approval(self):
        self.lib.fake_provider_approve()

    def prepare_denial(self):
        self.lib.fake_provider_deny()

    def expire(self):
        self.lib.fake_clock(self.lib.fake_now() + 60001)

    def prepare_reconnect(self):
        pass

    prepare_restore = prepare_reconnect

    def prepare_library(self, ids=None):
        return self.expected_library()

    def prepare_logout(self):
        pass

    def expected_library(self):
        return [gid(GOG, 7 + 4 * i) for i in range(3)]

    def asset_requests(self):
        return self.lib.fake_provider_asset_requests()


class ProviderContract:
    """Behaviour every provider must show (mixed into one TestCase per provider)."""
    DRIVER = None

    def setUp(self):
        self.lib = library()
        self.lib.fake_reset()
        self.lib.fake_provider_reset()
        self.lib.contract_registry_reset()
        self.d = self.DRIVER(self.lib)
        self.w = self.d.which
        self.instances = []
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = Path(self.dir.name)
        self.root.chmod(0o700)

    def tearDown(self):
        self.assertEqual(self.lib.fake_remaining(), 0, 'every scripted CM step was used')
        for p in self.instances:
            self.lib.contract_destroy(self.w, p)
        self.lib.fake_reset()
        self.lib.fake_provider_reset()
        stats = Stats()
        self.lib.memory_stats(C.byref(stats))
        self.assertEqual(stats.current, 0, 'managed memory must return to zero')

    def create(self, store=True):
        p = self.lib.contract_create(self.w, os.fsencode(self.root) if store else None)
        self.assertTrue(p)
        self.instances.append(p)
        return p

    def status(self, p):
        s = Status()
        self.lib.contract_status(self.w, p, C.byref(s))
        return s

    def sign_in(self, p):
        self.d.prepare_begin()
        self.assertEqual(self.lib.contract_begin(self.w, p), 0)
        self.d.prepare_approval()
        self.assertEqual(self.lib.contract_poll(self.w, p), 0)
        s = self.status(p)
        self.assertEqual(s.state, SIGNED_IN)
        return s

    def load_library(self, p, ids=None):
        self.d.prepare_library(ids)
        out = (C.c_uint32 * 64)()
        count, tagged, untouched = C.c_uint(), C.c_int(), C.c_int()
        rc = self.lib.contract_library(self.w, p, out, 64, C.byref(count), C.byref(tagged), C.byref(untouched))
        return rc, list(out[:min(count.value, 64)]), count.value, tagged.value, untouched.value

    def session_files(self):
        return sorted(f.name for f in self.root.iterdir() if not f.name.endswith('.lock'))

    # ---- identity and registry ----
    def test_identity_matches_the_game_id_scheme(self):
        self.assertEqual(self.lib.contract_status_size(), C.sizeof(Status))
        pid = self.lib.contract_id(self.w)
        self.assertEqual(pid, self.d.provider)
        self.assertEqual(self.lib.contract_key(self.w).decode(), KEYS[pid])
        self.assertTrue(self.lib.contract_label(self.w).decode().strip())

    def test_registry_is_idempotent_and_refuses_impostors(self):
        self.assertFalse(self.lib.contract_ops_registered(self.w))
        self.assertEqual(self.lib.contract_register_wrong_key(self.w), -22)   # EINVAL
        self.assertEqual(self.lib.contract_register(self.w), 0)
        self.assertEqual(self.lib.contract_register(self.w), 0)
        self.assertTrue(self.lib.contract_ops_registered(self.w))
        self.assertEqual(self.lib.contract_register_impostor(self.w), -17)    # EEXIST
        own = self.d.expected_library()[0]
        self.assertTrue(self.lib.contract_lookup_matches(self.w, own))
        other = (self.d.provider + 1) % 4
        self.assertFalse(self.lib.contract_lookup_matches(self.w, gid(other, own & 0x0fffffff)))
        self.assertFalse(self.lib.contract_lookup_matches(self.w, gid(self.d.provider, 0)))

    # ---- account ----
    def test_new_instance_is_signed_out_without_secrets(self):
        s = self.status(self.create())
        self.assertEqual((s.state, s.qr, s.owner), (SIGNED_OUT, b'', b''))
        self.assertEqual(s.storage, STORE_EMPTY)
        self.assertEqual(self.status(self.create(store=False)).storage, STORE_RAM)

    def test_login_publishes_qr_and_cancel_wipes_it(self):
        p = self.create()
        self.d.prepare_begin()
        self.assertEqual(self.lib.contract_begin(self.w, p), 0)
        s = self.status(p)
        self.assertEqual(s.state, WAITING)
        self.assertTrue(s.qr.startswith(b'https://'))
        self.assertGreater(s.expires_at, time.time())
        self.assertGreater(s.poll_ms, 0)
        self.assertEqual(s.owner, b'')
        self.assertEqual(self.lib.contract_poll(self.w, p), 0)   # nothing due / not approved yet
        self.assertEqual(self.status(p).state, WAITING)
        self.lib.contract_cancel(self.w, p)
        s = self.status(p)
        self.assertEqual((s.state, s.qr, s.user_code, s.owner), (CANCELLED, b'', b'', b''))

    def test_approved_login_signs_in_with_owner_and_no_qr(self):
        p = self.create()
        s = self.sign_in(p)
        self.assertEqual(s.owner, self.d.owner)
        self.assertEqual((s.qr, s.user_code), (b'', b''))
        self.assertEqual(s.storage, STORE_SAVED)

    def test_denied_and_expired_logins_are_distinct_terminal_states(self):
        p = self.create()
        self.d.prepare_begin()
        self.assertEqual(self.lib.contract_begin(self.w, p), 0)
        self.d.prepare_denial()
        self.assertEqual(self.lib.contract_poll(self.w, p), 0)
        self.assertEqual((self.status(p).state, self.status(p).qr), (DENIED, b''))
        self.d.prepare_begin()
        self.assertEqual(self.lib.contract_begin(self.w, p), 0)
        self.d.expire()
        self.assertEqual(self.lib.contract_poll(self.w, p), 0)
        s = self.status(p)
        self.assertEqual((s.state, s.qr, s.owner), (EXPIRED, b'', b''))

    def test_interrupted_session_reconnects_as_the_same_owner(self):
        p = self.create()
        self.sign_in(p)
        self.lib.contract_interrupt(self.w, p)
        self.assertEqual(self.status(p).state, RECONNECTING)
        self.d.prepare_reconnect()
        self.assertEqual(self.lib.contract_reconnect(self.w, p), 0)
        s = self.status(p)
        self.assertEqual((s.state, s.owner), (SIGNED_IN, self.d.owner))

    # ---- per-provider session store ----
    def test_session_is_saved_only_in_this_providers_files_and_restored(self):
        p = self.create()
        self.sign_in(p)
        files = self.session_files()
        self.assertEqual(files, [f'{self.d.key}-session.bin', f'{self.d.key}-session.key'])
        for name in files:
            self.assertEqual(stat.S_IMODE(os.stat(self.root / name).st_mode), 0o600)
            self.assertNotIn(self.d.owner, (self.root / name).read_bytes())   # encrypted at rest
        q = self.create()
        self.d.prepare_restore()
        self.assertEqual(self.lib.contract_restore(self.w, q), 0)
        s = self.status(q)
        self.assertEqual((s.state, s.owner, s.storage), (SIGNED_IN, self.d.owner, STORE_SAVED))

    def test_logout_fences_restore_until_finished_and_removes_credentials(self):
        p = self.create()
        self.sign_in(p)
        self.d.prepare_logout()
        self.assertEqual(self.lib.contract_logout(self.w, p), 0)
        s = self.status(p)
        self.assertEqual((s.state, s.owner, s.storage), (SIGNED_OUT, b'', STORE_PENDING))
        self.assertEqual(self.session_files(), [f'{self.d.key}-logout.pending'])
        q = self.create()
        self.assertEqual(self.lib.contract_restore(self.w, q), 1)   # durable pending logout
        self.assertEqual(self.lib.contract_finish_logout(self.w, p), 0)
        self.assertEqual(self.status(p).storage, STORE_EMPTY)
        self.assertEqual(self.session_files(), [])
        r = self.create()
        self.assertEqual(self.lib.contract_restore(self.w, r), 0)
        self.assertEqual(self.status(r).state, SIGNED_OUT)

    # ---- library ----
    def test_library_requires_a_signed_in_account_and_leaves_output_untouched(self):
        rc, ids, count, tagged, untouched = self.load_library_unprepared(self.create())
        self.assertLess(rc, 0)
        self.assertTrue(untouched)

    def load_library_unprepared(self, p):
        out = (C.c_uint32 * 4)()
        count, tagged, untouched = C.c_uint(), C.c_int(), C.c_int()
        rc = self.lib.contract_library(self.w, p, out, 4, C.byref(count), C.byref(tagged), C.byref(untouched))
        return rc, [], count.value, tagged.value, untouched.value

    def test_library_ids_carry_the_provider_and_are_bounded(self):
        p = self.create()
        self.sign_in(p)
        rc, ids, count, tagged, _ = self.load_library(p)
        self.assertEqual(rc, 0)
        self.assertTrue(tagged)
        self.assertEqual(ids, self.d.expected_library())
        self.assertLessEqual(count, MAX_GAMES)
        self.assertTrue(all(i >> 28 == self.d.provider for i in ids))

    # ---- artwork ----
    def test_artwork_is_served_only_for_the_owners_own_games(self):
        p = self.create()
        self.sign_in(p)
        rc, ids, *_ = self.load_library(p)
        self.assertEqual(rc, 0)
        own = ids[0]
        self.assertEqual(self.lib.contract_known(self.w, self.d.owner, own), 1)
        self.assertEqual(self.lib.contract_known(self.w, b'someone-else', own), 0)
        size = C.c_size_t()
        self.assertEqual(self.lib.contract_cover(self.w, self.d.owner, own, C.byref(size)), 0)
        self.assertGreater(size.value, 0)
        refs = C.create_string_buffer(1024)
        self.assertGreaterEqual(self.lib.contract_refs(self.w, self.d.owner, own, KIND_DETAIL, refs, 1024), 1)
        first = refs.value.split(b'\n')[0]
        self.assertEqual(self.lib.contract_asset(self.w, own, first, C.byref(size)), 0)
        self.assertGreaterEqual(self.lib.contract_refs(self.w, self.d.owner, own, KIND_HERO, refs, 1024), 1)
        self.assertEqual(self.lib.contract_asset(self.w, own, b'missing.png', C.byref(size)), NOT_FOUND)

    def test_game_ids_of_other_providers_are_refused_without_a_request(self):
        p = self.create()
        self.sign_in(p)
        rc, ids, *_ = self.load_library(p)
        self.assertEqual(rc, 0)
        before = self.d.asset_requests()
        size = C.c_size_t()
        refs = C.create_string_buffer(1024)
        for other in range(4):
            if other == self.d.provider:
                continue
            foreign = gid(other, ids[0] & 0x0fffffff)
            with self.subTest(provider=other):
                self.assertEqual(self.lib.contract_known(self.w, self.d.owner, foreign), 0)
                self.assertEqual(self.lib.contract_cover(self.w, self.d.owner, foreign, C.byref(size)), PROTOCOL)
                self.assertEqual(self.lib.contract_asset(self.w, foreign, b'cover.png', C.byref(size)), PROTOCOL)
                self.assertEqual(self.lib.contract_refs(self.w, self.d.owner, foreign, KIND_DETAIL, refs, 1024), 0)
        self.assertEqual(self.lib.contract_asset(self.w, gid(9, 5), b'cover.png', C.byref(size)), PROTOCOL)   # unknown provider
        self.assertEqual(self.d.asset_requests(), before)


class SteamProviderContractTests(ProviderContract, unittest.TestCase):
    DRIVER = SteamDriver

    def test_steam_specific_appids_from_2_28_up_are_left_out_of_the_library(self):
        p = self.create()
        self.sign_in(p)
        rc, ids, count, tagged, _ = self.load_library(p, ids=(20, 30, (1 << 28) + 5, 0xfffffff0))
        self.assertEqual((rc, ids, count, tagged), (0, [20, 30], 2, 1))

    def test_steam_specific_persona_name_is_the_display_name_while_the_account_is_known(self):
        """B1: ClientAccountInfo (EMsg 768) persona -> ProviderStatus.display_name in states 3 and 7, never in others."""
        p = self.create()
        self.assertEqual(self.sign_in(p).display_name, b'')
        name = 'Gracz Żółw'.encode()
        self.d.step(2, 768, reply=b(1, name))
        self.lib.fake_clock(self.lib.fake_now() + 1000)
        self.assertEqual(self.lib.contract_poll(self.w, p), 0)
        self.assertEqual(self.status(p).display_name, name)
        self.lib.contract_interrupt(self.w, p)
        self.assertEqual((self.status(p).state, self.status(p).display_name), (RECONNECTING, name))
        self.lib.contract_cancel(self.w, p)
        self.assertEqual((self.status(p).state, self.status(p).display_name), (CANCELLED, b''))

    def test_steam_specific_artwork_candidates_and_public_cdn_path(self):
        p = self.create()
        self.sign_in(p)
        self.load_library(p)
        refs = C.create_string_buffer(1024)
        self.assertEqual(self.lib.contract_refs(self.w, self.d.owner, 20, KIND_DETAIL, refs, 1024), 2)
        self.assertEqual(refs.value, b'library_600x900_2x.jpg\nlibrary_600x900.jpg\n')
        self.assertEqual(self.lib.contract_refs(self.w, self.d.owner, 20, KIND_HERO, refs, 1024), 1)
        self.assertEqual(refs.value, b'library_hero.jpg\n')
        size = C.c_size_t()
        self.assertEqual(self.lib.contract_cover(self.w, self.d.owner, 20, C.byref(size)), 0)
        self.assertEqual(self.lib.fake_http_path(), b'/store_item_assets/steam/apps/20/library_600x900.jpg')


class FakeProviderContractTests(ProviderContract, unittest.TestCase):
    DRIVER = FakeDriver

    def test_fake_specific_library_over_the_limit_is_refused_untouched(self):
        p = self.create()
        self.sign_in(p)
        self.lib.fake_provider_games(MAX_GAMES + 1)
        rc, ids, count, tagged, untouched = self.load_library_unprepared(p)
        self.assertLess(rc, 0)
        self.assertTrue(untouched)
        self.lib.fake_provider_games(MAX_GAMES)
        out = (C.c_uint32 * 1)()
        c, t, u = C.c_uint(), C.c_int(), C.c_int()
        self.assertEqual(self.lib.contract_library(self.w, p, out, 1, C.byref(c), C.byref(t), C.byref(u)), 0)
        self.assertEqual((c.value, t.value), (MAX_GAMES, 1))


class GameIdTests(unittest.TestCase):
    """Identity: provider in the top 4 bits; Steam keeps every name (DESIGN_H 1.2)."""

    @classmethod
    def setUpClass(cls):
        cls.lib = library()

    def stem(self, id):
        out = C.create_string_buffer(32)
        rc = self.lib.contract_game_id_stem(id, out, 32)
        return out.value.decode() if rc >= 0 else None

    def parse(self, name):
        id = C.c_uint32()
        n = self.lib.contract_game_id_parse(name.encode(), C.byref(id))
        return (n, id.value) if n else (0, None)

    def test_stems_and_parsing_round_trip(self):
        cases = {gid(STEAM, 440): 'steam-440', gid(EPIC, 7): 'epic-7', gid(GOG, 1): 'gog-1', gid(LOCAL, 0x0fffffff): 'local-268435455'}
        for id, name in cases.items():
            with self.subTest(name=name):
                self.assertEqual(self.stem(id), name)
                self.assertEqual(self.parse(name), (len(name), id))
                self.assertEqual(self.parse(name + '.profile'), (len(name), id))
        self.assertEqual(440, gid(STEAM, 440))   # a Steam AppID is its own game id
        for id in [0, gid(EPIC, 0), gid(4, 1), gid(15, 99), 0xffffffff]:
            self.assertIsNone(self.stem(id), hex(id))
            self.assertFalse(self.lib.contract_game_id_valid(id))
        for name in ['steam-0', 'steam-012', 'steam-268435456', 'steam-', 'steamx-1', 'other-5', 'epic5', '', 'steam-99999999999999999999']:
            self.assertEqual(self.parse(name), (0, None), name)
        tiny = C.create_string_buffer(8)
        self.assertEqual(self.lib.contract_game_id_stem(gid(EPIC, 123456), tiny, 8), -1)
        self.assertEqual(tiny.value, b'')

    def test_steam_paths_are_unchanged_and_other_providers_get_their_prefix(self):
        with tempfile.TemporaryDirectory() as d:
            roots = [os.fsencode(Path(d) / n) for n in ('legacy', 'data', 'homebrew', 'prospero', 'app0')]
            self.lib.app_paths_set_roots_for_test(*roots)
            out = C.create_string_buffer(1024)
            pw = (Path(d) / 'prospero').as_posix()
            legacy = (Path(d) / 'legacy').as_posix()
            # APP_PATH_GAME_PROFILE=2, APP_PATH_GAME=8, APP_PATH_PW_PROFILE=11, APP_PATH_PW_PREFIX=15
            # (stems unchanged; the app folder is ps5pcgamelauncher since item 67, docs/REBRAND.md)
            expected = {
                (2, 220, None): f'{legacy}/profiles/steam-220.bin', (8, 220, b'/data'): '/data/ps5pcgamelauncher/games/steam-220',
                (11, 220, None): f'{pw}/profiles/steam-220.profile', (15, 220, None): f'{pw}/prefixes/steam-220',
                (2, gid(EPIC, 7), None): f'{legacy}/profiles/epic-7.bin', (8, gid(EPIC, 7), b'/mnt/usb0'): '/mnt/usb0/ps5pcgamelauncher/games/epic-7',
                (11, gid(EPIC, 7), None): f'{pw}/profiles/epic-7.profile', (15, gid(GOG, 3), None): f'{pw}/prefixes/gog-3'}
            for (which, id, arg), path in expected.items():
                with self.subTest(path=path):
                    self.assertEqual(self.lib.app_paths_build(which, id, arg, out, 1024), 0)
                    self.assertEqual(out.value.decode(), path)
            for id in [0, gid(4, 1), gid(EPIC, 0)]:
                self.assertEqual(self.lib.app_paths_build(8, id, b'/data', out, 1024), -1)
                self.assertEqual(out.value, b'')


class SessionStoreTests(unittest.TestCase):
    """Per-provider session store: separate files, keys and records; Steam's format unchanged."""

    @classmethod
    def setUpClass(cls):
        cls.lib = library()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.dir.chmod(0o700)
        self.path = os.fsencode(self.dir)

    def load(self, provider, capacity=8192):
        buf = C.create_string_buffer(capacity)
        size = C.c_size_t()
        rc = self.lib.session_store_load(self.path, provider, buf, capacity, C.byref(size))
        return rc, buf.raw[:size.value]

    def test_providers_are_isolated_and_steam_keeps_its_record(self):
        self.assertEqual(self.lib.steam_session_store_save(self.path, b'steam-token'), 0)
        secret = b'epic\0binary\xffrecord'
        self.assertEqual(self.lib.session_store_save(self.path, EPIC, secret, len(secret)), 0)
        self.assertEqual(self.lib.session_store_save(self.path, GOG, b'gog', 3), 0)
        names = sorted(p.name for p in self.dir.iterdir() if not p.name.endswith('.lock'))
        self.assertEqual(names, ['epic-session.bin', 'epic-session.key', 'gog-session.bin', 'gog-session.key', 'steam-session.bin', 'steam-session.key'])
        self.assertEqual((self.dir / 'steam-session.bin').read_bytes()[:8], b'PS5SESS1')
        self.assertEqual((self.dir / 'epic-session.bin').read_bytes()[:8], b'PS5EPIC1')
        self.assertEqual(self.load(STEAM), (0, b'steam-token'))
        self.assertEqual(self.load(EPIC), (0, secret))
        self.assertEqual(self.load(GOG), (0, b'gog'))
        out = C.create_string_buffer(8193)
        self.assertEqual(self.lib.steam_session_store_load(self.path, out), 0)
        self.assertEqual(out.value, b'steam-token')
        # A record moved to another provider's name fails authentication (own key per provider).
        (self.dir / 'gog-session.bin').write_bytes((self.dir / 'steam-session.bin').read_bytes())
        self.assertEqual(self.load(GOG), (-1, b''))
        # Logout of one provider leaves the others signed in.
        self.assertEqual(self.lib.session_store_begin_logout(self.path, EPIC), 0)
        self.assertEqual(self.lib.session_store_clear_credentials(self.path, EPIC), 0)
        self.assertEqual(self.load(EPIC)[0], 2)
        self.assertEqual(self.load(STEAM), (0, b'steam-token'))
        self.assertEqual(self.lib.session_store_finish_logout(self.path, EPIC), 0)
        self.assertEqual(self.load(EPIC)[0], 1)

    def test_limits_and_unknown_providers(self):
        self.assertEqual(self.lib.session_store_save(self.path, LOCAL, b'x', 1), -1)
        self.assertEqual(self.lib.session_store_save(self.path, 9, b'x', 1), -1)
        self.assertEqual(self.load(LOCAL)[0], -1)
        self.assertEqual(self.lib.session_store_save(self.path, GOG, b'', 0), -1)
        big = b'a' * 8193
        self.assertEqual(self.lib.session_store_save(self.path, GOG, big, len(big)), -1)
        self.assertEqual(self.lib.session_store_save(self.path, GOG, big, 8192), 0)
        self.assertEqual(self.load(GOG, capacity=100), (-1, b''))   # larger than the caller's buffer
        self.assertEqual(self.load(GOG), (0, big[:8192]))
        self.assertEqual(list(p.name for p in self.dir.iterdir() if p.name.startswith(('steam', 'epic'))), [])


# ---- GOG table (provider_gog.c): the parts of the contract that need no network; the signed-in path (LAN page login,
# library, artwork of the owner's own games) runs end to end against a fake TLS GOG in tests/test_gog_account.py ----
GOG_LIB = None


def gog_library():
    global GOG_LIB
    if GOG_LIB is None:
        source, archive = network_deps.build(host=True)
        out = Path(library_tmp()) / 'provider_contract_gog.dylib'
        files = ['provider.c', 'provider_gog.c', 'gog_auth.c', 'gog_library.c', 'html_text.c', 'gog_json.c', 'lan_paste.c', 'steam_transport.c', 'session_store.c',
                 'memory_budget.c', 'net_platform.c', 'tls_platform.c', 'private_store.c', 'settings_platform.c', 'contract_json.c', 'steam_wire.c',
                 'i18n.c', 'i18n_plural.c']
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-dynamiclib', '-DPROVIDER_TEST', '-DLAN_PASTE_TEST',
                        '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(ROOT / 'tests/provider_contract_gog.c'), *[str(ROOT / 'src' / f) for f in files], str(archive), '-o', str(out)], check=True)
        lib = C.CDLL(str(out)); P = C.c_void_p
        for name, args, res in [('gog_contract_id', [], C.c_int), ('gog_contract_key', [], C.c_char_p), ('gog_contract_label', [], C.c_char_p),
                                ('gog_contract_register', [], C.c_int), ('gog_contract_register_impostor', [], C.c_int),
                                ('gog_contract_lookup_matches', [C.c_uint32], C.c_int), ('gog_contract_registry_reset', [], None), ('gog_contract_lan', [], None),
                                ('gog_contract_create', [C.c_char_p], P), ('gog_contract_destroy', [P], None), ('gog_contract_begin', [P], C.c_int),
                                ('gog_contract_poll', [P], C.c_int), ('gog_contract_cancel', [P], None), ('gog_contract_restore', [P], C.c_int),
                                ('gog_contract_logout', [P], C.c_int), ('gog_contract_finish_logout', [P], C.c_int),
                                ('gog_contract_status', [P, C.POINTER(Status)], None), ('gog_contract_library_untouched', [P], C.c_int),
                                ('gog_contract_known', [C.c_char_p, C.c_uint32], C.c_int), ('gog_contract_cover', [C.c_char_p, C.c_uint32], C.c_int),
                                ('gog_contract_asset', [C.c_uint32, C.c_char_p], C.c_int), ('gog_contract_refs', [C.c_char_p, C.c_uint32, C.c_int], C.c_uint),
                                ('gog_contract_save_session', [C.c_char_p, C.c_char_p], C.c_int), ('gog_contract_memory', [], C.c_ulonglong)]:
            fn = getattr(lib, name); fn.argtypes = args; fn.restype = res
        GOG_LIB = lib
    return GOG_LIB


_GOG_TMP = None


def library_tmp():
    global _GOG_TMP
    if _GOG_TMP is None: _GOG_TMP = tempfile.mkdtemp()
    return _GOG_TMP


class GogProviderContractTests(unittest.TestCase):
    USER = b'48628349957132247'

    def setUp(self):
        self.lib = gog_library(); self.lib.gog_contract_registry_reset(); self.lib.gog_contract_lan()
        self.tmp = tempfile.TemporaryDirectory(); self.root = Path(self.tmp.name); os.chmod(self.root, 0o700); self.made = []

    def tearDown(self):
        for p in self.made: self.lib.gog_contract_destroy(p)
        self.tmp.cleanup(); self.lib.gog_contract_registry_reset()
        self.assertEqual(self.lib.gog_contract_memory(), 0)

    def create(self, store=True):
        p = self.lib.gog_contract_create(str(self.root).encode() if store else None); self.assertTrue(p); self.made.append(p); return p

    def status(self, p): s = Status(); self.lib.gog_contract_status(p, C.byref(s)); return s

    def files(self): return sorted(f.name for f in self.root.iterdir() if not f.name.endswith('.lock'))

    def test_identity_and_registry(self):
        self.assertEqual((self.lib.gog_contract_id(), self.lib.gog_contract_key(), self.lib.gog_contract_label()), (GOG, b'gog', b'GOG'))
        self.assertEqual(self.lib.gog_contract_register(), 0); self.assertEqual(self.lib.gog_contract_register(), 0)
        self.assertEqual(self.lib.gog_contract_register_impostor(), -17)
        self.assertTrue(self.lib.gog_contract_lookup_matches(gid(GOG, 1)))
        self.assertFalse(self.lib.gog_contract_lookup_matches(gid(EPIC, 1))); self.assertFalse(self.lib.gog_contract_lookup_matches(gid(GOG, 0)))

    def test_signed_out_instance_refuses_library_and_artwork(self):
        p = self.create(); s = self.status(p)
        self.assertEqual((s.state, s.qr, s.owner, s.storage), (SIGNED_OUT, b'', b'', STORE_EMPTY))
        self.assertEqual(self.status(self.create(store=False)).storage, STORE_RAM)
        self.assertTrue(self.lib.gog_contract_library_untouched(p))
        for other in (STEAM, EPIC, LOCAL, GOG):
            self.assertEqual(self.lib.gog_contract_known(self.USER, gid(other, 1)), 0)
            self.assertEqual(self.lib.gog_contract_cover(self.USER, gid(other, 1)), PROTOCOL)
            self.assertEqual(self.lib.gog_contract_asset(gid(other, 1), b'logo'), PROTOCOL)
            self.assertEqual(self.lib.gog_contract_refs(self.USER, gid(other, 1), KIND_HERO), 0)
        self.assertEqual(self.lib.gog_contract_asset(gid(GOG, 1), b'cover.png'), NOT_FOUND)   # another provider's asset name

    def test_login_publishes_the_lan_page_and_cancel_closes_it(self):
        p = self.create()
        self.assertEqual(self.lib.gog_contract_begin(p), 0)
        s = self.status(p)
        self.assertEqual(s.state, WAITING); self.assertRegex(s.qr.decode(), r'^http://127\.0\.0\.1:\d+/g/[A-Z2-7]{26}$')
        self.assertGreater(s.expires_at, time.time() + 500); self.assertEqual((s.owner, s.user_code), (b'', b''))
        port = int(s.qr.decode().split(':')[2].split('/')[0])
        socket_ok = __import__('socket').create_connection(('127.0.0.1', port), timeout=2); socket_ok.close()
        self.assertEqual(self.lib.gog_contract_poll(p), 0); self.assertEqual(self.status(p).state, WAITING)
        self.lib.gog_contract_cancel(p)
        s = self.status(p); self.assertEqual((s.state, s.qr), (CANCELLED, b''))
        with self.assertRaises(OSError): __import__('socket').create_connection(('127.0.0.1', port), timeout=1).close()

    def test_saved_session_restores_and_logout_fences_until_finished(self):
        self.assertEqual(self.lib.gog_contract_save_session(str(self.root).encode(), self.USER), 0)
        self.assertEqual(self.files(), ['gog-session.bin', 'gog-session.key'])
        for name in self.files(): self.assertNotIn(b'ref.contract', (self.root / name).read_bytes())
        p = self.create(); self.assertEqual(self.lib.gog_contract_restore(p), 0)
        s = self.status(p); self.assertEqual((s.state, s.owner, s.display_name, s.storage), (RECONNECTING, self.USER, b'Gracz', STORE_SAVED))
        self.assertEqual(self.lib.gog_contract_logout(p), 0)
        s = self.status(p); self.assertEqual((s.state, s.owner, s.storage), (SIGNED_OUT, b'', STORE_PENDING))
        self.assertEqual(self.files(), ['gog-logout.pending'])
        self.assertEqual(self.lib.gog_contract_restore(self.create()), 1)
        self.assertEqual(self.lib.gog_contract_finish_logout(p), 0); self.assertEqual(self.files(), [])
        q = self.create(); self.assertEqual(self.lib.gog_contract_restore(q), 0); self.assertEqual(self.status(q).state, SIGNED_OUT)


if __name__ == '__main__':
    unittest.main()
