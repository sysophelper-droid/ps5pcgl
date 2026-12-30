"""Launch pipeline end to end (src/game_launch.c, integration step 2; docs/GAME_LAUNCH.md section 2).

The harness links the real modules (app_paths, install_store, pe_image, steamstub, game_profile,
steamworks_layer, runtime_prospero, runtime_launch, psfwd_tile, smp_client) and fakes only the
services: download manager (game folder, appinfo with DLC ownership), catalog licence, the
console launch backend and 127.0.0.1 (ShadowMountPlus absent). Games are synthetic PE files from
tests/make_test_pe.py (with and without SteamStub), the runtime is a manifest-checked folder with
gbe stand-ins, the prefix template a hashed tree. Every generated .profile goes through the pinned
prospero-win v0.2.0 parser. Happy path, every failure step, cancel, the session return (journal,
session log, return argv) and the post-session profile update, the download manager release hook
and Home tiles. ASan + UBSan; managed memory returns to 0 and diagnostic codes stay in range."""
import hashlib
import errno
import json
import re
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tests'))
import make_test_pe  # noqa: E402
from tests.test_runtime_prospero import VERSION as PRIVATE_RUNTIME, fork_parsers, build_contract  # noqa: E402

ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SOURCES = ['game_launch.c', 'local_batch.c', 'gog_task.c', 'cef_proxy.c', 'i18n.c', 'i18n_plural.c', 'app_paths.c', 'install_store.c', 'storage_targets.c', 'pe_image.c', 'steamstub.c', 'game_profile.c',
           'steamworks_layer.c', 'runtime_prospero.c', 'runtime_launch.c', 'psfwd_tile.c', 'smp_client.c', 'lapy_client.c',
           'net_platform.c', 'private_store.c', 'settings_platform.c', 'memory_budget.c',
           'epic_store.c', 'epic_games.c', 'epic_launch.c',   # Epic games: stored manifests, install facts, command line
           'epic_playtime.c', 'contract_json.c', 'steam_presence.c',
           'local_games.c', 'gog_launch.c', 'gog_playtime.c', 'game_data.c', 'game_fixes.c', 'dxvk_select.c', 'remedy_games.c',
           'physx_redist.c', 'vc_redist.c', 'gog_script.c', 'gog_json.c', 'd3dx_native.c', 'session_reason.c', 'session_state.c', 'redist_pool.c', 'prefix_reset.c', 'cab_view.c', 'dotnet_heap.c', 'install_script.c', 'msi_package.c', 'burn_bundle.c', 'redist_install.c', 'steam_vdf.c', 'steam_wire.c', 'steam_artwork.c', 'mspack_cabd.c', 'mspack_lzxd.c', 'mspack_mszipd.c', 'mspack_qtmd.c', 'mspack_system.c']   # docs/PHYSX.md   # local games: bounded walk of the folder (docs/LOCAL_GAMES.md)   # + Steam presence payload request (docs/PLAYTIME.md)   # Epic playtime queue (cJSON through contract_json.c)
# Steam Input map for gbe (PEERS 33, night 2026-11-16/17): steamworks_layer.c links src/steam_input.c once that module exists.
SOURCES += ['steam_input.c'] if (ROOT / 'src/steam_input.c').exists() else []
APPID, VERSION, STEAMID = 220, '0.2.0-ps5steam1', 76561198000000001
LOCAL_ID = (3 << 28) | 5   # local game id (provider 3)
EPIC_ID, EXCHANGE = (1 << 28) | 7, 'abcdefabcdefabcdefabcdefabcdef12'   # Epic game id (provider 1), a 32-char exchange code
E = dict(UNAVAILABLE=1, RUNTIME_MISSING=2, RUNTIME_DAMAGED=3, NO_DATA=4, NOT_INSTALLED=5, BUSY=6, LICENSE=7, OFFLINE=8, EXECUTABLE=9,
         UNSUPPORTED=10, DRM=11, STEAMWORKS=12, PREFIX=13, SPACE=14, PROFILE=15, LIBRARY_FULL=16, REFUSED=17, CANCELLED=18, FAILED=19)
STAGE = dict(RUNTIME=1, INSTALL=2, LICENSE=3, EXECUTABLE=4, DRM=5, STEAMWORKS=6, PREFIX=7, PROFILE=8, START=9)
DRM_STEAMWORKS, DRM_STEAMSTUB, DRM_UNWRAPPED, DRM_UNSUPPORTED = 2, 3, 4, 5
COMPAT_UNKNOWN, COMPAT_WORKS, COMPAT_ISSUES, COMPAT_UNSUPPORTED = range(4)
PW_OK = 0


def pe_stub(arch, extra):
    """Minimal PE header for steam_api DLL stand-ins (as tests/test_steamworks_layer.py)."""
    b = bytearray(0x200)
    b[0:2] = b'MZ'
    struct.pack_into('<I', b, 0x3c, 0x80)
    b[0x80:0x84] = b'PE\0\0'
    struct.pack_into('<H', b, 0x84, 0x14c if arch == 32 else 0x8664)
    struct.pack_into('<H', b, 0x80 + 24, 0x10b if arch == 32 else 0x20b)
    return bytes(b) + extra


def valve_stub(arch, extra=b''):
    """steam_api stand-in with a certificate table (data directory 4) naming Valve, as Valve's signed library has."""
    b = bytearray(pe_stub(arch, extra))
    struct.pack_into('<H', b, 0x80 + 20, 0xE0 if arch == 32 else 0xF0)
    opt = 0x80 + 24
    struct.pack_into('<I', b, opt + (92 if arch == 32 else 108), 16)
    blob = b'\0' * 8 + b'0 DER Valve Corp. Code Signing' + b'\0' * 2
    struct.pack_into('<II', b, opt + (96 if arch == 32 else 112) + 32, len(b), len(blob))
    return bytes(b) + blob


STEAM_INPUT_MANIFEST = '"Action Manifest" { "configurations" { "controller_xboxone" { "0" { "path" "cfg\\xbox.vdf" } } } }\n'
STEAM_INPUT_CONFIG = ('"controller_mappings" { "actions" { "InGame" { "Button" { "Jump" "#J" } } } '
                      '"group" { "id" "0" "mode" "four_buttons" "inputs" { "button_a" { "activators" { "Full_Press" { "bindings" '
                      '{ "binding" "game_action InGame Jump, Jump" } } } } } } '
                      '"group" { "id" "1" "mode" "joystick_move" "gameactions" { "InGame" "Move" } } '
                      '"preset" { "id" "0" "name" "InGame" "group_source_bindings" { "0" "button_diamond active" "1" "joystick active" } } }\n')


def manifest(files, version=VERSION, caps=None):
    doc = {'version': version, 'files': [{'path': p, 'sha256': hashlib.sha256(d).hexdigest(), 'exec': e, 'size': len(d)}
                                         for p, (d, e) in files.items()]}
    if caps is not None:
        doc['capabilities'] = caps
    return json.dumps(doc, indent=1)


def report_line(profile, time):
    return f'PW_REPORT/1 build=644e32e profile={profile} cycle=0 pid=77 time={time}\n'


def rec(n, text):
    return f'REC seq={n} t=12.000000001 {text}\n'


CLEAN_LOG = (rec(1, 'PW_WINE64 loading done by=frame spinner_steps=3') + rec(2, 'PW_WINE64 alive tick=5 sink_calls=10 frames_put=300 shown=299 x=1') +
             rec(3, 'PW_WINE64 exit sink_calls=12') + rec(4, 'PW_WINE64 session_end reason=wine-exit'))
CRASH_LOG = rec(1, 'PW_WINE64 loading done by=frame spinner_steps=1') + 'PW_WINE64 fault signal=0x000000000000000b addr=0x0 rip=0x1\n'
EARLY_EXIT_LOG = rec(1, 'PW_WINE64 exit sink_calls=0') + rec(2, 'PW_WINE64 session_end reason=wine-exit')
CHANGE_EXECUTABLE, CHANGE_ARGUMENTS, CHANGE_WORKDIR, CHANGE_EPIC_ARGS = 1, 2, 4, 8


class GameLaunchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        build = Path(cls.tmp.name)
        cls.bin = build / 'game_launch'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-pthread', '-DAPP_PATHS_TEST', '-DGAME_FIXES_TEST', '-DGAME_LAUNCH_TEST', '-I', str(ROOT / 'src'),
                        '-I', str(ROOT / '.toolchain/mbedtls-3.6.7/include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        '-idirafter', str(ROOT / 'third_party/libmspack/mspack'),
                        str(ROOT / 'tests/game_launch_harness.c'), *[str(ROOT / 'src' / s) for s in SOURCES],
                        str(ROOT / '.toolchain/tls/host/libmbedtls.a'), '-o', str(cls.bin)], check=True)
        parsers = ROOT / 'third_party/prospero-win-parsers/src'
        cls.contract_bin = build / 'contract'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-I', str(parsers),
                        str(ROOT / 'tests/prospero_contract.c'), *map(str, sorted(parsers.glob('*.c'))), '-o', str(cls.contract_bin)], check=True)
        cls.fork_contract_bin = build / 'fork-contract'
        build_contract(cls.fork_contract_bin, fork_parsers(build), sanitize=False)
        # The parser of runtime 0.2.0-ps5steam.5 (fork patches up to 0020, no mouse_x1/x2 / mouse_wheel_*).
        cls.contract05_bin = build / 'contract-05'
        build_contract(cls.contract05_bin, fork_parsers(build, last=20, name='fork-05'), sanitize=False)
        cls.exes = {}
        for stub, appid in [('none', APPID), ('3.1', APPID), ('3.1', 999), ('2.1', APPID), ('2.1ok', APPID), ('2.0ok', APPID)]:
            out = build / f'game-{stub}-{appid}.exe'
            pe = make_test_pe.make_game(arch=64 if not stub.startswith('2.') else 32, tls=True)
            if stub == '3.1':
                make_test_pe.wrap_v3(pe, stub, appid=appid)
            elif stub == '2.1':   # a 2.1 start that names no header: detected, removal refused
                make_test_pe.wrap_v2(pe, stub, appid=appid)
            elif stub == '2.1ok':
                make_test_pe.wrap_v21(pe, appid=appid)
            elif stub == '2.0ok':
                make_test_pe.wrap_v20(pe, appid=appid)
            out.write_bytes(pe.build())
            cls.exes[(stub, appid)] = out.read_bytes()
        # No Direct3D 8+ imports (DirectDraw loaded from a bundled wrapper, as Kao 2000).
        cls.exes[('ddraw', APPID)] = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "steam_api.dll"), tls=True).build()
        # Unity: a stub .exe without graphics imports; UnityPlayer.dll beside it imports d3d11.
        cls.exes[('unity', APPID)] = make_test_pe.make_game(arch=64, imports=("kernel32.dll",), tls=True).build()
        cls.unity_player = make_test_pe.make_game(arch=64, imports=("kernel32.dll", "d3d11.dll", "dxgi.dll"), tls=True).build()
        # Engines told by the files beside the program (Playden's game_probe): an OpenGL program (Godot), an XNA game on .NET.
        cls.exes[('opengl', APPID)] = make_test_pe.make_game(arch=64, imports=("kernel32.dll", "opengl32.dll"), tls=True).build()
        # Denuvo (Planet Coaster, Midnight Suns): .xtext, .xcode and .srdata together.
        denuvo = make_test_pe.make_game(arch=64, imports=("kernel32.dll", "d3d11.dll", "steam_api64.dll"), tls=True)
        for name in ('.xtext', '.xcode', '.srdata'):
            denuvo.add(name, 0x200, make_test_pe.TEXT_CHARS)
        cls.exes[('denuvo', APPID)] = denuvo.build()
        cls.exes[('xna', APPID)] = make_test_pe.make_game(arch=32, imports=("mscoree.dll",), clr=True).build() + b'\0Microsoft.Xna.Framework.Game\0'
        # Night 2026-11-16 engine rules (PEERS A20/A22): XNA's name alone (Borderlands 2's launcher reads the pad through
        # Microsoft.Xna.Framework.Input), a plain .NET program (FNA/MonoGame beside it), SIL (FTL), Watcom (Fallout).
        cls.exes[('xna_input', APPID)] = make_test_pe.make_game(arch=32, imports=("mscoree.dll",), clr=True).build() + \
            b'\0Microsoft.Xna.Framework\0Microsoft.Xna.Framework.Input\0'
        cls.exes[('dotnet', APPID)] = make_test_pe.make_game(arch=32, imports=("mscoree.dll",), clr=True).build()
        cls.exes[('sil', APPID)] = make_test_pe.make_game(arch=32, imports=("kernel32.dll",), tls=True).build() + b'\0SIL_WINDOWS_USE_D3D\0'
        cls.exes[('sil_mixed', APPID)] = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "d3d11.dll", "opengl32.dll"), tls=True).build() + \
            b'\0sil_windows_use_vsync\0'
        cls.exes[('mixed', APPID)] = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "d3d11.dll", "opengl32.dll"), tls=True).build()
        watcom = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "ddraw.dll"), tls=True)
        watcom.add('BEGTEXT', 0x200, make_test_pe.TEXT_CHARS)
        cls.exes[('watcom', APPID)] = watcom.build()
        watcom64 = make_test_pe.make_game(arch=64, imports=("kernel32.dll",), tls=True)
        watcom64.add('DGROUP', 0x200, make_test_pe.TEXT_CHARS)
        cls.exes[('watcom64', APPID)] = watcom64.build()
        cls.exes[('d3d9_32', APPID)] = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "d3d9.dll"), tls=True).build()
        # Night 2026-11-16/17 (console, ARMA: Cold War Assault Remastered, PoseidonGame.exe): SDL + OpenGL, 64- and 32-bit; a
        # statically linked SDL names d3d12.dll (its renderer list) - not a Direct3D 12 game. Controls: OpenGL next to DirectDraw.
        for arch in (64, 32):
            cls.exes[(f'gl_only{arch}', APPID)] = make_test_pe.make_game(arch=arch, imports=("kernel32.dll", "opengl32.dll", "SDL2.dll"),
                                                                        tls=True).build() + b'\0d3d12.dll\0' + 'x\0D3D12.dll\0'.encode('utf-16-le')
        cls.exes[('gl_ddraw', APPID)] = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "ddraw.dll", "opengl32.dll"), tls=True).build()
        # Verifies steam_api.dll's signature (DiRT Rally): Steamworks layer in steamclient mode.
        # Direct3D 12: imported alone, next to Direct3D 11, loaded by name only (LoadLibrary string); statically linked SDL3.
        cls.exes[('d3d12', APPID)] = make_test_pe.make_game(arch=64, imports=("kernel32.dll", "d3d12.dll", "dxgi.dll", "steam_api64.dll"), tls=True).build()
        cls.exes[('d3d12_11', APPID)] = make_test_pe.make_game(arch=64, imports=("kernel32.dll", "d3d11.dll", "d3d12.dll", "dxgi.dll",
                                                                                  "steam_api64.dll"), tls=True).build()
        cls.exes[('d3d12_dyn', APPID)] = make_test_pe.make_game(arch=64, imports=("kernel32.dll", "steam_api64.dll"), tls=True).build() + \
            'x\0D3D12.dll\0'.encode('utf-16-le')
        cls.exes[('sdl_static', APPID)] = make_test_pe.make_game(arch=64, tls=True).build() + b'\0SDL_JOYSTICK_HIDAPI_PS5\0'
        # Quantic Dream's engine (Beyond: Two Souls): the RTTI name of its Steam Input class and its action set.
        qd = make_test_pe.make_game(arch=64, imports=("kernel32.dll", "d3d11.dll", "dxgi.dll", "steam_api64.dll"), tls=True).build()
        cls.exes[('qd', APPID)] = qd + b'\0.?AVINPUT_API_STEAM@KINPUT@QDT@@\0\0GamepadSetting\0'
        cls.exes[('qd_noset', APPID)] = qd + b'\0.?AVINPUT_API_STEAM@KINPUT@QDT@@\0'
        # Shadowgrounds (Steam 2006 build): a packed 32-bit program importing only kernel32; its engine DLL beside it imports d3d9.
        cls.exes[('packed32', APPID)] = make_test_pe.make_game(arch=32, imports=("kernel32.dll",), tls=True).build()
        cls.engine_d3d9 = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "d3d9.dll"), dll=True).build()
        cls.engine_plain = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "user32.dll"), dll=True).build()
        cls.exes[('plain32', APPID)] = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll",
                                                                                 "winmm.dll", "ole32.dll"), tls=True).build()
        cls.exes[('sig', APPID)] = make_test_pe.make_game(arch=32, imports=("kernel32.dll", "d3d11.dll", "WINTRUST.dll:WinVerifyTrust",
                                                                             "steam_api.dll"), tls=True).build()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0']:
            (self.work / d).mkdir()
        self.private = self.work / 'data/ps5steam'
        self.game = self.private / 'games' / f'steam-{APPID}'
        self.emu64 = pe_stub(64, b'gbe_fork 64\0GSE Saves\0' + bytes(range(256)) * 8)
        self.orig64 = pe_stub(64, b'\0SteamClient017\0SteamUser021\0SteamUtils010\0' + os.urandom(9000))

    def tearDown(self):
        shutil.rmtree(self.work, ignore_errors=True)

    # ---- fixtures -------------------------------------------------------------------------
    def h(self, cmd, *args, **opts):
        words = [*map(str, args), *[f'{k}={v}' for k, v in opts.items()]]
        out = subprocess.run([str(self.bin), str(self.work), cmd, *words], capture_output=True, env=ENV, timeout=120)
        self.assertEqual(out.returncode, 0, out.stderr.decode(errors='replace')[-4000:])
        self.assertNotIn(b'runtime error', out.stderr)
        r = json.loads(out.stdout)
        self.assertEqual(r['managed_end'], 0, r)
        self.assertEqual(r['diag_bad'], 0, r)
        return r

    def runtime(self, caps=('return', 'exit'), gbe=True, version=VERSION, template=True, damage=None, client=False, template_extra=None):
        rt = self.work / 'homebrew/PPSA99995'
        files = {'eboot.bin': (b'E' * 4000, True), 'sce_module/libc.prx': (b'L' * 3000, True)}
        if gbe:
            files['steamworks/steam_api64.dll'] = (self.emu64, False)
            files['steamworks/steam_api.dll'] = (pe_stub(32, b'gbe_fork 32\0GSE Saves\0' + bytes(range(256)) * 4), False)
        if gbe and client:   # gbe's experimental steamclient (runtime bundles since the DiRT Rally fix)
            self.sc32 = pe_stub(32, b'steamclient 32\0GSE Saves\0' + bytes(range(256)) * 3)
            files['steamworks/steamclient.dll'] = (self.sc32, False)
            files['steamworks/steamclient64.dll'] = (pe_stub(64, b'steamclient 64\0GSE Saves\0'), False)
            files['steamworks/GameOverlayRenderer.dll'] = (pe_stub(32, b'overlay 32'), False)
            files['steamworks/GameOverlayRenderer64.dll'] = (pe_stub(64, b'overlay 64'), False)
        for p, (d, e) in files.items():
            f = rt / p
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(d)
            os.chmod(f, 0o755 if e else 0o644)
        # The manifest under its version family's name (docs/REBRAND.md; runtime_check counts no other).
        name = 'ps5pcgl-runtime.json' if '-ps5pcgl.' in version else 'ps5steam-runtime.json'
        (rt / name).write_text(manifest(files, version, list(caps)))
        other = rt / ({'ps5pcgl-runtime.json', 'ps5steam-runtime.json'} - {name}).pop()
        if other.exists():
            other.unlink()   # another family's runtime before: retired by runtime_deploy.py
        if damage:
            (rt / damage).write_bytes(b'short')
        if template:
            t = self.work / 'data/ps5steam-runtime/runtime/template' / version  # shared bundle (APP_PATHS_SHARED_SUFFIX)
            tfiles = {'drive_c/windows/system32/kernel32.dll': b'K' * 5000, 'drive_c/Program Files (x86)/Steam/readme.txt': b'r',
                      'drive_c/users/prospero/Documents/x.txt': b'd', 'system.reg': b'REGEDIT4\n', **(template_extra or {})}
            for p, d in tfiles.items():
                f = t / p
                f.parent.mkdir(parents=True, exist_ok=True)
                f.write_bytes(d)
            (t / 'template.json').write_text(manifest({p: (d, False) for p, d in tfiles.items()}, version))
            self.template = t
        return rt

    def install(self, stub='none', stub_appid=APPID, dll=True, exe=True, record=True, extra=()):
        self.game.mkdir(parents=True, exist_ok=True)
        names = []
        for name in extra:   # a name (placeholder content) or (name, content)
            name, data = name if isinstance(name, tuple) else (name, b'MZ wrapper')
            (self.game / name).parent.mkdir(parents=True, exist_ok=True)
            (self.game / name).write_bytes(data)
            names.append(name)
        if exe:
            (self.game / 'bin').mkdir(exist_ok=True)
            (self.game / 'bin/Game.exe').write_bytes(self.exes[(stub, stub_appid)])
            names.append('bin/Game.exe')
        if dll:
            (self.game / 'bin').mkdir(exist_ok=True)
            (self.game / 'bin/steam_api64.dll').write_bytes(self.orig64)
            names.append('bin/steam_api64.dll')
        (self.game / 'data').mkdir(exist_ok=True)
        (self.game / 'data/level.pak').write_bytes(b'P' * 1000)
        names.append('data/level.pak')
        if record:
            self.assertEqual(self.h('record', self.game, *names)['rc'], 0)

    def run_launch(self, cmd='prepare', **opts):
        base = dict(game=self.game, exe='bin\\Game.exe', args='-windowed', name='Gra Testowa', dlc=9001)
        base.update(opts)
        return self.h(cmd, **base)

    def profile_text(self, appid=APPID):
        return (self.work / f'prospero/profiles/steam-{appid}.profile').read_text()

    def contract(self, kind, path, *extra, fork=False, v05=False):
        tool = self.contract05_bin if v05 else self.fork_contract_bin if fork else self.contract_bin
        out = subprocess.run([str(tool), kind, str(path), *map(str, extra)],
                             capture_output=True, env=ENV, timeout=60)
        self.assertEqual(out.returncode, 0, out.stderr.decode(errors='replace'))
        return json.loads(out.stdout.decode('utf-8', 'replace'))

    def assert_failed(self, r, error, stage, reason=None):
        p = r['prepare']
        self.assertEqual((p['rc'], p['error'], p['stage']), (-1, error, stage), r)
        self.assertEqual(r['failed_code'], 800 + stage)
        self.assertEqual(r['failed_error'], error)
        if reason is not None:
            self.assertIn(reason, p['reason'])
        # The detail travels as a code (reason_code); its built-in Polish text is the deprecated reason field.
        self.assertTrue(p['reason_pl'].startswith(p['reason']), p)
        self.assertEqual(bool(p['reason_en']), bool(p['reason']), p)

    # ---- providers (item 65) -------------------------------------------------------------------
    def test_game_of_another_provider_is_refused_before_any_step(self):
        # Epic/GOG ids carry their provider in the top 4 bits (src/game_id.h); they launch through their provider
        # (DESIGN_H 1.4 step 7), never through the Steam pipeline.
        self.runtime()
        r = self.run_launch(appid=(1 << 28) | 220)
        p = r['prepare']
        self.assertEqual((p['rc'], p['error']), (-1, E['UNAVAILABLE']), r)
        self.assertIn('nie jest jeszcze obsługiwane', p['reason'])
        self.assertFalse((self.work / 'prospero/profiles/steam-220.profile').exists())

    # ---- local games (docs/LOCAL_GAMES.md section 5) ----------------------------------------------
    def local_game(self, name='Moon Lander', exe='Moon Lander.exe', steam_api=False, drive='usb1'):
        game = self.work / 'mnt' / drive / 'Games' / name
        (game / 'data').mkdir(parents=True, exist_ok=True)
        (game / exe).write_bytes(make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d11.dll'), tls=True).build())
        (game / 'data/level.pak').write_bytes(b'P' * 1000)
        if steam_api:
            (game / 'steam_api64.dll').write_bytes(self.orig64)
        return game

    def local_launch(self, cmd='start', **opts):
        base = dict(appid=LOCAL_ID, game=self.local_dir, name='Moon Lander', local=1, local_exe='Moon Lander.exe', steamid=0)
        base.update(opts)
        return self.h(cmd, **base)

    def tree(self, root):
        return {str(p.relative_to(root)): (p.stat().st_mtime_ns, p.read_bytes() if p.is_file() else None) for p in sorted(root.rglob('*'))}

    def test_local_prepare_builds_profile_from_usb_dir(self):
        self.runtime()
        self.local_dir = self.local_game()
        r = self.local_launch(presence=1)
        p, st = r['prepare'], r['start']
        self.assertEqual((p['rc'], p['error'], st['rc'], r['launches']), (0, 0, 0, 1), r)
        self.assertEqual(r['stages'], [1, 2, 3, 4, 5, 6, 7, 8, 9])
        self.assertEqual((p['drm'], p['steamworks'], p['unwrapped'], r['local_prepared']), (1, 0, 0, 0))   # GAME_DRM_NONE, /data-like root
        self.assertEqual(r['presence_calls'], 0)                            # never the Steam presence payload
        self.assertEqual(r['profile']['executable'], 'Moon Lander.exe')
        text = (self.work / 'prospero/profiles/local-5.profile').read_text()
        self.assertIn('id = local-5', text)
        windows = 'Z:' + str(self.local_dir).replace('/', '\\')
        self.assertIn('executable = ' + windows + '\\Moon Lander.exe', text)
        self.assertTrue((self.work / 'prospero/prefixes/local-5').is_dir())
        self.assertTrue(r['argv'].startswith('profile=local-5 '), r['argv'])

    def test_local_prepare_from_extended_storage(self):
        """docs/EXTENDED_STORAGE.md: a game in <M.2>/Games (/mnt/ext1) prepares like one on USB - the profile points at
        Z:\\...\\mnt\\ext1\\..., nothing is written into the game folder."""
        self.runtime()
        self.local_dir = self.local_game(drive='ext1')
        before = self.tree(self.local_dir)
        r = self.local_launch()
        p, st = r['prepare'], r['start']
        self.assertEqual((p['rc'], p['error'], st['rc'], r['launches']), (0, 0, 0, 1), r)
        text = (self.work / 'prospero/profiles/local-5.profile').read_text()
        windows = 'Z:' + str(self.local_dir).replace('/', '\\')
        self.assertIn('\\mnt\\ext1\\Games\\Moon Lander', windows)
        self.assertIn('executable = ' + windows + '\\Moon Lander.exe', text)
        self.assertEqual(self.tree(self.local_dir), before)

    def test_local_profile_override_wins(self):
        self.runtime()
        self.local_dir = self.local_game()
        (self.local_dir / 'bin').mkdir()
        (self.local_dir / 'bin/Other.exe').write_bytes(make_test_pe.make_game(arch=32, imports=('kernel32.dll', 'd3d9.dll')).build())
        self.assertEqual(self.local_launch('override', exe_override='bin/Other.exe')['rc'], 0)
        r = self.local_launch('prepare')
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['profile']['executable'], r['profile']['arch']), ('bin/Other.exe', 32))
        files = self.local_launch('files')
        self.assertEqual(files['rc'], 0, files)
        self.assertEqual(sorted(f['path'] for f in files['files']), ['Moon Lander.exe', 'bin/Other.exe'])
        self.assertEqual({f['path']: f['arch'] for f in files['files']}, {'Moon Lander.exe': 64, 'bin/Other.exe': 32})

    REMEDY = {'CONTROLResonant.exe': ('CONTROLResonant', (1129, 635), 'DXVK_CONFIG=dxgi.maxDeviceMemory=6144'),
              'AlanWake2.exe': ('AlanWake2', (1280, 720), 'VKD3D_DISABLE_EXTENSIONS=VK_EXT_mesh_shader')}
    MEMORY = 'DXVK_CONFIG=dxgi.maxDeviceMemory=6144'

    def remedy_kit(self, core=b'core 1', stock=b'stock core'):
        self.runtime(caps=('return', 'exit', 'child_processes', 'vkd3d', 'vkd3d_env', 'game_locale'),
                     template_extra={'drive_c/windows/system32/d3d12core.dll': stock})
        rt = self.work / 'homebrew/PPSA99995'
        files = rt / 'remedy/d3d12core.dll', rt / 'win/wine/lib/wine/x86_64-unix/libvulkan-remedy.prx'
        for path, data in zip(files, (core, b'driver')):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        return files

    def remedy_prepare(self, exe):
        r = self.local_launch('prepare', local_exe=exe)
        self.assertEqual(r['prepare']['rc'], 0, r)
        text = (self.work / 'prospero/profiles/local-5.profile').read_text()
        return text, [l[6:] for l in text.splitlines() if l.startswith('env = ')]

    def deathloop_kit(self):
        rt = self.runtime(caps=('return','exit','vkd3d','vkd3d_env','game_locale'),version='0.2.0-ps5pcgl.46',
                          template_extra={'drive_c/windows/system32/d3d12core.dll':b'stock'})
        core,driver = rt/'deathloop/d3d12core.dll',rt/'win/wine/lib/wine/x86_64-unix/libvulkan-deathloop.prx'
        for file in (core,driver):
            file.parent.mkdir(parents=True,exist_ok=True)
            file.write_bytes(b'trial')
        return core,driver

    def test_deathloop_epic_profile_rebuilt_with_stats(self):
        self.deathloop_kit()
        game=self.epic_game()
        exe='Bin/Deathloop.exe'
        (game/exe).write_bytes(self.exes[('denuvo',APPID)])
        self.assertEqual(self.h('epicrecord',game,exe,'Content/data.pak',appid=EPIC_ID,launch_exe=exe)['rc'],0)
        self.assertEqual(self.h('override',appid=EPIC_ID,sud=1,env_a='PW_SYSCALL_STATS=1',env_b='PW_SUD_FAST=7')['rc'],0)
        result=self.epic_launch('start')
        self.assertEqual((result['start']['rc'],result['ownership_calls']),(0,1))
        profile=(self.work/'prospero/profiles/epic-7.profile').read_text()
        self.assertEqual(set(self.env_lines(profile)),{'PW_SYSCALL_STATS=1','PW_SUD_FAST=7','PW_SUD=1',
                                                        'VKD3D_DEATHLOOP_TIER2=1','PW_VK_DRIVER=deathloop'})
        self.assertEqual((self.work/'prospero/prefixes/epic-7/drive_c/windows/system32/d3d12core.dll').read_bytes(),b'trial')

    def test_deathloop_recipe_scope_and_rollback(self):
        for exe in ('Deathloop.exe','DEATHLOOP.EXE','DeathloopLauncher.exe','xDeathloop.exe'):
            with self.subTest(exe=exe):
                self.fresh()
                core,driver=self.deathloop_kit()
                self.local_dir=self.local_game(exe=exe)
                target=self.work/'prospero/prefixes/local-5/drive_c/windows/system32/d3d12core.dll'
                want={'PW_VK_DRIVER=deathloop','VKD3D_DEATHLOOP_TIER2=1'}
                def check(on):
                    env=set(self.remedy_prepare(exe)[1])
                    self.assertEqual(env&want,want if on else set())
                    self.assertEqual(target.read_bytes(),b'trial' if on else b'stock')
                check(exe.lower()=='deathloop.exe')
                if exe.lower()!='deathloop.exe':continue
                driver.unlink()
                check(False)
                driver.write_bytes(b'driver')
                check(True)
                for line in ('PW_GAME_FIXES=0','VKD3D_DEATHLOOP_TIER2=0'):
                    self.assertEqual(self.h('override',appid=LOCAL_ID,env_a=line)['rc'],0)
                    check(False)
                self.assertEqual(self.h('override',appid=LOCAL_ID,env_a='PW_GAME_FIXES=1',graphics=1)['rc'],0)
                check(False)
                target.write_bytes(b'custom')
                self.assertEqual(self.h('override',appid=LOCAL_ID,graphics=4)['rc'],0)
                self.remedy_prepare(exe)
                self.assertEqual(target.read_bytes(),b'custom')

    def test_remedy_games_first_start(self):
        windows = self.work / 'prospero/prefixes/local-5/drive_c/windows'
        for exe, (folder, render, own) in self.REMEDY.items():
            for name in (exe, exe.upper()):
                with self.subTest(name=name):
                    self.fresh()
                    core, _driver = self.remedy_kit()
                    self.local_dir = self.local_game(exe=name)
                    text, env = self.remedy_prepare(name)
                    want = {'PW_VK_DRIVER=remedy', 'VKD3D_INDIRECT_ROOT=1', 'PW_CHILDREN=1', self.MEMORY, own}
                    self.assertEqual(set(env[:len(want)]), want, env)
                    self.assertNotIn('PW_HANDOFF', text)
                    self.assertIn('d3d12,d3d12core=n,b', text)
                    ini = windows.parent / 'users/prospero/AppData/Local/Remedy' / folder / 'renderer.ini'
                    cfg = json.loads(ini.read_text())
                    self.assertEqual([cfg[f'm_i{k}Resolution{a}'] for k in ('Render', 'Output') for a in 'XY'], [*render, 1920, 1080])
                    self.assertEqual((cfg['m_eSSAAMethod'], cfg['m_eFSRFGMode'], cfg['m_eDLSSFGMode'], cfg['m_eVSync']), (3, 1, 0, 0))
                    self.assertEqual((windows / 'system32/d3d12core.dll').read_bytes(), core.read_bytes())
                    ini.write_text('mine')
                    if len(want) == 5:   # Alan Wake 2 keeps the full recipe even with a Windows override.
                        self.assertEqual(self.h('override', appid=LOCAL_ID, windows_language=8)['rc'], 0)
                    self.assertEqual(self.remedy_prepare(name)[1], env)
                    self.assertEqual(ini.read_text(), 'mine')

    def test_remedy_core_update_way_back_and_foreign_file(self):
        exe, target = 'AlanWake2.exe', self.work / 'prospero/prefixes/local-5/drive_c/windows/system32/d3d12core.dll'
        marker = target.parent.parent / '.ps5pcgl-remedy'
        core, driver = self.remedy_kit()
        self.local_dir = self.local_game(exe=exe)
        self.remedy_prepare(exe)
        core.write_bytes(b'core 2')                                      # the next runtime's build replaces our older copy
        self.remedy_prepare(exe)
        self.assertEqual(target.read_bytes(), b'core 2')
        driver.unlink()                                                  # an incomplete runtime: no part of the recipe
        text, env = self.remedy_prepare(exe)
        self.assertFalse({'PW_VK_DRIVER=remedy', 'VKD3D_INDIRECT_ROOT=1'} & set(env), env)
        self.assertFalse(marker.exists())
        self.assertTrue(not target.exists() or target.read_bytes() == b'stock core')
        driver.write_bytes(b'driver')
        self.remedy_prepare(exe)
        self.assertEqual((target.read_bytes(), marker.read_text()), (b'core 2', hashlib.sha256(b'core 2').hexdigest()))
        marker.unlink()                                                  # copied by hand: the same file is ours again
        self.remedy_prepare(exe)
        self.assertTrue(marker.exists())
        target.write_bytes(b'another tool')
        for _ in range(2):
            self.remedy_prepare(exe)
            self.assertEqual(target.read_bytes(), b'another tool')
            driver.unlink(missing_ok=True)
        self.assertEqual(target.read_bytes(), b'another tool')

    def test_remedy_games_player_choices_and_other_programs(self):
        exe = 'CONTROLResonant.exe'
        self.remedy_kit()
        self.local_dir = self.local_game(exe=exe)
        def run(**choice):
            self.assertEqual(self.h('override', appid=LOCAL_ID, **choice)['rc'], 0)
            return self.remedy_prepare(exe)[1]
        remedy = self.work / 'prospero/prefixes/local-5/drive_c/users/prospero/AppData/Local/Remedy'
        self.assertNotIn('PW_VK_DRIVER=remedy', run(env_a='PW_GAME_FIXES=0'))
        self.assertFalse(remedy.exists())
        env = run(env_a='VKD3D_INDIRECT_ROOT=0', env_b='DXVK_CONFIG=dxgi.maxDeviceMemory=5120')
        self.assertIn('PW_VK_DRIVER=remedy', env)
        self.assertEqual(sorted(e for e in env if e.startswith(('VKD3D_', 'DXVK_'))), ['DXVK_CONFIG=dxgi.maxDeviceMemory=5120', 'VKD3D_INDIRECT_ROOT=0'])
        for other in ('AlanWake2_Launcher.exe', 'Control_DX12.exe', 'xAlanWake2.exe'):
            self.fresh()
            self.remedy_kit()
            self.local_dir = self.local_game(exe=other)
            self.assertNotIn('PW_VK_DRIVER=remedy', self.remedy_prepare(other)[1])
            self.assertFalse(remedy.exists())

    def test_remedy_games_from_the_stores(self):
        image = make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d12.dll')).build()
        for exe in self.REMEDY:
            for provider, appid in (('steam-220', APPID), ('gog-5', (2 << 28) | 5), ('epic-7', EPIC_ID)):
                with self.subTest(exe=exe, provider=provider):
                    self.fresh()
                    self.remedy_kit()
                    if appid == APPID:
                        self.install(exe=False, dll=False, extra=((exe, image),))
                        r = self.run_launch(exe=exe)
                    else:
                        game = self.private / 'games' / provider
                        shutil.rmtree(game, ignore_errors=True)
                        game.mkdir(parents=True)
                        (game / exe).write_bytes(image)
                        if appid == EPIC_ID:
                            self.assertEqual(self.h('epicrecord', game, exe, appid=appid, launch_exe=exe)['rc'], 0)
                            r = self.epic_launch('start')
                        else:
                            self.assertEqual(self.h('gogrecord', game, exe, appid=appid, gog_exe=exe, gog_args='')['rc'], 0)
                            r = self.h('prepare', appid=appid, game=game)
                    self.assertEqual(r['prepare' if 'prepare' in r else 'start']['rc'], 0, r)
                    text = (self.work / 'prospero/profiles' / (provider + '.profile')).read_text()
                    self.assertIn('env = PW_VK_DRIVER=remedy\n', text)
                    if appid == EPIC_ID:
                        self.assertIn('-AUTH_TYPE=exchangecode', text)

    def install_aow3(self):
        self.game = self.game.with_name('steam-226840')
        names = ('AoW3.exe', 'AoW3Launcher.exe', 'AoW3_Editor.exe', 'AoW3_PackageManager.exe',
                 'ModContentEd.exe', 'ModResourceEd.exe', 'AoW3_Debug.exe')
        image = self.exes[('d3d9_32', APPID)]
        self.install(exe=False, dll=False, record=False, extra=[(n, image + bytes(i * 500)) for i, n in enumerate(names)])
        self.assertEqual(self.h('record', self.game, *names, appid=226840)['rc'], 0)

    def aow3_guest(self, stem='steam-226840'):
        return self.work / 'prospero/prefixes' / stem / 'drive_c/users/prospero/Documents/My Games/AoW3/Profiles/GUEST[OFFLINE]'

    def test_aow3_fresh_incomplete_and_linked_guest(self):
        self.runtime()
        self.install_aow3()

        def check(launcher=True):
            r = self.run_launch(appid=226840, exe='AoW3Launcher.exe')
            self.assertEqual((r['prepare']['rc'], r['prepare']['aow3_launcher']), (0, launcher), r)
            self.assertEqual((r['profile']['executable'], r['profile']['overrides'] & 7), ('AoW3.exe', 0))
            text = self.profile_text(226840)
            self.assertIn('\\AoW3Launcher.exe\n' if launcher else '\\AoW3.exe\n', text)
            self.assertEqual('arguments = -profile "GUEST" -offline\n' in text, not launcher)
            self.assertEqual(r['recipe'], [] if launcher else [8])
            if launcher:
                self.assertNotIn('arguments =', text)

        check()
        self.assertFalse(self.aow3_guest().exists())
        guest = self.aow3_guest().parents[2] / 'aOw3/pRoFiLeS/gUeSt[offline]'
        guest.mkdir(parents=True)
        check()
        aps, apd = guest / 'guest[OFFLINE].aPs', guest / 'Guest[Offline].apD'
        aps.write_bytes(b'\0')
        check()
        apd.touch()
        check()
        apd.write_bytes(b'd')
        aps.unlink()
        check()
        aps.symlink_to(apd)
        check()
        aps.unlink()
        aps.write_bytes(b's')
        check(False)
        self.assertEqual((aps.read_bytes(), apd.read_bytes()), (b's', b'd'))
        for folder in (guest, guest.parent, guest.parent.parent):
            moved = folder.rename(folder.with_name('real'))
            folder.symlink_to(moved, target_is_directory=True)
            check()
            folder.unlink()
            moved.rename(folder)
        shutil.rmtree(guest)
        launcher = self.game / 'AoW3Launcher.exe'
        launcher.unlink()
        check(False)
        launcher.symlink_to(self.game / 'AoW3.exe')
        check(False)

    def aow3_handoff_setup(self):
        # A short root keeps PW_HANDOFF within the runtime's 95-byte limit.
        shutil.rmtree(self.work)
        self.work = Path(tempfile.mkdtemp(prefix='gl', dir='/tmp'))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0']:
            (self.work / d).mkdir()
        self.private = self.work / 'data/ps5steam'
        self.game = self.private / 'games/steam-226840'
        self.runtime()

    def test_aow3_launcher_continues_once_then_direct_start_and_refuses_reverse_handoff(self):
        self.aow3_handoff_setup()
        self.install_aow3()
        prefix = self.work / 'prospero/prefixes/steam-226840'
        marker = prefix / '.ps5steam-handoff-epic'
        handoff = prefix / '.ps5steam-handoff'
        opts = dict(appid=226840, exe='AoW3Launcher.exe', args='')

        def recover(start, target, words=''):
            dos = 'Z:' + str(self.game).replace('/', '\\')
            path = dos + '\\' + target
            handoff.write_text(f'{path}\n"{path}" {words}\n{dos}\\data\n')
            self.logs(rec(1, f'WINESERVER wine-ps5: hand-off to {path}: this program ends and the title starts it') + CLEAN_LOG,
                      profile='steam-226840')
            back = self.h('recover', 'from=prospero-win', f'session={start["session"]}', 'exit=0', game=self.game, now=1700000050, **opts)
            self.assertEqual((back['rc'], back['changes'], back['profile']['overrides'] & 7), (0, 0, 0), back)
            self.assertEqual((back['profile']['executable'], back['profile']['arguments'], back['profile']['working_dir']),
                             ('AoW3.exe', '', ''))
            self.assertFalse(marker.exists() or handoff.exists())
            return back

        first = self.run_launch('start', **opts)
        self.assertEqual((first['start']['rc'], first['prepare']['aow3_launcher']), (0, 1), first)
        self.assertIn(f'env = PW_HANDOFF={handoff}\n', self.profile_text(226840))
        guest = self.aow3_guest()
        guest.mkdir(parents=True)
        for ext in ('APD', 'APS'):
            (guest / f'GUEST[OFFLINE].{ext}').write_bytes(b'\0')
        words = '-profile "GUEST" -offline -windowed'
        back = recover(first['start'], 'AoW3.exe', words)
        self.assertEqual((back['handoff_stage'], back['continue_prepare']['aow3_launcher'], back['continue_start']['rc']), (1, 0, 0), back)
        text = self.profile_text(226840)
        self.assertIn('\\AoW3.exe\n', text)
        self.assertIn(f'arguments = {words}\n', text)
        self.assertIn('\\data\n', text)
        reverse = recover(back['continue_start'], 'AoW3Launcher.exe')
        self.assertEqual(reverse['handoff_stage'], 2)
        self.assertNotIn('continue_start', reverse)
        later = self.run_launch(**opts)
        self.assertEqual((later['prepare']['aow3_launcher'], later['recipe']), (0, [8]))
        self.assertIn('arguments = -profile "GUEST" -offline\n', self.profile_text(226840))
        self.assertNotIn('-windowed', self.profile_text(226840))

    def test_aow3_store_handoff_uses_only_the_launchers_command_even_without_guest_files(self):
        self.aow3_handoff_setup()
        exe, launcher = 'Game Bin/AoW3.exe', 'Game Bin/AoW3Launcher.exe'
        for stem, appid, words in (('gog-5', (2 << 28) | 5, ''), ('epic-7', EPIC_ID, '-profile "Another Guest" -offline')):
            with self.subTest(stem=stem):
                game = self.private / 'games' / stem
                (game / 'Game Bin').mkdir(parents=True)
                for program in (exe, launcher):
                    (game / program).write_bytes(self.exes[('d3d9_32', APPID)])
                opts = dict(game=game, appid=appid)
                if appid == EPIC_ID:
                    self.assertEqual(self.h('epicrecord', game, exe, launcher, appid=appid, launch_exe=launcher, command='-store')['rc'], 0)
                    opts.update(epic=1, exchange=EXCHANGE)
                else:
                    self.assertEqual(self.h('gogrecord', game, exe, launcher, appid=appid, gog_exe=launcher, gog_args='-store')['rc'], 0)
                start = self.h('start', **opts)
                self.assertEqual((start['prepare']['aow3_launcher'], start['start']['rc']), (1, 0), start)
                profile = self.work / f'prospero/profiles/{stem}.profile'
                self.assertIn('\\AoW3Launcher.exe\n', profile.read_text())
                self.assertNotIn('-offline', profile.read_text())
                prefix = self.work / 'prospero/prefixes' / stem
                dos = 'Z:' + str(game / exe).replace('/', '\\')
                (prefix / '.ps5steam-handoff').write_text(f'{dos}\n{dos} {words}\n\n')
                self.logs(CLEAN_LOG, profile=stem)
                back = self.h('recover', 'from=prospero-win', f'session={start["start"]["session"]}', 'exit=0', now=1700000050, **opts)
                self.assertEqual((back['changes'], back['profile']['overrides'] & 7, back['continue_start']['rc']), (0, 0, 0), back)
                self.assertFalse((prefix / '.ps5steam-handoff-epic').exists())
                text = profile.read_text()
                self.assertIn('\\Game Bin\\AoW3.exe\n', text)
                self.assertEqual([line for line in text.splitlines() if line.startswith('arguments =')],
                                 ['arguments = ' + words] if words else [])
                self.assertEqual(self.h('prepare', **opts)['prepare']['aow3_launcher'], 1)

    def test_aow3_direct_offline_launch_and_player_choices(self):
        self.runtime()
        self.install_aow3()
        guest = '-profile "GUEST" -offline'
        self.assertEqual(self.run_launch(appid=226840, exe='AoW3.exe')['prepare']['aow3_launcher'], 1)
        folder = self.aow3_guest()
        folder.mkdir(parents=True)
        for ext in ('APS', 'APD'):
            (folder / f'GUEST[OFFLINE].{ext}').write_bytes(b'game')
        for starter in ('AoW3Launcher.exe', 'AoW3_Debug.exe', '', 'AoW3.exe'):
            r = self.run_launch(appid=226840, exe=starter, args='' if starter == 'AoW3.exe' else '-launcher')
            self.assertEqual(r['prepare']['rc'], 0, r)
            self.assertEqual((r['profile']['executable'], r['profile']['arch'], r['profile']['arguments']), ('AoW3.exe', 32, ''))
            self.assertEqual(r['recipe'], [8])
            self.assertIn(f'arguments = {guest}\n', self.profile_text(226840))
        c = self.contract('profile', self.work / 'prospero/profiles/steam-226840.profile', self.work / 'prospero/input', fork=True)
        self.assertEqual(c['status'], PW_OK, c)
        # With an incomplete profile, explicit choices still win.
        (folder / 'GUEST[OFFLINE].APS').unlink()
        (folder / 'save').write_bytes(b'keep')
        for args in ('-PROFILE "Other"', '-online', guest + ' -windowed'):
            r = self.run_launch(appid=226840, exe='AoW3.exe', args=args)
            self.assertEqual(r['prepare']['rc'], 0, r)
            self.assertIn(f'arguments = {args}\n', self.profile_text(226840))
            self.assertEqual(r['recipe'], [])
        for program in ('AoW3.exe', 'AoW3_Debug.exe', 'AoW3Launcher.exe', 'AoW3_Editor.exe'):
            self.assertEqual(self.h('override', appid=226840, exe_override=program)['rc'], 0)
            r = self.run_launch(appid=226840, exe='AoW3Launcher.exe')
            # Choosing the game itself is what the automatic choice does too: the first-start check stays.
            first = program == 'AoW3.exe'
            self.assertEqual((r['prepare']['rc'], r['profile']['executable'], r['prepare']['aow3_launcher']), (0, program, first), r)
            self.assertIn('\\' + ('AoW3Launcher.exe' if first else program) + '\n', self.profile_text(226840))
            self.assertNotIn('-offline', self.profile_text(226840))
        for args in ('-windowed', '-profile "My Hero"', ''):
            self.assertEqual(self.h('override', appid=226840, exe_override='AoW3.exe', arguments=args)['rc'], 0)
            r = self.run_launch(appid=226840, exe='AoW3Launcher.exe')
            self.assertEqual((r['prepare']['rc'], r['recipe']), (0, []), r)
            self.assertNotIn('-offline', self.profile_text(226840))
            if args:
                self.assertIn(f'arguments = {args}\n', self.profile_text(226840))
        self.assertEqual((folder / 'save').read_bytes(), b'keep')

    def test_aow3_saved_automatic_words_do_not_disable_guest_setup(self):
        """1.5.1: the words typed from our list, or a hand-off saved as the player's choice; then a reinstall (PS5 2026-12-30)."""
        self.aow3_handoff_setup()
        self.install_aow3()
        words = '-profile "GUEST" -offline'
        self.assertEqual(self.h('override', appid=226840, exe_override='AoW3.exe', arguments=words, working_dir='data')['rc'], 0)
        opts = dict(appid=226840, exe='AoW3Launcher.exe', args='')
        first = self.run_launch('start', **opts)
        self.assertEqual((first['start']['rc'], first['prepare']['aow3_launcher']), (0, 1), first)
        text = self.profile_text(226840)
        self.assertIn('\\AoW3Launcher.exe\n', text)
        self.assertNotIn('GUEST', text)
        guest = self.aow3_guest()
        guest.mkdir(parents=True)
        for ext in ('APD', 'APS'):
            (guest / f'GUEST[OFFLINE].{ext}').write_bytes(b'game')
        dos = 'Z:' + str(self.game).replace('/', '\\')
        path = dos + '\\AoW3.exe'
        (self.work / 'prospero/prefixes/steam-226840/.ps5steam-handoff').write_text(f'{path}\n"{path}" {words}\n{dos}\n')
        self.logs(rec(1, f'WINESERVER wine-ps5: hand-off to {path}: this program ends and the title starts it') + CLEAN_LOG,
                  profile='steam-226840')
        back = self.h('recover', 'from=prospero-win', f'session={first["start"]["session"]}', 'exit=0', game=self.game,
                      now=1700000050, **opts)
        self.assertEqual((back['handoff_stage'], back['continue_prepare']['aow3_launcher'], back['continue_start']['rc']), (1, 0, 0), back)
        self.assertEqual((back['profile']['executable'], back['profile']['arguments']), ('AoW3.exe', words))
        later = self.run_launch(**opts)
        self.assertEqual((later['prepare']['rc'], later['prepare']['aow3_launcher']), (0, 0), later)
        text = self.profile_text(226840)
        self.assertIn('\\AoW3.exe\n', text)
        self.assertIn(f'arguments = {words}\n', text)
        self.assertEqual(text.count('GUEST'), 1)

    def test_aow3_arguments_alone_disable_guest_setup(self):
        self.runtime()
        self.install_aow3()
        for args in ('', '-windowed'):
            self.assertEqual(self.h('override', appid=226840, arguments=args)['rc'], 0)
            r = self.run_launch(appid=226840, exe='AoW3Launcher.exe')
            self.assertEqual((r['prepare']['rc'], r['prepare']['aow3_launcher'], r['recipe']), (0, 0, []), r)
            self.assertIn('\\AoW3.exe\n', self.profile_text(226840))
            self.assertNotIn('-offline', self.profile_text(226840))
            self.assertEqual('arguments =' in self.profile_text(226840), bool(args))

    def test_aow3_handoff_back_to_qt_does_not_replace_the_start_file(self):
        self.runtime()
        self.install_aow3()
        self.assertEqual(self.h('override', appid=226840, exe_override='AoW3_Debug.exe', arguments='-keep')['rc'], 0)
        start = self.run_launch('start', appid=226840, exe='AoW3Launcher.exe', now=1700000000)['start']
        self.assertEqual(start['rc'], 0, start)
        prefix = self.work / 'prospero/prefixes/steam-226840'
        (prefix / '.ps5steam-handoff-dir').write_text(str(self.game))
        qt = 'Z:' + str(self.game / 'AoW3Launcher.exe').replace('/', '\\')
        (prefix / '.ps5steam-handoff').write_text(f'{qt}\n"{qt}"\n\n')
        self.logs(CLEAN_LOG, profile='steam-226840')
        back = self.h('recover', 'from=prospero-win', f'session={start["session"]}', 'exit=0', appid=226840, now=1700000500)
        self.assertEqual((back['rc'], back['handoff_stage'], back['changes']), (0, 2, 0), back)
        self.assertEqual((back['profile']['executable'], back['profile']['arguments']), ('AoW3_Debug.exe', '-keep'))

    def test_aow3_by_start_file_outside_steam(self):
        self.runtime()
        exe, launcher = 'Bin/aOw3.EXE', 'Bin/aOw3LAUNCHER.Exe'
        image = self.exes[('d3d9_32', APPID)]
        self.local_dir = self.local_game()
        (self.local_dir / 'Bin').mkdir()
        (self.local_dir / exe).write_bytes(image)
        (self.local_dir / 'Bin/AoW3_Debug.exe').write_bytes(image)
        r = self.local_launch('prepare', local_exe='Bin/AoW3_Debug.exe')
        self.assertEqual((r['prepare']['rc'], r['profile']['executable'], r['recipe']), (0, exe, [8]), r)
        guest = '-profile "GUEST" -offline'
        self.assertIn(f'arguments = {guest}\n', (self.work / 'prospero/profiles/local-5.profile').read_text())
        (self.local_dir / launcher).write_bytes(image)
        r = self.local_launch('prepare', local_exe=exe)
        self.assertEqual(r['prepare']['aow3_launcher'], 1, r)
        self.assertIn('\\Bin\\aOw3LAUNCHER.Exe\n', (self.work / 'prospero/profiles/local-5.profile').read_text())
        gog, game = (2 << 28) | 5, self.private / 'games/gog-5'
        (game / 'Bin').mkdir(parents=True)
        (game / launcher).write_bytes(image)
        (game / exe).write_bytes(image)
        for args in ('', '-profile "Other"', guest):
            self.assertEqual(self.h('gogrecord', game, *sorted((exe, launcher)), appid=gog, gog_exe=launcher, gog_args=args)['rc'], 0)
            r = self.h('prepare', appid=gog, game=game)
            self.assertEqual((r['prepare']['rc'], r['profile']['executable']), (0, exe), r)
            text = (self.work / 'prospero/profiles/gog-5.profile').read_text()
            self.assertEqual(r['prepare']['aow3_launcher'], not args)
            if args:
                self.assertIn(f'arguments = {args}\n', text)
            else:
                self.assertIn('\\Bin\\aOw3LAUNCHER.Exe\n', text)
                self.assertNotIn('arguments =', text)
                folder = self.aow3_guest('gog-5')
                folder.mkdir(parents=True)
                for ext in ('APS', 'APD'):
                    (folder / f'GUEST[OFFLINE].{ext}').write_bytes(b'gog')
                self.assertEqual(self.h('prepare', appid=gog, game=game)['recipe'], [8])
                self.assertIn(f'arguments = {guest}\n', (self.work / 'prospero/profiles/gog-5.profile').read_text())
        epic = self.private / 'games/epic-7'
        (epic / 'Bin').mkdir(parents=True)
        (epic / exe).write_bytes(image)
        for command, expected in (('-windowed', '-windowed ' + guest), ('-online', '-online')):
            self.assertEqual(self.h('epicrecord', epic, exe, appid=EPIC_ID, launch_exe=exe, command=command)['rc'], 0)
            r = self.epic_launch('prepare')
            self.assertEqual(r['prepare']['rc'], 0, r)
            self.assertIn(f'arguments = {expected}\n', self.epic_profile().read_text())
        # Neither an unrelated Steam ID nor a 64-bit namesake gets an offline account.
        self.install(exe=False, dll=False, extra=((exe, image),))
        self.assertEqual(self.run_launch(exe=exe)['recipe'], [])
        (self.local_dir / exe).write_bytes(self.exes[('none', APPID)])
        self.assertEqual(self.local_launch('prepare', local_exe=exe)['recipe'], [])

    def test_beamng_engine_arguments_across_libraries(self):
        self.runtime()
        exe, sibling = 'Bin64/BeamNG.drive.x64.exe', 'Bin64/CrashRpt.dll'
        flag = '-nocrashreport'
        image = make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d11.dll'), tls=True).build()
        self.install(exe=False, dll=False, extra=((exe, image), sibling))
        for args in ('-gfx dx11', '-gfx dx11 ' + flag):
            self.assertEqual(self.run_launch(exe=exe, args=args)['prepare']['rc'], 0)
            self.assertIn('arguments = -gfx dx11 ' + flag + '\n', self.profile_text())
        for args in ('-NOCRASHREPORT -gfx dx12', '-crashreport'):
            self.assertEqual(self.run_launch(exe=exe, args=args)['prepare']['rc'], 0)
            self.assertIn(f'arguments = {args}\n', self.profile_text())
        for args, expected in [('', flag), ('-own', '-own ' + flag),
                               ('-crashreport', '-crashreport'), ('-gfx d3d12 ' + flag, '-gfx d3d12 ' + flag)]:
            with self.subTest(arguments=args):
                self.assertEqual(self.h('override', arguments=args)['rc'], 0)
                self.assertEqual(self.run_launch(exe=exe)['prepare']['rc'], 0)
                self.assertIn(f'arguments = {expected}\n', self.profile_text())
        self.fresh()
        self.install(exe=False, dll=False, extra=(('BeamNG.drive.exe', image), 'CrashRpt.dll'))
        self.assertEqual(self.run_launch(exe='BeamNG.drive.exe')['prepare']['rc'], 0)
        self.assertNotIn(flag, self.profile_text())
        for provider, appid in [('local-5', LOCAL_ID), ('gog-5', (2 << 28) | 5), ('epic-7', EPIC_ID)]:
            with self.subTest(provider=provider):
                game = self.local_game() if appid == LOCAL_ID else self.private / 'games' / provider
                (game / 'Bin64').mkdir(parents=True)
                (game / exe).write_bytes(image)
                (game / sibling).write_bytes(b'MZ')
                if appid == LOCAL_ID:
                    self.local_dir = game
                    r = self.local_launch('prepare', local_exe=exe)
                elif appid == EPIC_ID:
                    self.assertEqual(self.h('epicrecord', game, exe, sibling, appid=appid, launch_exe=exe)['rc'], 0)
                    r = self.epic_launch('prepare')
                else:
                    self.assertEqual(self.h('gogrecord', game, exe, sibling, appid=appid, gog_exe=exe, gog_args='-gfx dx11')['rc'], 0)
                    r = self.h('prepare', appid=appid, game=game)
                self.assertEqual(r['prepare']['rc'], 0, r)
                text = (self.work / 'prospero/profiles' / (provider + '.profile')).read_text()
                self.assertEqual(text.count(flag), 1)
                if appid == LOCAL_ID:
                    (game / sibling).unlink()
                    self.assertEqual(self.local_launch('prepare', local_exe=exe)['prepare']['rc'], 0)
                    self.assertNotIn(flag, (self.work / 'prospero/profiles/local-5.profile').read_text())

    def test_beamng_launcher_handoff_keeps_arguments_and_adds_crash_recipe_once(self):
        self.runtime()
        launcher, engine = 'BeamNG.drive.exe', 'Bin64/BeamNG.drive.x64.exe'
        image = self.exes[('none', APPID)]
        self.install(exe=False, dll=False, extra=((launcher, image), (engine, image), 'Bin64/CrashRpt.dll'))
        start = self.run_launch('start', exe=launcher, args='', now=1700000000)['start']
        self.assertEqual(start['rc'], 0)
        prefix = self.work / 'prospero/prefixes/steam-220'
        # Supply both records even when the host temp path exceeds the profile env limit.
        (prefix / '.ps5steam-handoff-dir').write_text(str(self.game))
        path = 'Z:' + str(self.game / engine).replace('/', '\\')
        args = '--supportLaunchTokenId=00000000-0000-0000-0000-000000000000 -gfx d3d12'
        (prefix / '.ps5steam-handoff').write_text(f'{path}\n"{path}" {args}\n\n')
        self.logs(CLEAN_LOG)
        back = self.h('recover', 'from=prospero-win', f'session={start["session"]}', 'exit=0', now=1700000500)
        self.assertEqual((back['profile']['executable'], back['profile']['arguments']), (engine, args))
        self.assertEqual(self.run_launch(exe=launcher, args='')['prepare']['rc'], 0)
        self.assertIn(f'arguments = {args} -nocrashreport\n', self.profile_text())

    def test_beamng_cef_budget_requires_engine_sibling_and_helpers(self):
        self.runtime(caps=('return', 'exit', 'chromium_memory', 'child_processes', 'vkd3d'))
        exe = 'Bin64/BEAMNG.DRIVE.X64.EXE'
        image = make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d12.dll')).build()
        self.install(exe=False, dll=False, extra=((exe, image), 'Bin64/CrashRpt.dll', 'Bin64/libcef.dll'))
        def launch():
            result = self.run_launch(exe=exe)
            self.assertEqual(result['prepare']['rc'], 0, result)
            return self.env_lines()
        memory = ['PW_PS5_HIGH_RESERVE_SHIFT=1', 'PW_PS5_VIRTUAL_LIMIT=1']
        on = ['PW_CHILDREN=1', 'PW_CEF_BUDGET=1', 'PW_CHROMIUM_MEMORY=1', *memory]
        self.assertCountEqual(launch(), on)                       # 1.4.8: helpers are the default of this game
        self.assertEqual(self.h('override', env_a='PW_CHILDREN=0')['rc'], 0)
        off = launch()
        self.assertTrue(set(memory).issubset(off), off)
        self.assertNotIn('PW_CHILDREN=1', off)
        self.assertNotIn('PW_CEF_BUDGET=1', off)
        self.assertEqual(self.profile_text().count('-nocrashreport'), 1)
        self.parses_in_the_fork()
        self.assertEqual(self.h('override', children=1, env_a='')['rc'], 0)
        self.assertCountEqual(launch(), on)
        self.assertEqual(self.profile_text().count('-nocrashreport'), 1)
        self.assertNotIn('--single-process', self.profile_text())
        self.parses_in_the_fork()
        self.assertEqual(self.h('override', env_a='PW_CEF_BUDGET=0', env_b='PW_PS5_HIGH_RESERVE_SHIFT=0')['rc'], 0)
        env = launch()
        self.assertIn('PW_CEF_BUDGET=0', env)
        self.assertNotIn('PW_CEF_BUDGET=1', env)
        self.assertNotIn('PW_PS5_HIGH_RESERVE_SHIFT=1', env)
        self.assertEqual(self.h('override', env_a='PW_CHILDREN=0')['rc'], 0)
        self.assertNotIn('PW_CEF_BUDGET=1', launch())
        self.assertEqual(self.h('override', children=0, env_a='PW_CHILDREN=1')['rc'], 0)
        self.assertIn('PW_CEF_BUDGET=1', launch())
        self.assertNotIn('--single-process', self.profile_text())
        (self.game / 'Bin64/CrashRpt.dll').unlink()
        self.assertNotIn('PW_CEF_BUDGET=1', launch())
        self.assertNotIn('-nocrashreport', self.profile_text())

    def test_beamng_cef150_address_space_and_explicit_limit(self):
        sys.path.insert(0, str(ROOT / 'tests'))
        import make_cef_pe as C
        self.runtime(caps=('return', 'exit', 'child_processes', 'chromium_memory', 'vkd3d'))
        exe = 'Bin64/BeamNG.drive.x64.exe'
        image = make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d12.dll')).build()
        limit = 'PW_PS5_VIRTUAL_LIMIT='
        for major in (149, 150, 151):
            with self.subTest(major=major):
                self.fresh()
                cef = C.libcef(arch=64, version=(major, 0, 20, 0))
                self.install(exe=False, dll=False, extra=((exe, image), 'Bin64/crashrpt.dll', ('Bin64/libcef.dll', cef)))
                self.assertEqual(self.h('override', env_a='PW_CHILDREN=0')['rc'], 0)
                self.assertEqual(self.run_launch(exe=exe)['prepare']['rc'], 0)
                self.assertIn(limit + '1', self.env_lines())
                self.assertEqual(self.h('override', children=1, env_a='')['rc'], 0)
                self.assertEqual(self.run_launch(exe=exe)['prepare']['rc'], 0)
                env = self.env_lines()
                self.assertEqual([e for e in env if e.startswith(limit)], [] if major == 150 else [limit + '1'])
                self.assertEqual('--in-process-gpu' in self.profile_text(), major == 150)
                self.assertEqual('--enable-features=NetworkServiceInProcess2' in self.profile_text(), major == 150)
                for flag in ('PW_PS5_HIGH_RESERVE_SHIFT=1', 'PW_CHILDREN=1', 'PW_CEF_BUDGET=1', 'PW_CHROMIUM_MEMORY=1'):
                    self.assertIn(flag, env)
                self.parses_in_the_fork()
                if major == 150:
                    self.assertEqual(self.run_launch(exe=exe, args='--enable-features=Other --in-process-gpu')['prepare']['rc'], 0)
                    self.assertEqual(self.profile_text().count('--in-process-gpu'), 1)
                    self.assertEqual(self.profile_text().count('--enable-features='), 1)
                    self.assertIn('--enable-features=Other', self.profile_text())
                    for value in ('0', '1'):
                        self.assertEqual(self.h('override', children=1, env_a=limit + value)['rc'], 0)
                        self.assertEqual(self.run_launch(exe=exe)['prepare']['rc'], 0)
                        self.assertEqual([e for e in self.env_lines() if e.startswith(limit)], [limit + value])

    def test_beamng_defaults_are_the_profile_that_played(self):
        """1.4.8 (#8): with nothing set by the player the engine gets the words and variables of the profile BeamNG played with on
        the console (runtime .43); the game's own launcher is passed by; the player's renderer, graphics and variables win."""
        sys.path.insert(0, str(ROOT / 'tests'))
        import make_cef_pe as C
        self.runtime(caps=('return', 'exit', 'child_processes', 'chromium_memory', 'vkd3d', 'game_locale'))
        launcher, exe = 'BeamNG.drive.exe', 'Bin64/BeamNG.drive.x64.exe'
        image = make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d12.dll')).build()
        cef = C.libcef(arch=64, version=(150, 0, 20, 0))
        ENV = ['PW_CHILDREN=1', 'PW_CEF_BUDGET=1', 'PW_CHROMIUM_MEMORY=1', 'PW_PS5_HIGH_RESERVE_SHIFT=1', 'PW_CPU_CORES=6']
        CEF = ' --in-process-gpu --enable-features=NetworkServiceInProcess2'
        def one(start=exe, **override):
            self.fresh()
            self.install(exe=False, dll=False, extra=((launcher, self.exes[('none', APPID)]), (exe, image), 'Bin64/crashrpt.dll',
                                                      ('Bin64/libcef.dll', cef)))
            if override: self.assertEqual(self.h('override', **override)['rc'], 0)
            r = self.run_launch(exe=start.replace('/', '\\'), args=''); self.assertEqual(r['prepare']['rc'], 0, r)
            self.assertEqual(r['profile']['executable'], exe, r)
            args, = [l[12:] for l in self.profile_text().splitlines() if l.startswith('arguments = ')]
            self.parses_in_the_fork()
            return args, self.env_lines()
        for start in (exe, launcher):
            with self.subTest(start=start):
                args, env = one(start)
                self.assertEqual(args, '-nocrashreport -gfx vk' + CEF); self.assertCountEqual(env, ENV)
        for own in ('-gfx d3d12', '-GFX dx11', '-gfx vk'):
            with self.subTest(own=own):
                args, env = one(arguments=own)
                self.assertEqual(args, own + ' -nocrashreport' + CEF); self.assertCountEqual(env, ENV)
        args, env = one(graphics=1); self.assertNotIn('-gfx', args)
        args, env = one(env_a='PW_CPU_CORES=4'); self.assertIn('PW_CPU_CORES=4', env); self.assertNotIn('PW_CPU_CORES=6', env)
        args, env = one(env_a='PW_CHILDREN=0'); self.assertNotIn('-gfx', args); self.assertNotIn('PW_CHILDREN=1', env)

    def test_beamng_first_start_finds_its_settings(self):
        """1.4.8 (#8): the game's own settings files before its first start: 1080p, Low, online features and telemetry off. A file
        that is there is the player's; another game or the launcher's folder gets none."""
        self.runtime()
        exe = 'Bin64/BeamNG.drive.x64.exe'
        data = self.work / 'prospero/prefixes/steam-220/drive_c/users/prospero/AppData/Local/BeamNG'
        local, cloud = data / 'BeamNG.drive/current/settings/settings.json', data / 'BeamNG.drive/current/settings/cloud/settings.json'
        copy = data / 'BeamNG.drive.cloud/settings/cloud/settings.json'
        def one(start=exe, sibling='Bin64/crashrpt.dll', **override):
            self.fresh(); self.install(exe=False, dll=False, extra=((start, self.exes[('none', APPID)]), sibling))
            if override: self.assertEqual(self.h('override', **override)['rc'], 0)
            return again(start)
        def again(start=exe):
            r = self.run_launch(exe=start.replace('/', '\\')); self.assertEqual(r['prepare']['rc'], 0, r); return r
        r = one(); self.assertTrue(r['recipe'][0] & 32, r)
        got = json.loads(local.read_text())
        self.assertEqual((got['GraphicDisplayResolutions'], got['GraphicDisplayModes'], got['GraphicOverallQuality']), ('1920 1080', 'Borderless', 'Low'))
        self.assertEqual({v for k, v in got.items() if k.endswith('Quality')}, {'Low', 'Disabled', 'Off'})
        self.assertFalse([k for k in got if 'GPU' in k or 'Driver' in k])
        for path in (cloud, copy): self.assertEqual(json.loads(path.read_text()), {'onlineFeatures': 'disable', 'telemetry': 'disable'})
        local.write_text('{"GraphicOverallQuality":"High"}'); cloud.write_text('{"onlineFeatures":"enable"}')
        r = again(); self.assertFalse(any(b & 32 for b in r['recipe']), r)
        self.assertEqual((local.read_text(), cloud.read_text()), ('{"GraphicOverallQuality":"High"}', '{"onlineFeatures":"enable"}'))
        cloud.unlink(); copy.write_text('{"onlineFeatures":"enable"}'); again()      # the cloud copy alone is the player's too
        self.assertFalse(cloud.exists()); self.assertEqual(copy.read_text(), '{"onlineFeatures":"enable"}')
        for size, want in (((1280, 720), '1280 720'), ((3840, 2160), '1920 1080')):
            with self.subTest(size=size):
                one(desktop_w=size[0], desktop_h=size[1]); self.assertEqual(json.loads(local.read_text())['GraphicDisplayResolutions'], want)
        one('Bin64/Other.exe'); self.assertFalse(data.exists())
        one(sibling='Bin64/other.dll'); self.assertFalse(data.exists())

    def test_beamng_return_from_direct_level_to_menu(self):
        """Removing the level in the profile must also remove it from the next Wine launch."""
        sys.path.insert(0, str(ROOT / 'tests'))
        import make_cef_pe as C
        self.runtime(caps=('return', 'exit', 'child_processes', 'chromium_memory', 'vkd3d'))
        exe = 'Bin64/BeamNG.drive.x64.exe'
        image = make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d12.dll')).build()
        cef = C.libcef(arch=64, version=(150, 0, 20, 0))
        self.install(exe=False, dll=False, extra=((exe, image), 'Bin64/crashrpt.dll', ('Bin64/libcef.dll', cef)))
        menu = '-nocrashreport -gfx d3d12'
        for extra in (' -level smallgrid', '', ''):
            self.assertEqual(self.h('override', children=1, arguments=menu + extra)['rc'], 0)
            self.assertEqual(self.run_launch(exe=exe)['prepare']['rc'], 0)
            args, = [line for line in self.profile_text().splitlines() if line.startswith('arguments = ')]
            self.assertTrue(args.startswith('arguments = ' + menu + extra), args)
            self.assertEqual(args.count('-nocrashreport'), 1)
            self.assertEqual('-level' in args, bool(extra))
            self.assertNotIn('-vehicle', args)
            self.assertIn('--in-process-gpu', args)
            self.assertIn('PW_CEF_BUDGET=1', self.env_lines())
            self.parses_in_the_fork()

        # The tested Freeroam profile limits CPU count independently of map
        # selection. A subsequent launch must keep both CEF and the override.
        self.assertEqual(self.h('override', env_a='PW_CPU_CORES=6')['rc'], 0)
        for _ in range(2):
            self.assertEqual(self.run_launch(exe=exe)['prepare']['rc'], 0)
            self.assertEqual([e for e in self.env_lines() if e.startswith('PW_CPU_CORES=')],
                             ['PW_CPU_CORES=6'])
            self.assertIn('PW_CHILDREN=1', self.env_lines())
            self.assertIn('PW_CEF_BUDGET=1', self.env_lines())
            self.assertNotIn('PW_SUD=1', self.env_lines())
            self.assertIn('arguments = ' + menu, self.profile_text())
            self.assertNotIn('-level', self.profile_text())
            self.assertNotIn('-vehicle', self.profile_text())
            self.parses_in_the_fork()

    def test_beamng_vulkan_choice_survives_cef_and_graphics_defaults(self):
        """BeamNG selects its renderer via the last -gfx, independently of Wine DLL overrides."""
        sys.path.insert(0, str(ROOT / 'tests'))
        import make_cef_pe as C
        fork = json.loads((ROOT / 'third_party/prospero-win/UPSTREAM.json').read_text())['fork']
        self.runtime(caps=fork['capabilities'], version=PRIVATE_RUNTIME)
        exe = 'Bin64/BeamNG.drive.x64.exe'
        image = make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d12.dll', 'dxgi.dll')).build()
        cef = C.libcef(arch=64, version=(150, 0, 20, 0))
        self.local_dir = self.local_game(name='BeamNG.drive', exe='BeamNG.drive.exe')
        (self.local_dir / 'Bin64').mkdir()
        (self.local_dir / exe).write_bytes(image)
        (self.local_dir / 'Bin64/crashrpt.dll').write_bytes(b'MZ')
        (self.local_dir / 'Bin64/libcef.dll').write_bytes(cef)
        path = self.work / 'prospero/profiles/local-5.profile'
        for renderer in ('d3d12', 'vk', 'vk breadcrumbs', 'd3d12'):
            with self.subTest(renderer=renderer):
                requested = '-nocrashreport -gfx ' + renderer
                self.assertEqual(self.h('override', appid=LOCAL_ID, arguments=requested, children=1,
                                        env_a='PW_CPU_CORES=6')['rc'], 0)
                self.assertEqual(self.local_launch('prepare', local_exe=exe)['prepare']['rc'], 0)
                text = path.read_text()
                profile = text.splitlines()
                args, = [line.split(' = ', 1)[1] for line in profile if line.startswith('arguments = ')]
                self.assertTrue(args.startswith(requested + ' '), args)
                self.assertEqual(args.split().count('-gfx'), 1)
                self.assertNotIn('-gfxfallback', args)
                self.assertNotIn('-level', args)
                self.assertNotIn('-vehicle', args)
                self.assertIn('--in-process-gpu', args)
                self.assertIn('--enable-features=NetworkServiceInProcess2', args)
                overrides, = [line for line in profile if line.startswith('dll_overrides = ')]
                self.assertIn('d3d12,d3d12core=n,b', overrides)
                self.assertNotIn('vulkan', overrides.lower())
                for entry in ('PW_CPU_CORES=6', 'PW_CHILDREN=1', 'PW_CEF_BUDGET=1',
                              'PW_CHROMIUM_MEMORY=1', 'PW_PS5_HIGH_RESERVE_SHIFT=1'):
                    self.assertIn(entry, self.env_lines(text))
                parsed = self.contract('profile', path, self.work / 'prospero/input', fork=True)
                self.assertEqual(parsed['status'], PW_OK, parsed)

    def test_beamng_auxiliary_d3d11_uses_patched_runtime(self):
        names = ('d3d8.dll', 'd3d9.dll', 'd3d10core.dll', 'd3d11.dll', 'dxgi.dll')
        old = {f'drive_c/windows/{d}/{n}': f'old {d} {n}'.encode()
               for d in ('system32', 'syswow64') for n in names}
        fork = json.loads((ROOT / 'third_party/prospero-win/UPSTREAM.json').read_text())['fork']
        rt = self.runtime(caps=fork['capabilities'],version=PRIVATE_RUNTIME,template_extra=old)
        for arch in ('x64', 'x86'):
            (rt / 'dxvk3' / arch).mkdir(parents=True,exist_ok=True)
            for n in names:
                (rt / 'dxvk3' / arch / n).write_bytes(f'three {arch} {n}'.encode())
        dll = rt / 'beamng-dxvk/x64/d3d11.dll'
        dll.parent.mkdir(parents=True)
        dll.write_bytes(b'MZ corrected D3D11')
        exe = 'Bin64/BeamNG.drive.x64.exe'
        image = make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d12.dll', 'dxgi.dll')).build()
        self.local_dir = self.local_game(name='BeamNG.drive', exe='BeamNG.drive.exe')
        (self.local_dir / 'Bin64').mkdir()
        (self.local_dir / exe).write_bytes(image)
        (self.local_dir / 'Bin64/crashrpt.dll').write_bytes(b'MZ')
        self.assertEqual(self.h('override', appid=LOCAL_ID, arguments='-gfx vk',children=1)['rc'], 0)
        dst = self.work / 'prospero/prefixes/local-5/drive_c/windows/system32/d3d11.dll'
        for i in range(2):
            r = self.local_launch('prepare',local_exe=exe)
            self.assertEqual(r['prepare']['rc'],0,r)
            self.assertEqual(dst.read_bytes(),dll.read_bytes(),(r["dxvk3"],r["dxvk3_failed"],r["profile"]["graphics"]))
            self.assertIn('-gfx vk',(self.work / 'prospero/profiles/local-5.profile').read_text())
        self.assertEqual(self.h('override', appid=LOCAL_ID, arguments='-gfx vk',graphics=1,dxvk=3)['rc'],0)
        self.assertEqual(self.local_launch('prepare',local_exe=exe)['prepare']['rc'],0)
        self.assertEqual(dst.read_bytes(),b'three x64 d3d11.dll')

    def test_beamng_no_unbounded_fallback_when_helper_profile_is_full(self):
        self.runtime(caps=('return', 'exit', 'child_processes', 'chromium_memory'))
        exe = 'bin/BeamNG.drive.x64.exe'
        self.install(exe=False, dll=False, extra=((exe, self.exes[('none', APPID)]), 'bin/crashrpt.dll', 'bin/libcef.dll'))
        self.assertEqual(self.h('override', children=1, env_fill=4, env_a='PW_CHILDREN_MAX=5')['rc'], 0)
        self.assertEqual(self.run_launch(exe=exe)['prepare']['error'], E['PROFILE'])

    def test_dxmd_high_reservation_for_gog_and_epic(self):
        self.runtime(caps=('return', 'exit'))
        exe, sibling = 'retail/DXMD.exe', 'retail/Tobii.EyeX.Client.dll'
        key = 'PW_PS5_HIGH_RESERVE_GB='
        for provider, appid in [('gog-5', (2 << 28) | 5), ('epic-7', EPIC_ID)]:
            with self.subTest(provider=provider):
                game = self.private / 'games' / provider
                (game / 'retail').mkdir(parents=True)
                (game / exe).write_bytes(make_test_pe.make_game(
                    arch=64, imports=('kernel32.dll', 'd3d11.dll'), tls=True).build())
                (game / sibling).write_bytes(b'MZ')
                epic = appid == EPIC_ID
                opts = dict(launch_exe=exe) if epic else dict(gog_exe=exe, gog_workdir='retail', gog_args='')
                self.assertEqual(self.h('epicrecord' if epic else 'gogrecord', game, exe, sibling,
                                        appid=appid, **opts)['rc'], 0)
                def prepare():
                    r = self.epic_launch('prepare') if epic else self.h('prepare', appid=appid, game=game)
                    self.assertEqual(r['prepare']['rc'], 0, r)
                    text = (self.work / 'prospero/profiles' / (provider + '.profile')).read_text()
                    return [e for e in self.env_lines(text) if e.startswith(key)]
                self.assertEqual(prepare(), [key + '896'])
                (game / sibling).unlink()
                self.assertEqual(prepare(), [])
                (game / sibling).write_bytes(b'MZ')
                self.assertEqual(self.h('override', appid=appid, env_a=key + '512')['rc'], 0)
                self.assertEqual(prepare(), [key + '512'])

    def test_icewind_gog_and_local_without_store_metadata_share_automatic_settings(self):
        self.runtime(caps=('return', 'exit', 'wine_d3d_config'))
        for provider in ('local', 'gog'):
            with self.subTest(provider=provider):
                game = self.local_game() if provider == 'local' else self.private / 'games' / 'gog-5'
                game.mkdir(parents=True, exist_ok=True)
                (game / 'IWD2.exe').write_bytes(make_test_pe.make_game(
                    arch=32, imports=('kernel32.dll', 'ddraw.dll', 'dinput.dll'), tls=True).build())
                (game / 'icewind2.ini').write_text('[Program Options]\nBitsPerPixel=32\n')
                if provider == 'local':
                    self.local_dir = game
                    result = self.local_launch('prepare', local_exe='IWD2.exe')
                else:
                    appid = (2 << 28) | 5
                    self.assertEqual(self.h('gogrecord', game, 'IWD2.exe', 'icewind2.ini', appid=appid,
                                            gog_exe='IWD2.exe', gog_workdir='', gog_args='')['rc'], 0)
                    result = self.h('prepare', appid=appid, game=game)
                self.assertEqual(result['prepare']['rc'], 0, result)
                text = (self.work / 'prospero/profiles' / f'{provider}-5.profile').read_text()
                win = 'Z:' + str(game).replace('/', '\\')
                self.assertIn('executable = ' + win + '\\IWD2.exe\n', text)
                self.assertIn('working_directory = ' + win + '\n', text)
                self.assertIn('WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048', self.env_lines(text))
                self.assertIn(self.WINED3D_DLLS, text)
                self.assertIn('mode = keyboard\n', text)
                self.assertIn('mouse = right_stick\n', text)

    def test_local_icewind_uses_vulkan_with_game_ini_and_respects_graphics_override(self):
        self.runtime(caps=('return', 'exit', 'wine_d3d_config'))
        self.local_dir = self.local_game()
        (self.local_dir / 'IWD2.exe').write_bytes(self.exes[('ddraw', APPID)])
        (self.local_dir / 'goggame-1.info').write_text(json.dumps({'playTasks': [
            {'type': 'FileTask', 'category': 'game', 'isPrimary': True, 'path': 'IWD2.exe'}]}))
        profile = self.work / 'prospero/profiles/local-5.profile'
        result = self.local_launch('prepare')
        self.assertEqual(result['prepare']['rc'], 0, result)
        self.assertNotIn('renderer=vulkan', profile.read_text())
        (self.local_dir / 'icewind2.ini').write_text('[Alias]\n')
        result = self.local_launch('prepare')
        self.assertEqual(result['prepare']['rc'], 0, result)
        text = profile.read_text()
        self.assertIn('graphics = dxvk\n', text)
        self.assertIn('WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048', self.env_lines(text))
        self.assertEqual(self.local_launch('override', graphics=2)['rc'], 0)
        result = self.local_launch('prepare')
        self.assertEqual(result['prepare']['rc'], 0, result)
        self.assertIn('graphics = opengl\n', profile.read_text())
        self.assertNotIn('renderer=vulkan', profile.read_text())

    def test_local_batch_override_uses_the_program_and_working_directory(self):
        self.runtime()
        self.local_dir = self.local_game()
        (self.local_dir / 'bin').mkdir()
        (self.local_dir / 'Moon Lander.exe').rename(self.local_dir / 'bin/Moon Lander.exe')
        (self.local_dir / 'launch.cmd').write_text('@echo off\ncd /d "%~dp0bin"\nstart "" "Moon Lander.exe" -wrapper "a b"\n')
        self.assertEqual(self.local_launch('override', exe_override='launch.cmd')['rc'], 0)
        result = self.local_launch('prepare', local_exe='bin/Moon Lander.exe')
        self.assertEqual(result['prepare']['rc'], 0, result)
        profile = (self.work / 'prospero/profiles/local-5.profile').read_text()
        self.assertIn('executable = Z:' + str(self.local_dir / 'bin/Moon Lander.exe').replace('/', '\\'), profile)
        self.assertIn('working_directory = Z:' + str(self.local_dir / 'bin').replace('/', '\\'), profile)
        self.assertIn('-wrapper "a b"', profile)
        self.assertEqual(result['profile']['executable'], 'launch.cmd')
        (self.local_dir / 'launch.cmd').write_text('"bin/Moon Lander.exe"\n')
        result = self.local_launch('prepare', local_exe='bin/Moon Lander.exe')
        self.assertEqual(result['prepare']['rc'], 0, result)
        profile = (self.work / 'prospero/profiles/local-5.profile').read_text()
        self.assertIn('working_directory = Z:' + str(self.local_dir).replace('/', '\\') + '\n', profile)
        (self.local_dir / 'launch.cmd').write_text('call complex.cmd\n')
        result = self.local_launch('prepare', local_exe='bin/Moon Lander.exe')
        self.assertEqual(result['prepare']['error'], E['EXECUTABLE'], result)

    def test_local_gog_play_task_is_used_before_exe_ranking(self):
        self.runtime()
        self.local_dir = self.local_game()
        (self.local_dir / 'bin').mkdir()
        (self.local_dir / 'bin/Play.exe').write_bytes((self.local_dir / 'Moon Lander.exe').read_bytes())
        (self.local_dir / 'goggame-1.info').write_text(json.dumps({'playTasks': [
            {'type': 'FileTask', 'category': 'game', 'isPrimary': True, 'path': 'bin/Play.exe',
             'workingDir': 'bin', 'arguments': '-chosen "a b"'}]}))
        result = self.local_launch('prepare')
        self.assertEqual(result['prepare']['rc'], 0, result)
        self.assertEqual(result['profile']['executable'], 'bin/Play.exe')
        profile = (self.work / 'prospero/profiles/local-5.profile').read_text()
        self.assertIn('-chosen "a b"', profile)

    def test_local_batch_override_starts_in_its_own_folder(self):
        """Review L4: a .bat picked by the player (no working-directory override) resolves against its own folder, like a
        double click in Explorer - the same result as the scan's pick."""
        self.runtime()
        self.local_dir = self.local_game()
        (self.local_dir / 'bin').mkdir()
        (self.local_dir / 'Moon Lander.exe').rename(self.local_dir / 'bin/Moon Lander.exe')
        (self.local_dir / 'bin/run.bat').write_text('@echo off\r\n"Moon Lander.exe" -x\r\n')
        self.assertEqual(self.local_launch('override', exe_override='bin/run.bat')['rc'], 0)
        result = self.local_launch('prepare', local_exe='bin/Moon Lander.exe')
        self.assertEqual(result['prepare']['rc'], 0, result)
        profile = (self.work / 'prospero/profiles/local-5.profile').read_text()
        self.assertIn('executable = Z:' + str(self.local_dir / 'bin/Moon Lander.exe').replace('/', '\\'), profile)
        self.assertIn('working_directory = Z:' + str(self.local_dir / 'bin').replace('/', '\\'), profile)
        self.assertIn('-x', profile)

    def test_local_gog_task_prefers_the_base_game_over_dlc(self):
        """Review L5: with DLC .info files next to the base game's, the one with gameId == rootGameId wins (not the
        lexicographically smallest ID)."""
        self.runtime()
        self.local_dir = self.local_game()
        (self.local_dir / 'bin').mkdir()
        exe = (self.local_dir / 'Moon Lander.exe').read_bytes()
        (self.local_dir / 'bin/Play.exe').write_bytes(exe)
        (self.local_dir / 'bin/Expansion.exe').write_bytes(exe)
        task = lambda path: {'type': 'FileTask', 'category': 'game', 'isPrimary': True, 'path': path}
        (self.local_dir / 'goggame-1111.info').write_text(json.dumps(
            {'gameId': '1111', 'rootGameId': '2222', 'playTasks': [task('bin/Expansion.exe')]}))
        (self.local_dir / 'goggame-1000.info').write_text(json.dumps({'gameId': '1000', 'rootGameId': '2222'}))
        (self.local_dir / 'goggame-2222.info').write_text(json.dumps(
            {'gameId': '2222', 'rootGameId': '2222', 'playTasks': [task('bin/Play.exe')]}))
        result = self.local_launch('prepare')
        self.assertEqual(result['prepare']['rc'], 0, result)
        self.assertEqual(result['profile']['executable'], 'bin/Play.exe')
        # Without rootGameId anywhere: the numerically smallest ID (9 before 10), not the string order.
        for f in self.local_dir.glob('goggame-*.info'):
            f.unlink()
        (self.local_dir / 'goggame-10.info').write_text(json.dumps({'playTasks': [task('bin/Expansion.exe')]}))
        (self.local_dir / 'goggame-9.info').write_text(json.dumps({'playTasks': [task('bin/Play.exe')]}))
        result = self.local_launch('prepare')
        self.assertEqual(result['prepare']['rc'], 0, result)
        self.assertEqual(result['profile']['executable'], 'bin/Play.exe')

    def test_local_drive_missing(self):
        self.runtime()
        self.local_dir = self.local_game()
        r = self.local_launch('prepare', locate=3)
        self.assert_failed(r, E['NOT_INSTALLED'], STAGE['INSTALL'], 'Nośnik z grą jest niedostępny')
        self.assertEqual(r['prepare']['errno'], errno.ENODEV)
        r = self.local_launch('prepare', local_fail=1)
        self.assert_failed(r, E['NOT_INSTALLED'], STAGE['LICENSE'])

    def test_local_no_exe(self):
        self.runtime()
        self.local_dir = self.local_game()
        r = self.local_launch('prepare', local_exe='')
        self.assert_failed(r, E['EXECUTABLE'], STAGE['EXECUTABLE'], 'wybierz plik w profilu gry')

    def test_local_unsupported(self):
        self.runtime()
        self.local_dir = self.local_game()
        r = self.local_launch('prepare', local_problem=2)
        self.assert_failed(r, E['UNSUPPORTED'], STAGE['LICENSE'], 'anti-cheat')
        self.assertFalse((self.work / 'prospero/profiles/local-5.profile').exists())

    def test_local_unsupported_scan_but_player_override_wins(self):
        # Review: the scan's UNSUPPORTED verdict is about its own pick; the player's executable is judged by its own imports.
        self.runtime()
        self.local_dir = self.local_game()
        (self.local_dir / 'bin').mkdir()
        (self.local_dir / 'bin/Offline.exe').write_bytes(make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d11.dll')).build())
        self.assertEqual(self.local_launch('override', exe_override='bin/Offline.exe')['rc'], 0)
        r = self.local_launch('prepare', local_problem=2)
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(r['profile']['executable'], 'bin/Offline.exe')

    def test_local_without_ops_refused(self):
        self.runtime()
        self.local_dir = self.local_game()
        r = self.local_launch('prepare', local=0)
        self.assertEqual((r['prepare']['rc'], r['prepare']['error']), (-1, E['UNAVAILABLE']), r)
        self.assertEqual(r['local_calls'], 0)
        self.assertEqual(self.local_launch('files', local=0)['rc'], 1)

    def test_local_no_steamworks_no_unwrap(self):
        self.runtime()
        self.local_dir = self.local_game(steam_api=True)
        (self.local_dir / 'Moon Lander.exe').write_bytes(self.exes[('3.1', APPID)])   # SteamStub-wrapped copy from a PC
        before = self.tree(self.local_dir)
        r = self.local_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['prepare']['steamworks'], r['prepare']['unwrapped'], r['profile']['unwrapped']), (0, 0, ''))
        self.assertEqual(self.tree(self.local_dir), before)               # nothing written, moved or removed in the game folder

    # ---- item 33b (PEERS_2026-11-16): local copies of Steam games the signed-in account owns ----------------
    def local_steam_copy(self, dll=True, imports=('kernel32.dll', 'd3d11.dll', 'steam_api64.dll'), delay=(), switch='1'):
        game = self.local_game()
        (game / 'Moon Lander.exe').write_bytes(make_test_pe.make_game(arch=64, imports=imports, delay=delay, tls=True).build())
        self.valve64 = valve_stub(64, b'\0SteamClient017\0SteamUser021\0' + os.urandom(3000))
        if dll:
            (game / 'steam_api64.dll').write_bytes(self.valve64)
        if switch is not None:                                                  # the player's per-game opt-in (profile env line)
            self.assertEqual(self.h('override', appid=LOCAL_ID, env_a='PW_LOCAL_STEAM=%s' % switch)['rc'], 0)
        return game

    def test_item33b_switch_unset_leaves_the_copy_unread_and_unchanged(self):
        """Writing into the copy's folder breaks docs/LOCAL_GAMES.md's rule, so without PW_LOCAL_STEAM in the profile an owned
        copy is neither inspected nor changed (as before 1.2.0)."""
        self.runtime()
        self.local_dir = self.local_steam_copy(switch=None)
        before = self.tree(self.local_dir)
        r = self.local_launch('prepare', steamid=STEAMID, local_steam=4000, stub_appid=4000, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['prepare']['steamworks'], r['steam_local'], r['steam_gate']), (0, 0, -1, -1), r)
        self.assertEqual(self.tree(self.local_dir), before)
        self.assertEqual(self.h('override', appid=LOCAL_ID, env_a='PW_LOCAL_STEAM=yes')['rc'], 0)   # not a known value: unset
        r = self.local_launch('prepare', steamid=STEAMID, local_steam=4000, stub_appid=4000, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['steam_local'], r['steam_gate']), (0, -1, -1), r)
        self.assertEqual(self.tree(self.local_dir), before)

    def test_item33b_owned_local_copy_gets_the_layer_and_loses_it_with_the_licence(self):
        self.runtime()
        self.local_dir = self.local_steam_copy()
        before = self.tree(self.local_dir)
        steam = dict(steamid=STEAMID, local_steam=4000, stub_appid=4000)
        for owns, gate in ((0, 2), (-1, 3), (-2, 3)):                       # not owned / unknown: the copy as it was
            r = self.local_launch('prepare', owns_stub=owns, **steam)
            self.assertEqual((r['prepare']['rc'], r['steam_gate'], r['steam_local']), (0, gate, 13), r)
            self.assertEqual(self.tree(self.local_dir), before)
        r = self.local_launch('prepare', **steam, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['prepare']['steamworks'], r['steam_gate']), (0, 1, 1), r)
        self.assertEqual((self.local_dir / 'steam_api64.dll').read_bytes(), self.emu64)
        self.assertEqual((self.local_dir / 'steam_api64.dll.orig').read_bytes(), self.valve64)
        self.assertEqual((self.local_dir / 'steam_settings/steam_appid.txt').read_text(), '4000\n')
        self.assertIn('account_steamid=%d' % STEAMID, (self.local_dir / 'steam_settings/configs.user.ini').read_text())
        r = self.local_launch('prepare', **steam, owns_stub=0)                  # licence gone: Valve's library back
        self.assertEqual((r['prepare']['rc'], r['steam_gate']), (0, 2), r)
        self.assertEqual((self.local_dir / 'steam_api64.dll').read_bytes(), self.valve64)
        self.assertFalse((self.local_dir / 'steam_settings').exists())
        r = self.local_launch('prepare', local_steam=4000, stub_appid=4000, owns_stub=1)   # signed out (steamid=0): untouched
        self.assertEqual((r['prepare']['rc'], r['steam_gate'], r['steam_local']), (0, 5, -1), r)
        self.assertEqual((self.local_dir / 'steam_api64.dll').read_bytes(), self.valve64)
        # the way back: PW_LOCAL_STEAM=0 puts an earlier layer back (no account needed), nothing else is written
        r = self.local_launch('prepare', **steam, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['steam_gate']), (0, 1), r)
        self.assertEqual((self.local_dir / 'steam_api64.dll').read_bytes(), self.emu64)
        self.assertEqual(self.h('override', appid=LOCAL_ID, env_a='PW_LOCAL_STEAM=0')['rc'], 0)
        r = self.local_launch('prepare', local_steam=4000, stub_appid=4000, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['steam_gate'], r['steam_local']), (0, 6, 13), r)   # READY: Valve's again
        contents = lambda: {k: v[1] for k, v in self.tree(self.local_dir).items()}
        self.assertEqual(contents(), {k: v[1] for k, v in before.items()})
        after = self.tree(self.local_dir)
        r = self.local_launch('prepare', **steam, owns_stub=1)                  # off, owned: nothing written at all
        self.assertEqual((r['prepare']['rc'], r['prepare']['steamworks'], r['steam_gate']), (0, 0, 6), r)
        self.assertEqual(self.tree(self.local_dir), after)

    def test_item33b_copy_without_steam_api_gets_one_and_its_own_appid_wins(self):
        self.runtime()
        self.local_dir = self.local_steam_copy(dll=False)
        (self.local_dir / 'steam_appid.txt').write_text('4000\n')
        r = self.local_launch('prepare', steamid=STEAMID, local_steam=77, stub_appid=4000, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['steam_gate'], r['steam_local']), (0, 1, 11), r)     # READY, steam_appid.txt
        self.assertEqual((self.local_dir / 'steam_api64.dll').read_bytes(), self.emu64)
        self.assertTrue((self.local_dir / 'steam_api64.dll.ps5steam-added').is_file())
        # a delay-loaded steam_api starts without the library: nothing added
        self.local_dir = self.local_steam_copy(dll=False, imports=('kernel32.dll', 'd3d11.dll'), delay=('steam_api64.dll',))
        for name in ('steam_api64.dll', 'steam_api64.dll.ps5steam-added'):
            (self.local_dir / name).unlink(missing_ok=True)
        r = self.local_launch('prepare', steamid=STEAMID, local_steam=4000, stub_appid=4000, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['steam_local'], r['steam_gate']), (0, 1, -1), r)      # NONE (0*10 + steam_appid.txt): nothing to do
        self.assertFalse((self.local_dir / 'steam_api64.dll').exists())

    def test_item33b_coldclientloader_copy_starts_its_game_with_the_library_layer(self):
        """Cooking Simulator's PC setup: the scan picked gbe's steamclient_loader_x64.exe; ColdClientLoader.ini names the game
        and its AppID - the launch starts that program and Valve's library gets the layer (the loader cannot run here)."""
        self.runtime()
        self.local_dir = self.local_steam_copy()
        (self.local_dir / 'steamclient_loader_x64.exe').write_bytes(make_test_pe.make_game(arch=64, imports=('kernel32.dll',)).build())
        (self.local_dir / 'ColdClientLoader.ini').write_text('[SteamClient]\r\nExe=moon lander.exe\r\nAppId=4000\r\n')
        r = self.local_launch('prepare', local_exe='steamclient_loader_x64.exe', steamid=STEAMID, stub_appid=4000, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['steam_gate'], r['steam_local']), (0, 1, 12), r)
        self.assertEqual(r['profile']['executable'], 'Moon Lander.exe')
        self.assertEqual((self.local_dir / 'steam_api64.dll').read_bytes(), self.emu64)

    def test_item33b_other_emulator_in_the_copy_is_left_alone(self):
        self.runtime()
        self.local_dir = self.local_steam_copy()
        (self.local_dir / 'steam_emu.ini').write_text('[Settings]\n')
        before = self.tree(self.local_dir)
        r = self.local_launch('prepare', steamid=STEAMID, local_steam=4000, stub_appid=4000, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['steam_local'], r['steam_gate']), (0, 33, -1), r)
        self.assertEqual(self.tree(self.local_dir), before)

    # ---- happy paths --------------------------------------------------------------------------
    def test_unity_stub_exe_takes_the_graphics_api_of_unityplayer(self):
        # Console 2026-10-26 (art of rally): the Unity .exe imports no graphics API; "Automatycznie" gave wined3d/OpenGL.
        self.runtime()
        self.install(stub='unity')
        (self.game / 'bin/UnityPlayer.dll').write_bytes(self.unity_player)
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(r['profile']['graphics'], 1, r)       # GAME_GRAPHICS_DXVK
        self.assertIn('graphics = dxvk', self.profile_text())
        # Unity 2021+ (112 Operator, console 2026-11-15): the player imports only OPENGL32 and loads Direct3D 11 at run time;
        # OpenGL gave wined3d's d3d11 and a video player that never started - DXVK with -force-d3d11 instead.
        gl_player = make_test_pe.make_game(arch=64, imports=("kernel32.dll", "opengl32.dll"), tls=True).build()
        (self.game / 'bin/UnityPlayer.dll').write_bytes(gl_player)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertIn('graphics = dxvk\n', text); self.assertIn('-force-d3d11', text)

    def test_engines_beside_the_program_choose_graphics_and_arguments(self):
        """Playden's engine rules (docs/GAME_PROFILES.md 2c): LÖVE, Java, HashLink with sdl.hdll and XNA draw with OpenGL,
        HashLink with directx.hdll and GameMaker with DXVK; Unity gets -force-d3d11 on DXVK, Godot --rendering-driver vulkan;
        a player's own device word is kept."""
        self.runtime()
        cases = (('unity', ('bin/love.dll',), 'opengl'), ('unity', ('bin/jre/bin/java.dll',), 'opengl'),
                 ('unity', ('bin/libhl.dll', 'bin/sdl.hdll'), 'opengl'), ('unity', ('bin/hlboot.dat', 'bin/directx.hdll'), 'dxvk'),
                 ('unity', ('bin/data.win',), 'dxvk'), ('xna', (), 'opengl'))
        for stub, extra, graphics in cases:
            with self.subTest(stub=stub, extra=extra):
                shutil.rmtree(self.game, ignore_errors=True); shutil.rmtree(self.work / 'prospero/profiles', ignore_errors=True)
                shutil.rmtree(self.private / 'profiles', ignore_errors=True)
                self.install(stub=stub, extra=extra)
                r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
                self.assertIn(f'graphics = {graphics}\n', self.profile_text())
                self.assertIn('arguments = -windowed\n', self.profile_text())
        # Unity with its player: Direct3D 11 on DXVK; the player's own -force-vulkan stays alone.
        shutil.rmtree(self.game, ignore_errors=True)
        self.install(stub='unity')
        (self.game / 'bin/UnityPlayer.dll').write_bytes(self.unity_player)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('arguments = -windowed -force-d3d11\n', self.profile_text())
        r = self.run_launch(args='-force-vulkan'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('arguments = -force-vulkan\n', self.profile_text())
        # Godot: <stem>.pck beside the program; its OpenGL import keeps graphics = opengl.
        shutil.rmtree(self.game, ignore_errors=True)
        self.install(stub='opengl', extra=(('bin/Game.pck', b'GDPC'),))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertIn('graphics = opengl\n', text); self.assertIn('arguments = -windowed --rendering-driver vulkan\n', text)

    def test_unreal_game_with_accelbyte_blackbox_gets_dx11_on_dxvk(self):
        """AccelByte BlackBox SDK in an Unreal Engine game (docs/GAME_PROFILES.md 2c; an Epic UE 4.27 game crashed in
        blackbox-core.dll's Direct3D 12 back buffer hook): DXVK and -dx11, checked at every start from the files beside the
        game; the player's graphics choice and an API word in the arguments win; no BlackBox, no change."""
        D3D12_LINE = 'dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b\n'
        DXVK_LINE = 'dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n\n'
        EXE = 'Proj/Binaries/Win64/Proj-Win64-Shipping.exe'
        self.runtime(caps=('return', 'exit', 'vkd3d'))
        self.install(exe=False, dll=False, extra=((EXE, self.exes[('d3d12_dyn', APPID)]),
                                                  ('Proj/Binaries/Win64/steam_api64.dll', self.orig64),
                                                  'Proj/Plugins/BlackBoxSDK/BlackBoxSDK.uplugin', 'Engine/Binaries/ThirdParty/x.txt'))
        launch = lambda **o: self.run_launch(exe=EXE.replace('/', '\\'), **o)
        r = launch(); self.assertEqual((r['prepare']['rc'], r['profile']['detected_graphics']), (0, 4), r)
        text = self.profile_text()
        self.assertIn(DXVK_LINE, text); self.assertIn('graphics = dxvk\n', text); self.assertIn('arguments = -windowed -dx11\n', text)
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual(c['status'], PW_OK, c)
        # An API word of the game's own arguments (any case): nothing added, the detected Direct3D 12 path stays.
        for args in ('-DX12', '-windowed -vulkan', '-d3d11'):
            with self.subTest(args=args):
                r = launch(args=args); self.assertEqual(r['prepare']['rc'], 0, r)
                text = self.profile_text(); self.assertIn(D3D12_LINE, text); self.assertIn(f'arguments = {args}\n', text)
        # The player's graphics choice wins.
        self.assertEqual(self.h('override', graphics=4)['rc'], 0)
        r = launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text(); self.assertIn(D3D12_LINE, text); self.assertIn('arguments = -windowed\n', text)
        shutil.rmtree(self.private / 'profiles', ignore_errors=True)   # the choice back to automatic (no override bit)
        # Looked up at every start: without the plugin folder no change; blackbox-core.dll beside the program is enough.
        shutil.rmtree(self.game / 'Proj/Plugins')
        r = launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text(); self.assertIn(D3D12_LINE, text); self.assertIn('arguments = -windowed\n', text)
        (self.game / 'Proj/Binaries/Win64/BlackBox-Core.dll').write_bytes(b'MZ blackbox')
        r = launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text(); self.assertIn(DXVK_LINE, text); self.assertIn('arguments = -windowed -dx11\n', text)

    # ---- night 2026-11-16: PEERS A20 (NW.js), A21 (system facts), A22 (engine rules), A24 (recipes) -----------------------
    NWJS_WORDS = '--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox --js-flags=--max-old-space-size=1024'

    def fresh(self):
        shutil.rmtree(self.game, ignore_errors=True); shutil.rmtree(self.work / 'prospero/profiles', ignore_errors=True)
        shutil.rmtree(self.private / 'profiles', ignore_errors=True); shutil.rmtree(self.work / 'prospero/prefixes', ignore_errors=True)

    def env_lines(self, text=None):
        return [l[6:] for l in (text or self.profile_text()).splitlines() if l.startswith('env = ')]

    def test_nwjs_games_get_dxvk_one_process_words_and_chromium_memory(self):
        """A20 (docs/GAME_PROFILES.md 2e; PC5 nwjs_dir, Playden's nwjs defaults, written anew): nw.dll, nw_elf.dll, nw.pak or
        package.nw beside the program -> DXVK and the one-process words (Chromium's helper processes never start in a PS5
        title); PW_CHROMIUM_MEMORY=1 only for a runtime declaring chromium_memory; the player's own --single-process set is
        left alone, a word already there is not repeated; the profile parses in the fork's title."""
        self.runtime(caps=('return', 'exit', 'vkd3d'))
        for marker in ('bin/nw.dll', 'bin/nw_elf.dll', 'bin/nw.pak', 'bin/package.nw', 'bin/package.nw/package.json'):
            with self.subTest(marker=marker):
                self.fresh(); self.install(stub='unity', dll=False, extra=(marker,))
                r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
                text = self.profile_text()
                self.assertIn('graphics = dxvk\n', text); self.assertIn(f'arguments = -windowed {self.NWJS_WORDS}\n', text)
                self.assertNotIn('PW_CHROMIUM_MEMORY', text); self.assertEqual(r['engine_rule'], [1], r)
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)
        self.assertEqual(c['status'], PW_OK, c)
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=('return', 'exit', 'vkd3d', 'chromium_memory'))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('PW_CHROMIUM_MEMORY=1', self.env_lines())
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)
        self.assertEqual(c['status'], PW_OK, c)
        # The player's own words: --single-process -> nothing added; another V8 limit -> that word kept, the rest added.
        r = self.run_launch(args='--single-process --foo'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('arguments = --single-process --foo\n', self.profile_text())
        r = self.run_launch(args='--js-flags=--max-old-space-size=2048 --NO-SANDBOX'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('arguments = --js-flags=--max-old-space-size=2048 --NO-SANDBOX --single-process --in-process-gpu --disable-gpu-sandbox\n',
                      self.profile_text())
        # The profile names PW_CHROMIUM_MEMORY itself: its value stays, no second line.
        self.assertEqual(self.h('override', env_a='PW_CHROMIUM_MEMORY=0')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual([l for l in self.env_lines() if l.startswith('PW_CHROMIUM')], ['PW_CHROMIUM_MEMORY=0'])
        # Not NW.js: no words, no memory rules.
        self.fresh(); self.install(stub='unity', dll=False)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('single-process', self.profile_text()); self.assertNotIn('PW_CHROMIUM', self.profile_text())

    def test_cef_apps_get_the_one_process_words_and_chromium_memory(self):
        """CEF (2026-11-16, Antstream Arcade): libcef.dll beside the program -> Chromium's one-process words (its utility and
        renderer processes never start in a PS5 title; CEF then crashed on a lock of an object it never made), without the
        NW.js V8 limit and without changing the graphics; PW_CHROMIUM_MEMORY=1 on a runtime with chromium_memory; the player's
        own --single-process is left alone; NW.js keeps its own words; the profile parses in the fork's title."""
        cef = '--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox'
        self.runtime(caps=('return', 'exit', 'vkd3d', 'chromium_memory'))
        self.fresh(); self.install(stub='unity', dll=False, extra=('bin/libcef.dll',))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertIn(f'arguments = -windowed {cef}\n', text)
        self.assertNotIn('max-old-space-size', text)
        self.assertIn('PW_CHROMIUM_MEMORY=1', self.env_lines())
        self.assertEqual(r['engine_rule'], [6], r)
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)
        self.assertEqual(c['status'], PW_OK, c)
        r = self.run_launch(args='--single-process'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('arguments = --single-process\n', self.profile_text())
        # NW.js beside CEF: the NW.js words, once.
        self.fresh(); self.install(stub='unity', dll=False, extra=('bin/libcef.dll', 'bin/nw.dll'))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn(f'arguments = -windowed {self.NWJS_WORDS}\n', self.profile_text())

    def test_cef_proxy_in_the_game_folder_with_the_version_rule_and_rollback(self):
        """C39 P0 (src/cef_proxy.c, pe_helpers/cef/): a CEF game's libcef.dll becomes our proxy (the real one kept as
        libcef_pcgl_real.dll, all its exports forwarded), rebuilt when a game update brings a new library; from Chromium 138 on
        the words leave out --single-process (one renderer instead); [debug] env PW_CEF_PROXY=0 puts the real library back;
        with helper processes (children) the proxy stays (it keeps Chromium multi-process itself). A libcef.dll that is not a
        PE stays as it is."""
        sys.path.insert(0, str(ROOT / 'tests'))
        import make_cef_pe as C
        self.runtime(caps=('return', 'exit', 'chromium_memory'))
        real120, real139 = C.libcef(arch=64, version=(120, 1, 10, 0)), C.libcef(arch=64, version=(139, 0, 2, 0))
        lib, kept = self.game / 'bin/libcef.dll', self.game / 'bin/libcef_pcgl_real.dll'
        self.fresh(); self.install(stub='unity', dll=False, extra=(('bin/libcef.dll', real120),))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(kept.read_bytes(), real120)
        proxy = lib.read_bytes(); self.assertIn(b'ps5pcgl-cef/', proxy); self.assertLess(len(proxy), 1024 * 1024)
        self.assertIn('arguments = -windowed --single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox\n', self.profile_text())
        self.assertEqual((r['engine_rule'], r['cef_proxy'], r['cef_proxy_failed']), ([6], [1], -1), r)   # 1 installed
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(lib.read_bytes(), proxy)                               # the same proxy, not rewritten
        self.assertEqual(r['cef_proxy'], [0], r)
        # The release hook (verify, update, move, uninstall) puts the real library back - the providers' file lists know only
        # libcef.dll (review 2026-11-16); the next launch installs the same proxy again.
        self.assertEqual(self.h('release', 3, game=self.game)['rc'], 0)
        self.assertEqual(lib.read_bytes(), real120); self.assertFalse(kept.exists())
        self.assertEqual(self.h('release', 4, game=self.game)['rc'], 0)            # nothing left to restore: unchanged
        self.assertEqual(lib.read_bytes(), real120); self.assertFalse(kept.exists())
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((lib.read_bytes(), kept.read_bytes(), r['cef_proxy']), (proxy, real120, [1]), r)
        # A game update: the new library is the real one now, Chromium 139 -> no --single-process.
        lib.write_bytes(real139)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(kept.read_bytes(), real139); self.assertIn(b'ps5pcgl-cef/', lib.read_bytes())
        self.assertEqual(r['cef_proxy'], [101], r)                              # installed + Chromium 138 or later
        self.assertIn('arguments = -windowed --in-process-gpu --no-sandbox --disable-gpu-sandbox --renderer-process-limit=1\n',
                      self.profile_text())
        self.parses_in_the_fork()
        # Rollback from the profile: the real library back under its name, the words by its version still.
        self.assertEqual(self.h('override', env_a='PW_CEF_PROXY=0')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(lib.read_bytes(), real139); self.assertFalse(kept.exists())
        self.assertIn('--renderer-process-limit=1', self.profile_text())
        self.assertIn('PW_CEF_PROXY=0', self.env_lines())
        self.assertEqual(r['cef_proxy'], [113], r)                              # restored + off + 138 or later
        # Helper processes on (a runtime with child_processes): the proxy stays (unchanged), no one-process words.
        self.assertEqual(self.h('override', env_a='PW_CEF_PROXY=1')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(kept.read_bytes(), real139); self.assertEqual(r['cef_proxy'], [101], r); proxy139 = lib.read_bytes()
        shutil.rmtree(self.work / 'homebrew/PPSA99995'); self.runtime(caps=('return', 'exit', 'chromium_memory', 'child_processes'))
        self.assertEqual(self.h('override', children=1)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((lib.read_bytes(), kept.read_bytes(), r['cef_proxy']), (proxy139, real139, [100]), r)
        self.assertNotIn('--renderer-process-limit', self.profile_text())
        # A placeholder libcef.dll (not a PE): kept, the words as before.
        self.fresh(); self.install(stub='unity', dll=False, extra=('bin/libcef.dll',))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(lib.read_bytes(), b'MZ wrapper'); self.assertFalse(kept.exists())
        self.assertEqual((r['cef_proxy'], r['cef_proxy_failed']), ([], errno.EINVAL), r)

    # ---- night 2026-11-16/17: PEERS B27 (WineD3D modes, WINE_D3D_CONFIG), 24 rest (RE3 Seamless HD, Baldur's Gate II), C31/C36/C39 --------
    WINED3D_DLLS = 'dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=b\n'

    def fork_takes_wine_d3d_config(self):
        """The fork series in the project parses WINE_D3D_CONFIG once the wined3d group's title change is integrated (runtime .23)."""
        return any('WINE_D3D_CONFIG' in p.read_text(errors='replace') for p in (ROOT / 'third_party/prospero-win/patches').glob('*.patch'))

    def parses_in_the_fork(self, needs_d3d=False):
        if needs_d3d and not self.fork_takes_wine_d3d_config():
            return
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)
        self.assertEqual(c['status'], PW_OK, c)

    def test_wined3d_modes_write_wine_d3d_config_only_for_a_runtime_with_wine_d3d_config(self):
        """B27 (docs/GAME_PROFILES.md 2g; PC5 pc5_profile_text_at, written anew): "WineD3D na Vulkanie" (graphics 5) = Wine's own
        Direct3D 8-11 (dll_overrides ...=b, graphics = dxvk: no Zink) and WINE_D3D_CONFIG=renderer=vulkan; "Tylko 2D" (6) = GDI and
        renderer=no3d; a 32-bit program also gets VideoMemorySize=2048. Only with wine_d3d_config (runtime .23): without it the
        first is wined3d on OpenGL (graphics = opengl), the second plain GDI, no line (an older title refuses the name), and the
        profile's own WINE_D3D_CONFIG line is left out too. The profile's own line wins; diag 896 tells what happened."""
        caps = ('return', 'exit', 'vkd3d')
        self.runtime(caps=caps)
        self.install(stub='d3d9_32', dll=False)
        self.assertEqual(self.h('override', graphics=5, env_a='WINE_D3D_CONFIG=renderer=gl')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertIn('graphics = opengl\n', text); self.assertNotIn('WINE_D3D_CONFIG', text); self.assertNotIn('dxgi=b', text)
        self.assertEqual(r['wined3d'], [3], r)
        self.parses_in_the_fork()
        self.assertEqual(self.h('override', graphics=6)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('graphics = gdi\n', self.profile_text()); self.assertNotIn('WINE_D3D_CONFIG', self.profile_text())
        shutil.rmtree(self.private / 'profiles', ignore_errors=True); shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=caps + ('wine_d3d_config',))
        self.assertEqual(self.h('override', graphics=5)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertIn('graphics = dxvk\n', text); self.assertIn(self.WINED3D_DLLS, text)
        self.assertIn('WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048', self.env_lines(text))
        self.assertFalse([l for l in self.env_lines(text) if l.startswith('DXVK_CONFIG')])   # no DXVK budget for wined3d
        self.assertEqual(r['wined3d'], [11], r)
        self.parses_in_the_fork(needs_d3d=True)
        self.assertEqual(self.h('override', graphics=6)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertIn('graphics = gdi\n', text); self.assertNotIn('dxgi=b', text)
        self.assertIn('WINE_D3D_CONFIG=renderer=no3d,VideoMemorySize=2048', self.env_lines(text)); self.assertEqual(r['wined3d'], [12], r)
        # The profile's own line wins (no second line), kept with the capability.
        self.assertEqual(self.h('override', env_a='WINE_D3D_CONFIG=renderer=gl')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual([l for l in self.env_lines() if l.startswith('WINE_D3D')], ['WINE_D3D_CONFIG=renderer=gl']); self.assertEqual(r['wined3d'], [5], r)
        # A 64-bit program: no VideoMemorySize.
        self.fresh(); self.install(stub='none', dll=False)
        self.assertEqual(self.h('override', graphics=5)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('WINE_D3D_CONFIG=renderer=vulkan', self.env_lines()); self.assertEqual(r['wined3d'], [1], r)
        # Automatic graphics: nothing of this.
        self.fresh(); self.install(stub='d3d9_32', dll=False)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('WINE_D3D_CONFIG', self.profile_text()); self.assertEqual(r['wined3d'], [], r)

    def test_fixes_table_rows_in_order_with_profile_and_way_back(self):
        """PEERS C40 (src/game_fixes.c, docs/GAME_PROFILES.md 2h): the fixes table of a Steam game - its env line for the
        graphics (DXVK here: not the Mesa one) after the profile's, before the engine rules' and with the DXVK budget kept;
        DLL load orders after the graphics table (a native-only one only with the DLL there); its words after the player's
        (a row whose first word is there gives way) and none once the player chose the arguments; registry values before
        the recipe's; PW_GAME_FIXES=0 turns it all off. Diagnostic 900: bits only."""
        self.runtime()
        self.install(stub='d3d9_32', dll=False)
        r = self.run_launch(fixes=1); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text(); env = self.env_lines(text)
        self.assertIn('DXVK_FIXTEST=1', env); self.assertNotIn('MESA_EXTENSION_MAX_YEAR=2003', env)
        self.assertTrue([l for l in env if l.startswith('DXVK_CONFIG=')], env)            # the budget line kept its place
        self.assertLess(env.index('DXVK_FIXTEST=1'), [i for i, l in enumerate(env) if l.startswith('DXVK_CONFIG')][0])
        self.assertIn('dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;winmm=n,b;ddraw=n,b\n', text)   # no d3dx9_43: not there
        self.assertIn('arguments = -windowed -fixarg 1\n', text)
        user = (self.work / 'prospero/prefixes/steam-220/user.reg').read_text()
        self.assertRegex(user, r'\[Software\\\\Wine\] \d+\n(?:"[^\n]*\n)*"Version"="win7"\n')
        self.assertEqual(r['game_fixes_failed'], errno.EINVAL, r)                         # the test template's system.reg is no Wine hive
        self.assertEqual(r['game_fixes'], [128 | 1 | 2 | 4 | 256 | 512], r)                # found, env, DLL, words, absent, yielded
        (self.work / 'prospero/prefixes/steam-220/system.reg').write_text('WINE REGISTRY Version 2\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        (self.game / 'bin/d3dx9_43.dll').write_bytes(b'MZ d3dx')
        r = self.run_launch(fixes=1); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertRegex((self.work / 'prospero/prefixes/steam-220/system.reg').read_text(), r'\[Software\\\\FixTest\] \d+\n"Lang"=dword:00000001\n')
        self.assertEqual(r['game_fixes'], [8, 128 | 1 | 2 | 4 | 512], r)
        self.assertIn('dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;winmm=n,b;d3dx9_43=n;ddraw=n,b\n', self.profile_text())
        # The profile's own line wins; the player's Wine ddraw wins; the player's arguments: no words of the table.
        self.assertEqual(self.h('override', env_a='DXVK_FIXTEST=7', ddraw=1, arguments='-own')['rc'], 0)
        r = self.run_launch(fixes=1); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text(); env = self.env_lines(text)
        self.assertIn('DXVK_FIXTEST=7', env); self.assertNotIn('DXVK_FIXTEST=1', env)
        self.assertIn('dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;winmm=n,b;d3dx9_43=n;ddraw=b\n', text)
        self.assertIn('arguments = -own\n', text)
        # The way back: PW_GAME_FIXES=0 in the profile's env - no row at all (the line itself goes to the title, which ignores it).
        self.assertEqual(self.h('override', env_b='PW_GAME_FIXES=0')['rc'], 0)
        r = self.run_launch(fixes=1); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertNotIn('winmm', text); self.assertIn('PW_GAME_FIXES=0', self.env_lines(text)); self.assertEqual(r['game_fixes'], [16], r)
        # Without the test table (the generated one has no Steam 220): nothing, no diagnostic.
        self.fresh(); self.install(stub='d3d9_32', dll=False)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('winmm', self.profile_text()); self.assertEqual(r['game_fixes'], [], r)

    def test_wined3d_recipes_re3_seamless_hd_baldurs_gate_2_and_heroes_4(self):
        """PEERS 24 rest + B27 (PC5 recipes "wine_vulkan"/"wine_2d"): Resident Evil 3 with Seamless HD (bio3hd.asi beside the
        program) -> Wine's own Direct3D 9 on Vulkan; Baldur's Gate II (BGMain.exe) -> renderer=vulkan over its detected graphics;
        HoMM IV -> GDI and renderer=no3d. 32-bit: VideoMemorySize=2048. Without wine_d3d_config the RE3 recipe is skipped as a
        whole and the others write no line (as on .22); the player's graphics choice turns the renderer off."""
        def one(exe, data, extra=(), **opts):
            self.fresh(); self.install(exe=False, dll=False, extra=((exe, data),) + tuple(extra))
            r = self.run_launch(exe=exe.replace('/', '\\'), **opts); self.assertEqual(r['prepare']['rc'], 0, r)
            return r, self.profile_text()
        self.runtime(caps=('return', 'exit'))
        r, text = one('bio3/bio3.exe', self.exes[('d3d9_32', APPID)], extra=('bio3/bio3hd.asi',))
        self.assertIn('graphics = dxvk\n', text); self.assertNotIn('WINE_D3D', text); self.assertEqual((r['recipe'], r['wined3d']), ([], []), r)
        r, text = one('bg2/BGMain.exe', self.exes[('ddraw', APPID)])
        self.assertNotIn('WINE_D3D', text); self.assertEqual(r['wined3d'], [3], r)
        r, text = one('heroes4.exe', self.exes[('ddraw', APPID)])
        self.assertIn('graphics = gdi\n', text); self.assertNotIn('WINE_D3D', text); self.assertEqual((r['recipe'], r['wined3d']), ([1], [3]), r)
        shutil.rmtree(self.work / 'homebrew/PPSA99995'); self.runtime(caps=('return', 'exit', 'wine_d3d_config'))
        r, text = one('bio3/bio3.exe', self.exes[('d3d9_32', APPID)], extra=('bio3/bio3hd.asi',))
        self.assertIn('graphics = dxvk\n', text); self.assertIn(self.WINED3D_DLLS, text)
        self.assertEqual(self.env_lines(text)[-1:], ['WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048'])
        self.assertEqual((r['recipe'], r['wined3d']), ([1 | 128], [11]), r)
        self.parses_in_the_fork(needs_d3d=True)
        r, text = one('bg2/BGMain.exe', self.exes[('ddraw', APPID)])
        self.assertIn('WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048', self.env_lines(text))
        self.assertNotIn('dxgi=b', text); self.assertEqual((r['recipe'], r['wined3d']), ([128], [11]), r)
        r, text = one('heroes4.exe', self.exes[('ddraw', APPID)])
        self.assertIn('graphics = gdi\n', text); self.assertIn('WINE_D3D_CONFIG=renderer=no3d,VideoMemorySize=2048', self.env_lines(text))
        self.assertEqual((r['recipe'], r['wined3d']), ([1 | 128], [12]), r)
        # The player's graphics: OpenGL on HoMM IV -> no renderer; WineD3D on Vulkan wins over the 2D recipe.
        self.assertEqual(self.h('override', graphics=2)['rc'], 0)
        r = self.run_launch(exe='heroes4.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('graphics = opengl\n', self.profile_text()); self.assertNotIn('WINE_D3D', self.profile_text())
        self.assertEqual(self.h('override', graphics=5)['rc'], 0)
        r = self.run_launch(exe='heroes4.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048', self.env_lines()); self.assertEqual(r['recipe'], [], r)

    def test_chromium_games_get_small_sections_and_safe_suspend_before_the_hand_off(self):
        """C36/C31 (runtime .23, off by default for every other game): NW.js and CEF games get PW_SMALL_SECTIONS=1 and
        PW_SAFE_SUSPEND=1 - each only while the DXVK budget and LC_ALL still fit after it; for NW.js the launcher hand-off (two
        lines) comes after them, a CEF program (maybe a launcher) keeps the hand-off first, as on .22. The profile's own line wins
        (=0). Never PW_SMALL_SECTIONS next to PW_CHILDREN=1 (helper processes share unnamed sections). At most 5 lines; the
        profile parses in the fork's title."""
        caps = ('return', 'exit', 'vkd3d', 'chromium_memory', 'game_locale')
        # Env values end at 95 bytes: a short work folder (as the console's /data paths), so the hand-off lines fit.
        shutil.rmtree(self.work, ignore_errors=True)
        self.work = Path(tempfile.mkdtemp(prefix='gl', dir='/tmp'))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0']:
            (self.work / d).mkdir()
        self.private = self.work / 'data/ps5steam'
        self.game = self.private / 'games' / f'steam-{APPID}'
        self.runtime(caps=caps)
        # CEF: the hand-off's two lines first (as on .22), then what still fits - here PW_SMALL_SECTIONS only (64: one left out).
        self.fresh(); self.install(stub='unity', dll=False, extra=('bin/libcef.dll',))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        env = self.env_lines()
        self.assertEqual([l.split('=')[0] for l in env], ['PW_CHROMIUM_MEMORY', 'PW_SMALL_SECTIONS', 'PW_HANDOFF', 'PW_HANDOFF_DIR', 'LC_ALL'], env)
        self.assertEqual(r['switches'], [1 | 64], r)
        self.parses_in_the_fork()
        # NW.js: both switches, then the DXVK budget and LC_ALL; no room left for the hand-off.
        self.fresh(); self.install(stub='unity', dll=False, extra=('bin/nw.dll',))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        env = self.env_lines()
        names = [l.split('=')[0] for l in env]
        self.assertEqual(names, ['PW_CHROMIUM_MEMORY', 'PW_SMALL_SECTIONS', 'PW_SAFE_SUSPEND', 'DXVK_CONFIG', 'LC_ALL'], env)
        self.assertEqual(r['switches'], [3], r)
        self.parses_in_the_fork()
        # The profile's own PW_SMALL_SECTIONS=0: kept, no second line; the other switch still comes.
        self.assertEqual(self.h('override', env_a='PW_SMALL_SECTIONS=0')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        env = self.env_lines()
        self.assertEqual([l for l in env if l.startswith('PW_SMALL')], ['PW_SMALL_SECTIONS=0']); self.assertIn('PW_SAFE_SUSPEND=1', env)
        # Four lines of the profile: no room for either (the budget and LC_ALL first).
        self.assertEqual(self.h('override', env_fill=3)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('PW_SMALL_SECTIONS=1', self.env_lines()); self.assertIn(64, r['switches'], r)
        # Not Chromium: none of them, the hand-off as before.
        self.fresh(); self.install(stub='unity', dll=False)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertNotIn('PW_SMALL_SECTIONS', text); self.assertNotIn('PW_SAFE_SUSPEND', text); self.assertIn('env = PW_HANDOFF=', text)
        self.assertEqual(r['switches'], [], r)
        # A Chromium game without LC_ALL (no game_locale): the switches, the budget, and still no room for the hand-off's two lines.
        shutil.rmtree(self.work / 'homebrew/PPSA99995'); self.runtime(caps=('return', 'exit', 'chromium_memory'))
        self.fresh(); self.install(stub='unity', dll=False, extra=('bin/nw.dll',))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual([l.split('=')[0] for l in self.env_lines()], ['PW_CHROMIUM_MEMORY', 'PW_SMALL_SECTIONS', 'PW_SAFE_SUSPEND', 'DXVK_CONFIG'])

    def test_profile_helper_lines_only_next_to_helper_processes(self):
        """C39 P4 (Playden's [helper] idea, written anew): the profile's [debug] env PW_HELPER=C:/dir/x.exe and optional
        PW_HELPER_READY=[seconds:]path (the fork's title starts that program before the game, native/pw_children_helper.c) stay only
        next to PW_CHILDREN=1 and in the title's form; otherwise both lines go (diag 897 bit 256), kept = bit 128. The profile parses
        in the fork's title."""
        self.runtime(caps=('return', 'exit', 'child_processes'))
        self.install(stub='unity', dll=False)
        self.assertEqual(self.h('override', children=1, env_a='PW_HELPER=C:/steam/steam.exe',
                                env_b='PW_HELPER_READY=60:steam/host.ready')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        env = self.env_lines()
        self.assertEqual(env[:3], ['PW_HELPER=C:/steam/steam.exe', 'PW_HELPER_READY=60:steam/host.ready', 'PW_CHILDREN=1'], env)
        self.assertEqual(r['switches'], [4 | 128], r)
        self.parses_in_the_fork()
        # Without a ready file: PW_HELPER alone.
        self.assertEqual(self.h('override', env_a='PW_HELPER=C:/Steam-Host_2/host.EXE', env_b='PW_DIR_WATCH=1')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('PW_HELPER=C:/Steam-Host_2/host.EXE', self.env_lines()); self.assertEqual(r['switches'], [4 | 128], r)
        # Helper processes off: both lines go, the others stay.
        self.assertEqual(self.h('override', children=0, env_a='PW_HELPER=C:/steam/steam.exe',
                                env_b='PW_HELPER_READY=steam/host.ready')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('PW_HELPER', self.profile_text()); self.assertNotIn('PW_CHILDREN', self.profile_text())
        self.assertEqual(r['switches'], [256], r)
        self.parses_in_the_fork()
        # On, but not in the title's form: a .dll, a ".." part, a wait over 120 s, a ready file without its program.
        for a, b in (('PW_HELPER=C:/steam/steam.dll', 'PW_DIR_WATCH=1'), ('PW_HELPER=C:/steam/../x.exe', 'PW_DIR_WATCH=1'),
                     ('PW_HELPER=C:/steam/steam.exe', 'PW_HELPER_READY=121:r'), ('PW_DIR_WATCH=1', 'PW_HELPER_READY=r'),
                     ('PW_HELPER=steam.exe', 'PW_DIR_WATCH=1'), ('PW_HELPER=C:/s/s.exe', 'PW_HELPER_READY=../r')):
            self.assertEqual(self.h('override', children=1, env_a=a, env_b=b)['rc'], 0, (a, b))
            r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
            env = self.env_lines()
            self.assertFalse([l for l in env if l.startswith('PW_HELPER')], (a, b, env)); self.assertIn('PW_CHILDREN=1', env)
            self.assertEqual(r['switches'], [4 | 256], (a, b, r))
        # The player's PW_CHILDREN=1 line counts as well; a runtime without child_processes drops PW_CHILDREN and so the helper.
        self.assertEqual(self.h('override', children=0, env_a='PW_CHILDREN=1', env_b='PW_HELPER=C:/steam/steam.exe')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(self.env_lines()[:2], ['PW_CHILDREN=1', 'PW_HELPER=C:/steam/steam.exe']); self.assertEqual(r['switches'], [128], r)
        shutil.rmtree(self.work / 'homebrew/PPSA99995'); self.runtime(caps=('return', 'exit'))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('PW_HELPER', self.profile_text()); self.assertNotIn('PW_CHILDREN', self.profile_text())
        self.assertEqual(r['switches'], [256], r)

    def test_denuvo_direct_system_calls_and_cpu_cores(self):
        """1.4.5 (docs/DENUVO.md): "Denuvo: bezpośrednie wywołania" writes [debug] env PW_SUD=1 and lets a game refused only as Denuvo
        start; "Rdzenie CPU" writes PW_CPU_CORES=4|6|8. Every runtime (the PW_ family; an older Wine ignores both); the profile's own
        line of the same name wins; diag 897 bits 512 / 1024. The player's own "Niewspierana" still refuses. Review: the Denuvo game
        starts only on a runtime whose Wine reads PW_SUD (0.2.0-ps5pcgl.39 or later, by its version: the capability word is full)."""
        self.runtime()
        self.install(stub='denuvo')
        self.assert_failed(self.run_launch(), E['UNSUPPORTED'], STAGE['DRM'], 'Denuvo')
        self.assertEqual(self.h('override', sud=1, cpu_cores=2)['rc'], 0)
        for version in ('0.2.0-ps5steam1', '0.2.0-ps5pcgl.38', '0.2.0-ps5steam.39'):   # too old, or the old name
            with self.subTest(version=version):
                shutil.rmtree(self.work / 'homebrew/PPSA99995'); self.runtime(version=version)
                self.assert_failed(self.run_launch(), E['UNSUPPORTED'], STAGE['DRM'], 'Denuvo')
        shutil.rmtree(self.work / 'homebrew/PPSA99995'); self.runtime(version=PRIVATE_RUNTIME)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        shutil.rmtree(self.work / 'homebrew/PPSA99995'); self.runtime(version='0.2.0-ps5pcgl.39')
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        # Review: only when the final [debug] env asks for SUD - not with the profile's own PW_SUD=0, nor without a free line.
        self.assertEqual(self.h('override', env_a='PW_SUD=0')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], -1, r); self.assertEqual(r['prepare']['error'], E['UNSUPPORTED'], r)
        self.assertEqual(self.h('override', env_a='PW_X=1', env_fill=5)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], -1, r); self.assertEqual(r['prepare']['error'], E['UNSUPPORTED'], r)
        shutil.rmtree(self.private / 'profiles')
        self.assertEqual(self.h('override', sud=1, cpu_cores=2)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        env = self.env_lines(self.profile_text())
        self.assertIn('PW_SUD=1', env); self.assertIn('PW_CPU_CORES=6', env)
        self.assertIn(512 | 1024, [s & (512 | 1024) for s in r['switches']], r)
        self.assertEqual((r['profile']['compat'], r['profile']['drm']), (COMPAT_UNSUPPORTED, DRM_UNSUPPORTED))   # still shown as Denuvo
        # the player's own "Niewspierana" wins over the option
        self.assertEqual(self.h('override', compat=COMPAT_UNSUPPORTED)['rc'], 0)
        self.assert_failed(self.run_launch(), E['UNSUPPORTED'], STAGE['DRM'], 'oznaczone')
        # an ordinary game: no lines while both are off; cores alone; the profile's own PW_CPU_CORES line stays the player's
        shutil.rmtree(self.game); shutil.rmtree(self.private / 'profiles')
        self.install()
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertFalse([l for l in self.env_lines(self.profile_text()) if l.startswith(('PW_SUD', 'PW_CPU_CORES'))])
        self.assertEqual(self.h('override', cpu_cores=3)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        env = self.env_lines(self.profile_text())
        self.assertIn('PW_CPU_CORES=8', env); self.assertNotIn('PW_SUD=1', env)
        self.assertEqual(self.h('override', cpu_cores=3, env_a='PW_CPU_CORES=4')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual([l for l in self.env_lines(self.profile_text()) if l.startswith('PW_CPU_CORES')], ['PW_CPU_CORES=4'])

    def test_helper_processes_need_child_processes_and_keep_chromium_in_its_own_processes(self):
        """C39 "Procesy pomocnicze" (record version 13): PW_CHILDREN=1 only for a runtime declaring child_processes (bit 29); then
        CEF loses the one-process words and NW.js keeps only its V8 limit. Without the capability nothing changes (diag 897 bit 8)
        and the profile's own PW_CHILDREN line is left out as well."""
        cef = '--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox'
        self.runtime(caps=('return', 'exit', 'chromium_memory'))
        self.install(stub='unity', dll=False, extra=('bin/libcef.dll',))
        self.assertEqual(self.h('override', children=1, env_a='PW_CHILDREN=1')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('PW_CHILDREN', self.profile_text()); self.assertIn(f'arguments = -windowed {cef}\n', self.profile_text())
        self.assertIn(8, [s & 8 for s in r['switches']], r)
        shutil.rmtree(self.work / 'homebrew/PPSA99995'); self.runtime(caps=('return', 'exit', 'chromium_memory', 'child_processes'))
        self.assertEqual(self.h('override', env_a='PW_DIR_WATCH=1')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertEqual(self.env_lines(text)[:2], ['PW_DIR_WATCH=1', 'PW_CHILDREN=1']); self.assertIn('arguments = -windowed\n', text)
        # Never PW_SMALL_SECTIONS next to helper processes; CEF keeps two lines for the hand-off, so PW_SAFE_SUSPEND has no room (64).
        self.assertNotIn('PW_SMALL_SECTIONS', text); self.assertNotIn('PW_SAFE_SUSPEND', text)
        self.assertEqual(r['switches'], [4 | 32 | 64], r)
        self.parses_in_the_fork()
        self.fresh(); self.install(stub='unity', dll=False, extra=('bin/nw.dll',))
        self.assertEqual(self.h('override', children=1)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('arguments = -windowed --js-flags=--max-old-space-size=1024\n', self.profile_text())
        env = self.env_lines()
        self.assertIn('PW_CHILDREN=1', env); self.assertIn('PW_SAFE_SUSPEND=1', env); self.assertNotIn('PW_SMALL_SECTIONS=1', env)
        self.assertEqual(r['switches'], [4 | 32 | 2], r)
        self.parses_in_the_fork()
        # Off again: the one-process words come back, no PW_CHILDREN.
        self.assertEqual(self.h('override', children=0)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('PW_CHILDREN', self.profile_text()); self.assertIn(self.NWJS_WORDS, self.profile_text())
        self.assertIn('PW_SMALL_SECTIONS=1', self.env_lines())
        # The profile's own PW_CHILDREN=1 line (option off): kept with child_processes, and no PW_SMALL_SECTIONS=1 next to it.
        self.assertEqual(self.h('override', env_a='PW_CHILDREN=1')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        env = self.env_lines()
        self.assertEqual(env[:1], ['PW_CHILDREN=1']); self.assertNotIn('PW_SMALL_SECTIONS=1', env); self.assertIn('PW_SAFE_SUSPEND=1', env)

    def test_engine_rules_fna_monogame_sil_xna_and_watcom(self):
        """A22 (docs/GAME_PROFILES.md 2e): FNA without FNA3D and MonoGame's DesktopGL (SDL2, no SharpDX) -> OpenGL; SIL (FTL:
        SIL_WINDOWS_USE_ in the program) -> OpenGL even over Direct3D imports; XNA only with its game or graphics parts
        (Borderlands 2's launcher names Microsoft.Xna.Framework.Input: no rule); a 32-bit Watcom program -> the x86
        translator unless the player chose the CPU (never a 64-bit program)."""
        self.runtime()
        cases = (('dotnet', ('bin/FNA.dll',), 'opengl', [2]), ('dotnet', ('bin/FNA.dll', 'bin/FNA3D.dll'), 'auto', []),
                 ('dotnet', ('bin/MonoGame.Framework.dll', 'bin/SDL2.dll'), 'opengl', [3]),
                 ('dotnet', ('bin/MonoGame.Framework.dll', 'bin/SDL2.dll', 'bin/SharpDX.Direct3D11.dll'), 'auto', []),
                 ('dotnet', ('bin/MonoGame.Framework.dll',), 'auto', []),
                 ('xna', (), 'opengl', [5]), ('xna_input', (), 'auto', []),
                 ('sil', (), 'opengl', [4]), ('sil_mixed', (), 'opengl', [4]), ('mixed', (), 'dxvk', []))
        for stub, extra, graphics, rule in cases:
            with self.subTest(stub=stub, extra=extra):
                self.fresh(); self.install(stub=stub, dll=False, extra=extra)
                r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
                self.assertIn(f'graphics = {graphics}\n', self.profile_text()); self.assertEqual(r['engine_rule'], rule, r)
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual(c['status'], PW_OK, c)
        # Watcom: [runtime] cpu = translator for the 32-bit program; the player's native choice wins; 64-bit never.
        self.fresh(); self.install(stub='watcom', dll=False)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('cpu = translator\n', self.profile_text()); self.assertIn(10, r['engine_rule'], r)
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual(c['status'], PW_OK, c)
        self.assertEqual(self.h('override', cpu=1)['rc'], 0)   # GAME_CPU_NATIVE
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('cpu = native\n', self.profile_text())
        self.fresh(); self.install(stub='watcom64', dll=False)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('cpu = ', self.profile_text()); self.assertNotIn(10, r['engine_rule'])

    def test_renpy_stub_and_handed_player_choose_opengl(self):
        """Steam 877360 loads opengl32 through pygame_sdl2. Both the stub and the player need the same detection."""
        self.runtime(caps=('return', 'exit', 'vkd3d'))
        stub, player = 'Story.exe', 'lib/windows-i686/Story.exe'
        image = self.exes[('packed32', APPID)]
        files = {stub: image, player: image, 'renpy/__init__.py': b'', 'lib/windows-i686/libGLESv2.dll': self.engine_d3d9}
        self.install(exe=False, dll=False, record=False, extra=files.items())
        self.assertEqual(self.h('record', self.game, *files, appid=877360)['rc'], 0)
        for program, graphics in ((stub, 'opengl'), (player, 'opengl'), (player, 'dxvk')):
            if graphics == 'dxvk':
                self.assertEqual(self.h('override', appid=877360, graphics=1)['rc'], 0)
            elif program == player:
                self.assertEqual(self.h('override', appid=877360, exe_override=player)['rc'], 0)
            r = self.run_launch(appid=877360, exe=stub)
            self.assertEqual((r['prepare']['rc'], r['profile']['executable']), (0, program), r)
            self.assertEqual((r['engine_rule'], r['profile']['detected_graphics']), ([12], 2))
            self.assertIn(f'graphics = {graphics}\n', self.profile_text(877360))
        c = self.contract('profile', self.work / 'prospero/profiles/steam-877360.profile', self.work / 'prospero/input', fork=True)
        self.assertEqual(c['status'], PW_OK, c)

    def test_renpy_requires_both_directories_in_the_same_game(self):
        self.runtime(caps=('return', 'exit', 'vkd3d'))
        for platform in ('windows-x86_64', 'py2-windows-i686', 'PY3-Windows-x86_64', 'py3.12-windows-x86_64'):
            with self.subTest(platform=platform):
                self.fresh()
                player = f'bin/Lib/{platform}/Game.exe'
                self.install(stub='d3d12_dyn', dll=False, extra=('bin/RenPy/common/data', (player, self.exes[('none', APPID)])))
                for exe in ('bin/Game.exe', player):
                    r = self.run_launch(exe=exe)
                    self.assertEqual((r['prepare']['rc'], r['engine_rule']), (0, [12]), r)
                    self.assertIn('graphics = opengl\n', self.profile_text())
        marker, player = 'bin/renpy/common/data', 'bin/lib/windows-i686/Game.exe'
        for files in ((marker,), (player,), ('bin/renpy', player), (marker, 'bin/lib/windows-i686'),
                      (marker, 'bin/lib/py3-linux-x86_64/Game.exe'), (marker, 'bin/lib/windows-/Game.exe'),
                      (marker, 'bin/lib/not-windows-i686/Game.exe'), ('renpy/common/data', player)):
            with self.subTest(files=files):
                self.fresh(); self.install(dll=False, extra=files)
                r = self.run_launch()
                self.assertEqual((r['prepare']['rc'], r['engine_rule']), (0, []), r)
                self.assertIn('graphics = dxvk\n', self.profile_text())

    def test_opengl_only_program_draws_with_opengl_and_engine_rules_win(self):
        """Night 2026-11-16/17 (console, ARMA: Cold War Assault Remastered, GOG, Remastered\\PoseidonGame.exe, SDL + GL 3.3):
        a program importing OPENGL32 and none of d3d8/d3d9/d3d10*/d3d11/d3d12/dxgi/ddraw draws with OpenGL (engine rule 11),
        64- and 32-bit, even when the file names d3d12.dll (statically linked SDL) or the Agility SDK lies beside it - before,
        "Automatycznie" took the Direct3D 12 path and the game crashed in an empty opengl32. Direct3D or DirectDraw next to
        OpenGL: no rule. Unity (112 Operator: UnityPlayer.dll imports only OPENGL32, needs Direct3D 11) and Godot keep their
        rules; the player's graphics choice wins."""
        D3D12 = 'd3d12,d3d12core=n,b'
        self.runtime(caps=('return', 'exit', 'vkd3d'))
        cases = (('gl_only64', (), 'opengl', [11], 2), ('gl_only32', (), 'opengl', [11], 2),
                 ('gl_only64', (('bin/D3D12/D3D12Core.dll', b'MZ agility'),), 'opengl', [11], 2),
                 ('mixed', (), 'dxvk', [], 1), ('gl_ddraw', (), 'opengl', [], 2), ('opengl', (), 'opengl', [11], 2))
        for stub, extra, graphics, rule, detected in cases:
            with self.subTest(stub=stub, extra=extra):
                self.fresh(); self.install(stub=stub, dll=False, extra=extra)
                r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
                text = self.profile_text()
                self.assertIn(f'graphics = {graphics}\n', text); self.assertNotIn(D3D12, text)
                self.assertEqual((r['engine_rule'], r['profile']['detected_graphics']), (rule, detected), r)
                c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
                self.assertEqual(c['status'], PW_OK, c)
        # The player's own choice wins over the rule (DXVK here), and "Automatycznie" brings OpenGL back.
        self.assertEqual(self.h('override', graphics=1)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('graphics = dxvk\n', self.profile_text())
        # Unity wins: an OpenGL-only player (112 Operator) beside a stub without graphics imports is Direct3D 11 on DXVK.
        gl_player = make_test_pe.make_game(arch=64, imports=("kernel32.dll", "opengl32.dll"), tls=True).build()
        self.fresh(); self.install(stub='unity', dll=False, extra=(('bin/UnityPlayer.dll', gl_player),))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertIn('graphics = dxvk\n', text); self.assertIn('-force-d3d11', text); self.assertNotIn(11, r['engine_rule'], r)
        # Godot (<stem>.pck beside an OpenGL program) keeps its own rule and words; LÖVE its OpenGL hint - no rule 11.
        self.fresh(); self.install(stub='gl_only64', dll=False, extra=(('bin/Game.pck', b'GDPC'),))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('--rendering-driver vulkan', self.profile_text()); self.assertNotIn(11, r['engine_rule'], r)
        self.fresh(); self.install(stub='opengl', dll=False, extra=('bin/love.dll',))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('graphics = opengl\n', self.profile_text()); self.assertNotIn(11, r['engine_rule'], r)

    def test_start_file_list_is_kept_per_game_and_rebuilt_on_any_doubt(self):
        """O8 (docs/GAME_LAUNCH.md "Wykaz plików startowych"): the list of programs, Unity markers and hints built from the stored
        manifests is kept in .ps5steam/startfiles.bin (921 = 2) and used by the next Play while its key matches (921 = 1), with the
        same choice; a rewritten manifest (new inode/times), a damaged, cut, foreign or oversized list file, another game id, all
        rebuild it (2); a local game is never kept (3); a list that cannot be written still starts the game (4)."""
        self.runtime(); self.install(extra=('bin/UnityPlayer.dll', 'bin/SDL2.dll'))
        cache = self.game / '.ps5steam/startfiles.bin'
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['start_files'], r['start_files_failed'], r['start_files_ms']), ([2], -1, 1), r)
        self.assertTrue(cache.is_file()); first = self.profile_text(); data = cache.read_bytes()
        self.assertLessEqual(len(data), 8 + 32 + 20 + 1024 * 12 + 128 * 1024 + 8 * (3 + 260) + 32)
        self.assertNotIn(b'Gra Testowa', data)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['start_files'], r['start_files_ms']), ([1], 1), r)
        self.assertEqual(self.profile_text(), first); self.assertEqual(cache.read_bytes(), data)   # used, not written again
        # damaged in many ways: rebuilt and written again (the same bytes: the key and the list did not change)
        for broken in (data[:-1] + bytes([data[-1] ^ 1]), data[:100], b'', b'PS5SFL1\0' + data[8:40] + b'\xff' * (len(data) - 40),
                       data[:60] + b'\x00' * (len(data) - 92) + data[-32:], b'X' * (2 * 1024 * 1024)):
            with self.subTest(size=len(broken)):
                cache.write_bytes(broken)
                r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['start_files']), (0, [2]), r)
                self.assertEqual(cache.read_bytes(), data); self.assertEqual(self.profile_text(), first)
        # a manifest rewritten (an update or a repair writes it again): another key, rebuilt
        self.install(extra=('bin/UnityPlayer.dll', 'bin/SDL2.dll', 'bin/Tool.exe'))
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['start_files']), (0, [2]), r)
        self.assertNotEqual(cache.read_bytes(), data)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['start_files']), (0, [1]), r)
        # the same record, the manifest file alone replaced (another inode and times): rebuilt
        manifest = next((self.game / '.ps5steam').glob('manifest-*.bin')); copy = manifest.with_suffix('.new')
        copy.write_bytes(manifest.read_bytes()); os.utime(copy, ns=(10**18, 10**18)); copy.replace(manifest)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['start_files']), (0, [2]), r)
        # the list cannot be written (a folder in its place): the game still starts, nothing kept
        cache.unlink(); cache.mkdir()
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['start_files']), (0, [4]), r)
        cache.rmdir()
        # a manifest that is gone: no key, built from the record as before (which fails like before: not installed)
        for m in (self.game / '.ps5steam').glob('manifest-*.bin'): m.unlink()
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], -1, r); self.assertEqual(r['start_files'], [], r)

    def test_start_file_list_review_rules(self):
        """1.4.5 review (findings 2-4): a list with a valid digest but a name the install plan refuses ("..", absolute), a program
        that is not a regular file inside the game, or a link on its way, is rebuilt; a manifest replaced between the key and the
        list's use is a miss; a FIFO at the list's name never blocks (refused, rebuilt, the start goes on); removable storage
        (record target USB, or an exFAT/FAT file system) and a linked .ps5steam keep nothing."""
        import hashlib as _h
        self.runtime(); self.install(extra=('bin/UnityPlayer.dll', 'bin/SDL2.dll'))
        cache = self.game / '.ps5steam/startfiles.bin'
        r = self.run_launch(); self.assertEqual(r['start_files'], [2], r); data = cache.read_bytes()
        def forged(old, new):   # the same length, a recomputed digest: only the rules can refuse it
            body = data[:-32].replace(old, new); self.assertNotEqual(body, data[:-32]); return body + _h.sha256(body).digest()
        for old, new in ((b'bin/Game.exe', b'../x/Game.ex'), (b'bin/Game.exe', b'/bin/Game.ex'), (b'bin/SDL2.dll', b'bin/../x.dll')):
            with self.subTest(name=new):
                cache.write_bytes(forged(old, new))
                r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['start_files']), (0, [2]), r)
                self.assertEqual(cache.read_bytes(), data)
        # a kept program that is gone or a folder now: rebuilt (from the manifests, which still list it)
        (self.game / 'bin/Game.exe').rename(self.game / 'bin/Game.keep'); (self.game / 'bin/Game.exe').mkdir()
        r = self.run_launch(); self.assertEqual(r['start_files'], [2], r)
        (self.game / 'bin/Game.exe').rmdir(); (self.game / 'bin/Game.keep').rename(self.game / 'bin/Game.exe')
        r = self.run_launch(); self.assertEqual(r['start_files'], [1], r)   # the list written then is right again
        # a link on the way to a kept program: rebuilt
        (self.game / 'bin').rename(self.game / 'bin.real'); (self.game / 'bin').symlink_to(self.game / 'bin.real')
        r = self.run_launch(); self.assertIn(2, r['start_files'], r)
        (self.game / 'bin').unlink(); (self.game / 'bin.real').rename(self.game / 'bin')
        r = self.run_launch(); self.assertEqual(r['start_files'], [1], r)
        # the manifest replaced between the key and the list's use: a miss, built again with the new key
        r = self.run_launch(swap_manifest=1); self.assertEqual((r['prepare']['rc'], r['start_files']), (0, [2]), r)
        r = self.run_launch(); self.assertEqual(r['start_files'], [1], r)
        # a FIFO at the list's name: refused at once (no blocking read), the start goes on, nothing kept
        cache.unlink(); os.mkfifo(cache)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['start_files'], r['start_files_failed']), (0, [4], errno.EINVAL), r)
        cache.unlink()
        # removable storage: nothing kept
        for opts in ({'fs': 'exfat'}, {'fs': 'msdosfs'}, {'fs': ''}):
            with self.subTest(**opts):
                r = self.run_launch(**opts); self.assertEqual(r['start_files'], [3], r); self.assertFalse(cache.exists())
        self.assertEqual(self.h('record', self.game, 'bin/Game.exe', 'bin/steam_api64.dll', 'data/level.pak', target=17)['rc'], 0)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['start_files']), (0, [3]), r)

    def test_start_file_list_of_epic_games_and_never_of_local_games(self):
        self.runtime(); game = self.epic_game()
        r = self.epic_launch('prepare'); self.assertEqual(r['prepare']['rc'], 0, r); self.assertEqual(r['start_files'], [2], r)
        self.assertTrue((game / '.ps5steam/startfiles.bin').is_file())
        r = self.epic_launch('prepare'); self.assertEqual(r['prepare']['rc'], 0, r); self.assertEqual(r['start_files'], [1], r)
        self.local_dir = self.local_game()
        r = self.local_launch('prepare'); self.assertEqual(r['prepare']['rc'], 0, r); self.assertEqual(r['start_files'], [3], r)
        self.assertFalse((self.local_dir / '.ps5steam/startfiles.bin').exists())

    def test_dxvk_3_check_logs_the_file_systems_of_the_prefix_and_the_game(self):
        """O10 diagnostics (no quick path yet): with 3.1.1 wanted, one runtime.stage 920 = 10 x class(prefix) + class(game) from a
        fixed list (1 bfs, 2 nullfs, 3 exfat, 4 ufs, 5 msdosfs, 6 tmpfs, 7 pfs, 8 unionfs, 9 other, 0 unknown); never without it."""
        names = ('d3d8.dll', 'd3d9.dll', 'd3d10core.dll', 'd3d11.dll', 'dxgi.dll')
        old = {f'drive_c/windows/{d}/{n}': b'dxvk2' * 50 for d in ('system32', 'syswow64') for n in names}
        self.runtime(caps=('return', 'exit', 'dxvk3'), template_extra=old)
        rt = self.work / 'homebrew/PPSA99995'
        for arch in ('x64', 'x86'):
            (rt / 'dxvk3' / arch).mkdir(parents=True, exist_ok=True)
            for n in names: (rt / 'dxvk3' / arch / n).write_bytes(b'dxvk3' * 70)
        self.install()
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['fs']), (0, []), r)            # not asked: nothing
        self.assertEqual(self.h('override', dxvk=3)['rc'], 0)
        for name, value in (('nullfs', 22), ('exfat', 33), ('exfatfs', 33), ('bfs', 11), ('ufs', 44), ('msdosfs', 55), ('tmpfs', 66),
                            ('pfs', 77), ('unionfs', 88), ('zfs', 99), ('', 0)):
            with self.subTest(fs=name):
                r = self.run_launch(fs=name); self.assertEqual((r['prepare']['rc'], r['fs']), (0, [value]), r)
        r = self.run_launch(); self.assertEqual(len(r['fs']), 1, r); self.assertTrue(0 <= r['fs'][0] <= 99, r)   # the host's own
        # 1.4.5 review: /data (the private data root) and the game measured apart: mixed classes
        r = self.run_launch(fs=f'{self.private}=nullfs|{self.game}=exfat'); self.assertEqual((r['prepare']['rc'], r['fs']), (0, [23]), r)
        r = self.run_launch(fs=f'{self.private}=bfs|{self.game}=msdosfs'); self.assertEqual(r['fs'], [15], r)
        # the marker cannot be read (a folder in its place): the DXVK check fails, the sample is still there
        prefix = self.work / 'prospero/prefixes/steam-220'
        marker = prefix / 'drive_c/windows/.ps5pcgl-dxvk3'
        if marker.exists(): marker.unlink()
        marker.mkdir()
        r = self.run_launch(fs='nullfs'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['fs'], r['dxvk3_failed'] > 0), ([22], True), r)

    def test_dxvk_3_of_the_profile_reaches_the_prefix_and_goes_back(self):
        """C37 (runtime .23, capability dxvk3, docs/GAME_PROFILES.md 2g): "DXVK" = 3.1.1 copies the runtime's dxvk3/{x64,x86} DLLs
        into the prefix's system32/syswow64 for a game drawing through DXVK (diag 901 = 11); back to the default puts the
        template's 2.6.2 back (2); a game that never asked is left alone (no diag); OpenGL graphics or a runtime without dxvk3
        never get 3.1.1 (6 / 5), and the copies of an earlier start are taken back even then."""
        names = ('d3d8.dll', 'd3d9.dll', 'd3d10core.dll', 'd3d11.dll', 'dxgi.dll')
        old = {f'drive_c/windows/{d}/{n}': f'dxvk2 {d} {n}'.encode() * 50 for d in ('system32', 'syswow64') for n in names}
        caps3 = ('return', 'exit', 'dxvk3')
        self.runtime(caps=caps3, template_extra=old)
        rt = self.work / 'homebrew/PPSA99995'
        new = {}
        for arch, d in (('x64', 'system32'), ('x86', 'syswow64')):
            for n in names:
                (rt / 'dxvk3' / arch).mkdir(parents=True, exist_ok=True)
                new[f'drive_c/windows/{d}/{n}'] = f'dxvk3 {arch} {n}'.encode() * 70
                (rt / 'dxvk3' / arch / n).write_bytes(new[f'drive_c/windows/{d}/{n}'])
        prefix = self.work / 'prospero/prefixes/steam-220'
        def files():
            return {p: (prefix / p).read_bytes() if (prefix / p).exists() else None for p in old}
        self.install()
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['dxvk3'], r['dxvk3_failed']), ([], -1), r)            # never asked: nothing read, nothing said
        self.assertEqual(files(), old); self.assertIn('graphics = dxvk\n', self.profile_text())
        self.assertEqual(self.h('override', dxvk=3)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['dxvk3'], r['dxvk3_failed']), ([11], -1), r)
        self.assertEqual(files(), new); self.assertTrue((prefix / 'drive_c/windows/.ps5pcgl-dxvk3').exists())
        text = self.profile_text()                                                 # the title's profile does not change
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['dxvk3']), (0, [13]), r)
        self.assertEqual(self.profile_text(), text)
        # OpenGL chosen: no 3.1.1 for it, ours go back.
        self.assertEqual(self.h('override', graphics=2)['rc'], 0)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['dxvk3']), (0, [2]), r)
        self.assertEqual(files(), old)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['dxvk3']), (0, [6]), r)
        self.assertEqual(self.h('override', graphics=1)['rc'], 0)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['dxvk3']), (0, [11]), r)
        self.assertEqual(files(), new)
        # A runtime without dxvk3 (rollback to .22): the copies of 3.1.1 go back by the marker.
        self.runtime(caps=('return', 'exit'), template_extra=old)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['dxvk3']), (0, [2]), r)
        self.assertEqual(files(), old)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['dxvk3']), (0, [5]), r)
        # Back on dxvk3, a game's own d3d9.dll in system32: nothing changes (one DXVK per architecture), the start goes on.
        self.runtime(caps=caps3, template_extra=old)
        (prefix / 'drive_c/windows/system32/d3d9.dll').write_bytes(b'own d3d9')
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['dxvk3']), (0, [14]), r)
        self.assertEqual((prefix / 'drive_c/windows/system32/d3d11.dll').read_bytes(), old['drive_c/windows/system32/d3d11.dll'])
        # "DXVK" back to the default with no copy of ours: no diag.
        (prefix / 'drive_c/windows/system32/d3d9.dll').write_bytes(old['drive_c/windows/system32/d3d9.dll'])
        self.assertEqual(self.h('override', dxvk=0)['rc'], 0)
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['dxvk3']), (0, []), r)

    def test_unity_bootstrap_starts_the_player_and_known_starters_their_game(self):
        """A22/A24 (docs/GAME_PROFILES.md 2e): a program beside UnityPlayer.dll without its own <stem>_Data folder starts the
        one program whose <stem>_Data holds Unity's data (SUPERHOT.exe -> SH.exe); GTA IV's PlayGTAIV.exe -> GTAIV.exe beside
        it. A player itself, two players or a player's choice of program keep the chosen file."""
        self.runtime()
        player = (('bin/UnityPlayer.dll', self.unity_player), ('bin/SH.exe', self.exes[('unity', APPID)]), 'bin/SH_Data/globalgamemanagers')
        self.install(stub='unity', dll=False, extra=player)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(r['profile']['executable'], 'bin/SH.exe', r)
        self.assertIn('\\bin\\SH.exe\n', self.profile_text())
        # The chosen program has its own data folder: it is the player.
        self.fresh(); self.install(stub='unity', dll=False, extra=player + ('bin/Game_Data/globalgamemanagers',))
        r = self.run_launch(); self.assertEqual(r['profile']['executable'], 'bin/Game.exe', r)
        # Two players: no guess.
        self.fresh(); self.install(stub='unity', dll=False, extra=player + (('bin/Other.exe', self.exes[('unity', APPID)]), 'bin/Other_Data/data.unity3d'))
        r = self.run_launch(); self.assertEqual(r['profile']['executable'], 'bin/Game.exe', r)
        # No UnityPlayer.dll beside it: unchanged.
        self.fresh(); self.install(stub='unity', dll=False, extra=(('bin/SH.exe', self.exes[('unity', APPID)]), 'bin/SH_Data/globalgamemanagers'))
        r = self.run_launch(); self.assertEqual(r['profile']['executable'], 'bin/Game.exe', r)
        # The player's choice wins.
        self.fresh(); self.install(stub='unity', dll=False, extra=player)
        self.assertEqual(self.h('override', exe_override='bin/Game.exe')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['profile']['executable'], 'bin/Game.exe', r)
        # GTA IV.
        self.fresh(); self.install(exe=False, dll=False, extra=(('GTAIV/PlayGTAIV.exe', self.exes[('none', APPID)]), ('GTAIV/GTAIV.exe', self.exes[('d3d9_32', APPID)])))
        r = self.run_launch(exe='GTAIV\\PlayGTAIV.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(r['profile']['executable'], 'GTAIV/GTAIV.exe', r)

    def test_gta_iv_recipe_commandline_and_dxvk_options_file(self):
        """A24 (prospero-win-profiles gtaiv, PC5 known_games): commandline.txt beside GTAIV.exe when the game has none (the
        desktop's size), DXVK's weak render target flush hint and the 4 GiB budget in C:/.ps5pcgl-dxvk.conf (one env line), the
        game's own dxvk.conf after them; the player's DXVK_CONFIG_FILE wins; a player's commandline.txt is never touched."""
        self.runtime()
        self.install(exe=False, dll=False, extra=(('GTAIV/PlayGTAIV.exe', self.exes[('none', APPID)]), ('GTAIV/GTAIV.exe', self.exes[('d3d9_32', APPID)]),
                                                 ('GTAIV/dxvk.conf', b'dxvk.hud = fps')))
        r = self.run_launch(exe='GTAIV\\PlayGTAIV.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        cmd = self.game / 'GTAIV/commandline.txt'
        self.assertEqual(cmd.read_text(), '-availablevidmem 1536\n-nomemrestrict\n-norestrictions\n-width 1920\n-height 1080\n-refreshrate 60\n-fullscreen\n')
        self.assertIn('DXVK_CONFIG_FILE=C:/.ps5pcgl-dxvk.conf', self.env_lines()); self.assertFalse([l for l in self.env_lines() if l.startswith('DXVK_CONFIG=')])
        conf = (self.work / 'prospero/prefixes/steam-220/drive_c/.ps5pcgl-dxvk.conf').read_text()
        self.assertEqual(conf, '# PS5 PC Game Launcher: DXVK options of this game (written at every start)\ndxgi.maxDeviceMemory = 4096\n'
                               'd3d9.weakRenderTargetFlushHint = True\n# the game\'s own dxvk.conf\ndxvk.hud = fps\n')
        self.assertEqual(r['recipe'], [32, 4], r)   # RECIPE_FILE (prefix stage), then RECIPE_DXVK (profile)
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual(c['status'], PW_OK, c)
        cmd.write_text('-mine\n'); self.assertEqual(self.h('override', desktop_w=1280, desktop_h=720)['rc'], 0)
        r = self.run_launch(exe='GTAIV\\PlayGTAIV.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual(cmd.read_text(), '-mine\n')
        cmd.unlink(); r = self.run_launch(exe='GTAIV\\PlayGTAIV.exe')
        self.assertIn('-width 1280\n-height 720\n', cmd.read_text())
        # The profile's DXVK_CONFIG keeps the budget line out of the file; its DXVK_CONFIG_FILE keeps the recipe out.
        self.assertEqual(self.h('override', env_a='DXVK_CONFIG=dxgi.maxDeviceMemory=3072')['rc'], 0)
        r = self.run_launch(exe='GTAIV\\PlayGTAIV.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        conf = (self.work / 'prospero/prefixes/steam-220/drive_c/.ps5pcgl-dxvk.conf').read_text()
        self.assertNotIn('maxDeviceMemory', conf); self.assertIn('weakRenderTargetFlushHint', conf)
        self.assertEqual(sorted(l for l in self.env_lines() if l.startswith('DXVK_CONFIG')), ['DXVK_CONFIG=dxgi.maxDeviceMemory=3072', 'DXVK_CONFIG_FILE=C:/.ps5pcgl-dxvk.conf'])
        self.assertEqual(self.h('override', env_a='DXVK_CONFIG_FILE=C:/my.conf')['rc'], 0)
        r = self.run_launch(exe='GTAIV\\PlayGTAIV.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual([l for l in self.env_lines() if l.startswith('DXVK_CONFIG')], ['DXVK_CONFIG_FILE=C:/my.conf', 'DXVK_CONFIG=dxgi.maxDeviceMemory=4096'])

    def test_dying_light_and_control_defaults(self):
        """1.4.8 (#15, #13): Dying Light and Control load Direct3D 11 from a renderer DLL of their own, so their imports name no
        graphics: Direct3D 12 (DXVK's d3d11, as played on the console), DXVK on a runtime without VKD3D. Without that DLL beside
        the program the name alone changes nothing; the player's graphics win. Control.exe starts Control_DX11.exe."""
        D3D12 = 'dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b\n'
        DXVK = 'dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n\n'
        game = make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'user32.dll')).build()
        def one(exe, *extra):
            self.fresh(); self.install(exe=False, dll=False, extra=((exe, game),) + extra)
            r = self.run_launch(exe=exe.replace('/', '\\')); self.assertEqual(r['prepare']['rc'], 0, r)
            return r, self.profile_text()
        cases = (('DyingLightGame.exe', 'rd3d11_x64_rwdi.dll'), ('ctl/Control_DX11.exe', 'ctl/renderer_rmdwin7_f.dll'))
        for caps, line in ((('return', 'exit', 'vkd3d'), D3D12), (('return', 'exit'), DXVK)):
            for exe, dll in cases:
                with self.subTest(caps=caps, exe=exe):
                    self.runtime(caps=caps)
                    r, text = one(exe)
                    self.assertNotIn('dll_overrides = d3d', text); self.assertEqual(r['recipe'], [], r)
                    r, text = one(exe, dll)
                    self.assertIn(line, text); self.assertEqual(r['recipe'], [1], r)
                    self.assertEqual(self.h('override', graphics=2)['rc'], 0)
                    r = self.run_launch(exe=exe.replace('/', '\\')); self.assertEqual(r['prepare']['rc'], 0, r)
                    self.assertIn('graphics = opengl\n', self.profile_text()); self.assertEqual(r['recipe'], [], r)
        self.runtime(caps=('return', 'exit', 'vkd3d'))
        r, text = one('ctl/Control.exe', ('ctl/Control_DX11.exe', game), ('ctl/Control_DX12.exe', game), 'ctl/renderer_rmdwin7_f.dll')
        self.assertEqual(r['profile']['executable'], 'ctl/Control_DX11.exe', r); self.assertIn(D3D12, text)
        self.assertEqual(self.h('override', exe_override='ctl/Control_DX12.exe')['rc'], 0)   # the player's program stays
        r = self.run_launch(exe='ctl\\Control.exe'); self.assertEqual(r['profile']['executable'], 'ctl/Control_DX12.exe', r)

    def test_recipes_memory_arguments_graphics_windows_version_and_installer_keys(self):
        """A24 (PC5 recipes/program_versions/installer_keys, prospero-win-profiles blackmesa): Gears of War: E-Day 6 GiB of
        DXVK memory; Black Mesa -oldgameui (by its program or its Steam app id); HoMM IV Wine's 2D path; STRETCHER.MEN -dx11
        unless the arguments name an API; Splinter Cell: Conviction Windows 7 in AppDefaults; PES6's installer keys in both
        registry views (installdir, the languages whose dat/<c>_text.afs it has, the 1.0 key). The player's choices win."""
        self.runtime()
        def one(exe, data, extra=(), **opts):
            self.fresh(); self.install(exe=False, dll=False, extra=((exe, data),) + tuple(extra))
            r = self.run_launch(exe=exe.replace('/', '\\'), **opts); self.assertEqual(r['prepare']['rc'], 0, r)
            c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
            self.assertEqual(c['status'], PW_OK, c)
            return r, self.profile_text()
        r, text = one('bin/GoWEDay-Steam.exe', self.exes[('none', APPID)])
        self.assertIn('DXVK_CONFIG=dxgi.maxDeviceMemory=6144', self.env_lines(text)); self.assertEqual(r['recipe'], [2], r)
        r, text = one('bms.exe', self.exes[('d3d9_32', APPID)])
        self.assertIn('arguments = -windowed -oldgameui\n', text)
        self.fresh(); (self.game / 'hl2').mkdir(parents=True); (self.game / 'hl2/other.exe').write_bytes(self.exes[('d3d9_32', APPID)])
        self.assertEqual(self.h('record', self.game, 'hl2/other.exe', appid=362890)['rc'], 0)
        r = self.run_launch(exe='hl2\\other.exe', appid=362890); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('arguments = -windowed -oldgameui\n', self.profile_text(362890))
        r, text = one('bms.exe', self.exes[('d3d9_32', APPID)], args='-OLDGAMEUI -novid')
        self.assertIn('arguments = -OLDGAMEUI -novid\n', text)
        r, text = one('heroes4.exe', self.exes[('ddraw', APPID)])
        self.assertIn('graphics = gdi\n', text); self.assertEqual(r['recipe'], [1], r)
        self.assertEqual(self.h('override', graphics=2)['rc'], 0)
        r = self.run_launch(exe='heroes4.exe'); self.assertIn('graphics = opengl\n', self.profile_text())
        r, text = one('S/StretcherMen.exe', self.exes[('none', APPID)])
        self.assertIn('arguments = -windowed -dx11\n', text)
        r, text = one('S/StretcherMen.exe', self.exes[('none', APPID)], args='-dx12')
        self.assertIn('arguments = -dx12\n', text)
        # 1.2.9: Call of Juarez (CoJ.exe beside ChromeEngine3.dll) gets the whole Wine desktop as its view; a player's desktop stays.
        r, text = one('coj/CoJ.exe', self.exes[('d3d9_32', APPID)], extra=('coj/ChromeEngine3.dll',))
        self.assertIn('view = desktop\n', text); self.assertEqual(r['recipe'], [256], r)
        r, text = one('other/CoJ.exe', self.exes[('d3d9_32', APPID)])
        self.assertNotIn('view = desktop', text)   # the name alone is not Call of Juarez
        r, text = one('sc/Conviction_game.exe', self.exes[('d3d9_32', APPID)])
        user = (self.work / 'prospero/prefixes/steam-220/user.reg').read_text()
        self.assertRegex(user, r'\[Software\\\\Wine\\\\AppDefaults\\\\Conviction_game\.exe\] \d+\n"Version"="win7"\n')
        self.assertEqual(r['recipe'], [16], r)
        # 1.4.3 (Wine 1260): Death Stranding by its start file gets PW_PS5_VIRTUAL_LIMIT=1 (RECIPE_ENV 512); 1.4.4 (Wine 1266):
        # and PW_PS5_HIGH_RESERVE_SHIFT=1, each line apart; a generic ds.exe gets neither; the profile's own line (=0) stays the
        # player's and turns off only that one; both lines =0: no recipe line at all.
        r, text = one('DS/DeathStranding.exe', self.exes[('none', APPID)])
        lines = self.env_lines(text)
        self.assertIn('PW_PS5_VIRTUAL_LIMIT=1', lines); self.assertIn('PW_PS5_HIGH_RESERVE_SHIFT=1', lines)
        self.assertEqual(r['recipe'], [512], r)                     # whole lines: a raw '\n' would leave no 'env = ' line
        r, text = one('DS/ds.exe', self.exes[('none', APPID)])
        self.assertNotIn('PW_PS5_VIRTUAL_LIMIT', text); self.assertNotIn('PW_PS5_HIGH_RESERVE_SHIFT', text)
        self.assertEqual(r['recipe'], [], r)
        self.fresh(); self.install(exe=False, dll=False, extra=(('DS/DeathStranding.exe', self.exes[('none', APPID)]),))
        self.assertEqual(self.h('record', self.game, 'DS/DeathStranding.exe')['rc'], 0)
        self.assertEqual(self.h('override', env_b='PW_PS5_VIRTUAL_LIMIT=0')['rc'], 0)
        r = self.run_launch(exe='DS\\DeathStranding.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        lines = self.env_lines(self.profile_text())
        self.assertIn('PW_PS5_VIRTUAL_LIMIT=0', lines); self.assertNotIn('PW_PS5_VIRTUAL_LIMIT=1', lines)
        self.assertIn('PW_PS5_HIGH_RESERVE_SHIFT=1', lines); self.assertEqual(r['recipe'], [512], r)
        self.assertEqual(self.h('override', env_a='PW_PS5_HIGH_RESERVE_SHIFT=0', env_b='PW_PS5_VIRTUAL_LIMIT=0')['rc'], 0)
        r = self.run_launch(exe='DS\\DeathStranding.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        lines = self.env_lines(self.profile_text())
        self.assertIn('PW_PS5_HIGH_RESERVE_SHIFT=0', lines); self.assertNotIn('PW_PS5_HIGH_RESERVE_SHIFT=1', lines)
        self.assertNotIn('PW_PS5_VIRTUAL_LIMIT=1', lines); self.assertEqual(r['recipe'], [], r)
        # Only one env slot free (four profile lines): the shift line (Wine 1266) takes it, not 1260's.
        self.assertEqual(self.h('override', env_fill=4)['rc'], 0)
        r = self.run_launch(exe='DS\\DeathStranding.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        lines = self.env_lines(self.profile_text())
        self.assertIn('PW_PS5_HIGH_RESERVE_SHIFT=1', lines); self.assertNotIn('PW_PS5_VIRTUAL_LIMIT=1', lines)
        self.assertEqual(len(lines), 5, lines); self.assertEqual(r['recipe'], [512], r)
        # 1.4.5: Death Stranding from Steam (1190460) and the Director's Cut (1850570) by the app id, whatever the start file;
        # the Director's Cut elsewhere by ds.exe's traits: 64-bit, >= 8 MiB, "DEATH STRANDING" in ProductName/FileDescription.
        for steam in (1190460, 1850570):
            with self.subTest(steam=steam):
                self.fresh(); (self.game / 'DS').mkdir(parents=True); (self.game / 'DS/ds.exe').write_bytes(self.exes[('none', APPID)])
                self.assertEqual(self.h('record', self.game, 'DS/ds.exe', appid=steam)['rc'], 0)
                r = self.run_launch(exe='DS\\ds.exe', appid=steam); self.assertEqual(r['prepare']['rc'], 0, r)
                lines = self.env_lines(self.profile_text(steam))
                self.assertIn('PW_PS5_HIGH_RESERVE_SHIFT=1', lines); self.assertIn('PW_PS5_VIRTUAL_LIMIT=1', lines)
                self.assertEqual(r['recipe'], [512], r)
        pad = b'\0' * (8 << 20)
        def ds(product='DEATH STRANDING DIRECTOR\'S CUT', key='ProductName', arch=64, padding=pad):
            pe = make_test_pe.make_game(arch=arch, imports=('kernel32.dll', 'd3d11.dll'))
            make_test_pe.add_version_resource(pe, {'CompanyName': 'Synthetic', key: product})
            return pe.build() + padding
        r, text = one('DS/ds.exe', ds())
        self.assertIn('PW_PS5_HIGH_RESERVE_SHIFT=1', self.env_lines(text)); self.assertEqual(r['recipe'], [512], r)
        r, text = one('DSDC/DS.EXE', ds('death stranding', key='FileDescription'))     # any case, FileDescription too
        self.assertIn('PW_PS5_VIRTUAL_LIMIT=1', self.env_lines(text)); self.assertEqual(r['recipe'], [512], r)
        for name, data in (('another product', ds('Dark Souls')), ('small', ds(padding=b'')), ('32-bit', ds(arch=32)),
                           ('no resource', self.exes[('none', APPID)] + pad), ('other file', None)):
            with self.subTest(negative=name):
                r, text = one('DS/ds.exe' if data else 'DS/dsx.exe', data or ds())
                self.assertNotIn('PW_PS5_HIGH_RESERVE_SHIFT', text); self.assertNotIn('PW_PS5_VIRTUAL_LIMIT', text)
                self.assertEqual(r['recipe'], [], r)
        r, text = one('pes/PES6.exe', self.exes[('d3d9_32', APPID)], extra=('pes/dat/e_text.afs', 'pes/dat/g_text.afs'))
        self.assertEqual(r['recipe_failed'], errno.EINVAL, r)                      # the test template's system.reg is no Wine hive
        (self.work / 'prospero/prefixes/steam-220/system.reg').write_text('WINE REGISTRY Version 2\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        r = self.run_launch(exe='pes\\PES6.exe'); self.assertEqual(r['prepare']['rc'], 0, r)
        hive = (self.work / 'prospero/prefixes/steam-220/system.reg').read_text()
        for node in ('', 'Wow6432Node\\\\\\\\'):
            m = re.search(r'\[Software\\\\%sKONAMIPES6\\\\PES6\] \d+\n((?:"[^\n]*\n)+)' % node, hive)
            self.assertIsNotNone(m, hive)
            self.assertIn('"installdir"="Z:\\\\', m.group(1)); self.assertTrue(m.group(1).split('\n')[0].endswith('pes\\\\"'), m.group(1))
            self.assertIn('"lang_e"=dword:00000001\n"lang_f"=dword:00000000\n"lang_g"=dword:00000001\n"lang_i"=dword:00000000', m.group(1))
            self.assertRegex(hive, r'\[Software\\\\%sKONAMIPES6\\\\PES6\\\\1\.0\] \d+\n' % node)
        self.assertEqual(r['recipe'], [64], r)

    def test_processor_keys_steam_ids_and_udk_eula_in_the_prefix(self):
        """A21/A22: CentralProcessor keys in every prefix's system.reg (once); SteamGameId and SteamAppId as HKCU\\Environment
        values of a Steam game (Wine 0042's amd_ags hook reads SteamGameId) - never for another provider; a UDK game gets
        EULAAccepted under Uninstall\\UDK-<guid> in both views (a bad InstallInfo.xml: nothing)."""
        self.runtime()
        guid = '0123abcd-4567-89ef-0123-456789ABCDEF'
        self.install(exe=False, dll=False, extra=(('Binaries/Win32/UDK.exe', self.exes[('d3d9_32', APPID)]), 'Binaries/UnSetup.exe',
                                                 ('Binaries/InstallInfo.xml', f'<x>\n<InstallGuidString> {guid}\n</InstallGuidString></x>'.encode())))
        launch = lambda: self.run_launch(exe='Binaries\\Win32\\UDK.exe')
        r = launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        prefix = self.work / 'prospero/prefixes/steam-220'
        hive, user = prefix / 'system.reg', prefix / 'user.reg'
        self.assertEqual((r['processors'], r['steam_env']), ([], [0]), r)   # the test template's system.reg is no Wine hive
        self.assertRegex(user.read_text(), r'\[Environment\] \d+\n"SteamGameId"="220"\n"SteamAppId"="220"\n')
        hive.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        r = launch(); self.assertEqual((r['processors'], r['steam_env'], r['udk']), ([0], [1], [0]), r)
        text = hive.read_text()
        self.assertRegex(text, r'\[Hardware\\\\Description\\\\System\\\\CentralProcessor\\\\0\] \d+\n"~MHz"=dword:[0-9a-f]{8}\n'
                               r'"Identifier"="AMD64 Family \d+ Model \d+ Stepping \d+"\n"ProcessorNameString"="[^"\n]+"\n"VendorIdentifier"="AuthenticAMD"\n')
        for node in ('', 'Wow6432Node\\\\\\\\'):
            self.assertRegex(text, r'\[Software\\\\%sMicrosoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\UDK-%s\] \d+\n"EULAAccepted"=dword:00000001\n' % (node, guid))
        r = launch(); self.assertEqual((r['processors'], r['steam_env'], r['udk']), ([1], [1], [1]), r)
        self.assertEqual(hive.read_text(), text)
        # Two install GUIDs (or none): no key, stage 2.
        (self.game / 'Binaries/InstallInfo.xml').write_text(f'<InstallGuidString>{guid}</InstallGuidString><InstallGuidString>{guid}</InstallGuidString>')
        r = launch(); self.assertEqual(r['udk'], [2], r)
        # A local game: processors yes, Steam ids no.
        self.local_dir = self.local_game()
        r = self.local_launch('prepare'); self.assertEqual((r['prepare']['rc'], r['steam_env']), (0, []), r)
        local_user = self.work / 'prospero/prefixes/local-5/user.reg'
        self.assertFalse(local_user.exists() and 'SteamGameId' in local_user.read_text())

    def test_lc_all_follows_the_app_language_and_needs_game_locale(self):
        """A21: LC_ALL (Wine's Windows locale of the game) from the app language - pl_PL.UTF-8, en_US.UTF-8 - or the game
        language the player chose for the game; only for a runtime declaring game_locale (the generator refuses LC_ALL
        otherwise, and the profile's own LC_ALL line is left out then); the profile's own line wins with the capability."""
        self.runtime(caps=('return', 'exit'))
        self.install()
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertFalse([l for l in self.env_lines() if l.startswith('LC_ALL')]); self.assertEqual(r['locale'], [2], r)
        self.assertEqual(self.h('override', windows_language=8, env_a='LC_ALL=de_DE.UTF-8')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertFalse([l for l in self.env_lines() if l.startswith('LC_ALL')])
        shutil.rmtree(self.private / 'profiles', ignore_errors=True); shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=('return', 'exit', 'game_locale'))
        for lang, want in (('pl', 'pl_PL.UTF-8'), ('en', 'en_US.UTF-8')):
            with self.subTest(lang=lang):
                r = self.run_launch(ui_lang=lang); self.assertEqual((r['prepare']['rc'], r['locale']), (0, [1]), r)
                self.assertIn(f'LC_ALL={want}', self.env_lines())
        self.assertEqual(self.h('override', game_language=3)['rc'], 0)   # settings index 3: German
        r = self.run_launch(ui_lang='pl'); self.assertIn('LC_ALL=de_DE.UTF-8', self.env_lines())
        for index, name in enumerate(('en_US', 'pl_PL', 'de_DE', 'fr_FR', 'es_ES', 'it_IT', 'ru_RU', 'ja_JP', 'zh_CN', 'zh_TW', 'ko_KR'), 1):
            self.assertEqual(self.h('override', windows_language=index)['rc'], 0)
            r = self.run_launch(ui_lang='pl')
            self.assertEqual(r['prepare']['lang']['language'], 'german')
            self.assertEqual([l for l in self.env_lines() if l.startswith('LC_ALL')], [f'LC_ALL={name}.UTF-8'])
        self.assertEqual(self.h('override', env_a='LC_ALL=fr_FR.UTF-8')['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['locale'], [4], r)
        self.assertEqual([l for l in self.env_lines() if l.startswith('LC_ALL')], ['LC_ALL=fr_FR.UTF-8'])
        # Five lines taken: none added.
        shutil.rmtree(self.private / 'profiles', ignore_errors=True)
        self.assertEqual(self.h('override', windows_language=8, env_fill=5)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['locale'], [3], r)
        self.assertEqual(len(self.env_lines()), 5)

    def test_epic_line_carries_the_engine_words(self):
        """The Epic account line is made from the profile's arguments: the words build_spec adds (NW.js here; Unity, Godot,
        BlackBox, recipes alike) are on it at the start too, signed in or offline."""
        self.runtime(caps=('return', 'exit', 'chromium_memory'))
        game = self.epic_game(command='-nosplash')
        (game / 'Bin/nw.dll').write_bytes(b'MZ nw')
        r = self.epic_launch('start', now=1700000000)
        self.assertEqual((r['prepare']['rc'], r['start']['rc']), (0, 0), r)
        args = self.epic_args()
        self.assertTrue(args.startswith('-nosplash -AUTH_LOGIN=unused'), args); self.assertTrue(args.endswith(' ' + self.NWJS_WORDS), args)
        self.assertIn('env = PW_CHROMIUM_MEMORY=1\n', self.epic_profile().read_text())
        r = self.epic_launch('start', now=1700000000, epic_session=0)
        self.assertEqual(r['start']['rc'], 0, r)
        self.assertEqual(self.epic_args(), '-nosplash ' + self.NWJS_WORDS)
        # A word the manifest's own arguments carry is not added again (review: Epic launch_args count as arguments).
        game = self.epic_game(command='-nosplash', extra='--single-process')
        (game / 'Bin/nw.dll').write_bytes(b'MZ nw')
        r = self.epic_launch('start', now=1700000000, epic_session=0)
        self.assertEqual((r['prepare']['rc'], r['start']['rc']), (0, 0), r)
        self.assertEqual(self.epic_args(), '-nosplash --single-process')

    def test_bundled_ddraw_wrapper_selects_opengl_graphics(self):
        # Kao 2000 (PS5 log): its own DDRAW.dll draws via wined3d, which needs the OpenGL (Zink) provider.
        self.runtime()
        self.install(stub='ddraw', extra=('bin/DDRAW.dll',))
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('graphics = opengl', self.profile_text())
        # No XInput import and an old graphics API: keyboard with the arrows preset by default (no override bit).
        text = self.profile_text()
        self.assertIn('mode = keyboard\n', text)
        self.assertIn('preset = ps5steam-arrows\n', text)
        self.assertIn('up = up\n', text)
        self.assertNotIn('dll_overrides', text)                          # the game's own DDRAW.dll is used
        p = r['profile']
        self.assertEqual((p['input'], p['preset'], p['overrides'] & 16, p['graphics'], p['ddraw']), (2, 3, 0, 2, 0))
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual((c['status'], c['preset_status'], c['input']['mode']), (PW_OK, PW_OK, 0))

    @staticmethod
    def steam2_bytes():
        text = (ROOT / 'src/steam2_stub_data.h').read_text()
        return bytes(int(v) for v in text.split('={', 1)[1].split('};', 1)[0].replace('\n', '').split(',') if v)

    def test_steam2_stand_in_reaches_32_bit_steam_games_without_their_own_steam_dll(self):
        """1.1.6 (docs/STEAM2.md; Shadowgrounds, console 2026-11-15): a 32-bit Steam game without steam.dll beside its start file
        gets our Steam2 stand-in in the prefix's syswow64 - written once, kept when it is the same, an older build of ours
        replaced, another program's steam.dll never replaced, ours removed when the game ships its own; 64-bit games and other
        providers never get it."""
        self.runtime()
        self.install(stub='packed32', dll=False)
        stub = self.steam2_bytes()
        self.assertEqual(hashlib.sha256(stub).hexdigest(), (ROOT / 'src/steam2_stub_data.h').read_text().split('STEAM2_STUB_SHA256 "')[1][:64])
        target = self.work / f'prospero/prefixes/steam-{APPID}/drive_c/windows/syswow64/steam.dll'
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['steam2_stage'], r['steam2_failed']), (0, 1, -1), r)
        self.assertEqual(target.read_bytes(), stub)
        mtime = target.stat().st_mtime_ns
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['steam2_stage']), (0, 2), r)   # idempotent
        self.assertEqual(target.stat().st_mtime_ns, mtime)
        target.write_bytes(b'MZ' + b'\0' * 64 + b'ps5pcgl-steam2/0\0')                                   # an older build of ours
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['steam2_stage']), (0, 1), r)
        self.assertEqual(target.read_bytes(), stub)
        target.write_bytes(b'MZ another steam.dll')                                                       # not ours: kept
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['steam2_stage']), (0, 4), r)
        self.assertEqual(target.read_bytes(), b'MZ another steam.dll')
        target.unlink(); (target.parent / 'Steam.DLL').write_bytes(b'MZ case')                             # another letter case: kept
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['steam2_stage']), (0, 4), r)
        self.assertEqual([n for n in os.listdir(target.parent) if n.lower() == 'steam.dll'], ['Steam.DLL'])   # also on a case-blind disk
        (target.parent / 'Steam.DLL').unlink()
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['steam2_stage']), (0, 1), r)
        # The game's own steam.dll (any case) beside the program: ours is removed, nothing written.
        (self.game / 'bin/STEAM.dll').write_bytes(b'MZ game steam')
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['steam2_stage']), (0, 3), r)
        self.assertFalse(target.exists())
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['steam2_stage']), (0, 3), r)
        self.assertFalse(target.exists())
        # A 64-bit Steam game: nothing written or reported.
        shutil.rmtree(self.game); shutil.rmtree(self.work / 'prospero/prefixes'); shutil.rmtree(self.private / 'profiles', ignore_errors=True)
        self.install()
        r = self.run_launch(); self.assertEqual((r['prepare']['rc'], r['steam2_stage']), (0, -1), r)
        self.assertFalse(target.exists())
        # Not a Steam game (a local 32-bit game without steam.dll): never.
        self.local_dir = self.local_game()
        (self.local_dir / 'Moon Lander.exe').write_bytes(self.exes[('packed32', APPID)])
        r = self.local_launch('prepare'); self.assertEqual((r['prepare']['rc'], r['steam2_stage']), (0, -1), r)
        self.assertEqual(list((self.work / 'prospero/prefixes/local-5').rglob('steam.dll')), [])

    def test_packed_program_takes_the_graphics_api_of_the_dlls_beside_it(self):
        """1.1.6 (docs/GAME_PROFILES.md 2d; Shadowgrounds): a start file importing no graphics API and at most 4 DLLs gets the
        graphics of the DLLs in its folder (storm3dv2.dll -> d3d9: DXVK), read at every start; the player's choice wins; a
        program with a normal import table or side DLLs without a graphics import keep the automatic path."""
        self.runtime()
        self.install(stub='packed32', dll=False, extra=(('bin/storm3dv2.dll', self.engine_d3d9), ('bin/sounds.dll', self.engine_plain),
                                                         ('bin/sub/deep.dll', self.engine_d3d9)))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['profile']['graphics'], r['sibling_stage']), (1, 2), r)        # GAME_GRAPHICS_DXVK, PE_IMPORT_D3D9
        self.assertIn('graphics = dxvk\n', self.profile_text())
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual(c['status'], PW_OK, c)
        # The player's choice wins.
        self.assertEqual(self.h('override', graphics=2)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('graphics = opengl\n', self.profile_text())
        shutil.rmtree(self.private / 'profiles', ignore_errors=True)
        # Read at every start: without the engine DLL (only one in a subfolder and one without graphics) nothing is found.
        (self.game / 'bin/storm3dv2.dll').unlink()
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['profile']['graphics'], r['sibling_stage']), (0, 0), r)
        self.assertNotIn('graphics = dxvk', self.profile_text())
        # A program with a normal import table is not looked through.
        shutil.rmtree(self.game); shutil.rmtree(self.private / 'profiles', ignore_errors=True)
        self.install(stub='plain32', dll=False, extra=(('bin/storm3dv2.dll', self.engine_d3d9),))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((r['profile']['graphics'], r['sibling_stage']), (0, -1), r)

    def test_builtin_amd_ags_and_dxvk_memory_budget_reach_the_runtime(self):
        """Runtime .15 (docs/RUNTIME_15.md): AMD's GPU services shipped beside the program are replaced by Wine's own
        (amd_ags_x64=b, as Proton does) only on a runtime that declares amd_ags; DXVK games get 4 GiB of DXGI device memory
        (DXVK_CONFIG, from PC5) unless the profile names DXVK_CONFIG itself."""
        self.runtime(caps=('return', 'exit', 'vkd3d'))
        self.install(extra=('bin/amd_ags_x64.dll',))
        self.assertEqual(self.h('override', graphics=1)['rc'], 0)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertNotIn('amd_ags_x64', text)                                   # a runtime without Wine's amd_ags_x64
        self.assertIn('env = DXVK_CONFIG=dxgi.maxDeviceMemory=4096\n', text)
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=('return', 'exit', 'vkd3d', 'amd_ags'), version=VERSION)
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;amd_ags_x64=b\n', self.profile_text())
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual(c['status'], PW_OK, c)
        # OpenGL: no DXVK budget; without the DLL beside the program (and not imported) Wine's own is turned off, as Windows
        # has none (its copy recursed to a stack overflow in Blade of Darkness's bgfx); a program of 2020 keeps Mesa's full
        # extension list, one built before 2006 gets MESA_EXTENSION_MAX_YEAR=2003 (Quake III engine era, from Playden).
        self.assertEqual(self.h('override', graphics=2)['rc'], 0)
        (self.game / 'bin/amd_ags_x64.dll').unlink()
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertNotIn('DXVK_CONFIG', text); self.assertIn('dll_overrides = amd_ags_x64=d\n', text); self.assertNotIn('MESA_EXTENSION_MAX_YEAR', text)
        exe = self.game / 'bin/Game.exe'; data = bytearray(exe.read_bytes()); pe = int.from_bytes(data[0x3c:0x40], 'little')
        data[pe + 8:pe + 12] = (1000000000).to_bytes(4, 'little'); exe.write_bytes(bytes(data))   # 2001-09-09
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('env = MESA_EXTENSION_MAX_YEAR=2003\n', self.profile_text())

    def test_auto_loads_native_dxgi_for_a_vulkan_helper(self):
        self.runtime(caps=('return', 'exit', 'vkd3d', 'amd_ags'))
        self.install()
        exe = self.game / 'bin/Game.exe'
        exe.write_bytes(make_test_pe.make_game(imports=('kernel32.dll', 'vulkan-1.dll', 'steam_api64.dll')).build())
        helper = make_test_pe.make_game(imports=('dxgi.dll',), dll=True).build()
        for name in ('DXGI_Helper.dll', 'bin/dxgi_HELPER.DLL'):
            path = self.game / name
            path.write_bytes(helper)
            with self.subTest(name=name):
                r = self.run_launch()
                self.assertEqual((r['prepare']['rc'], r['profile']['detected_graphics']), (0, 0), r)
                text = self.profile_text()
                self.assertIn('graphics = auto\n', text)
                self.assertIn('dll_overrides = dxgi=n;amd_ags_x64=d\n', text)
                c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)
                self.assertEqual(c['status'], PW_OK, c)
            path.unlink()
        # A DLL elsewhere, a symlink beside the EXE, and a directory with the helper's name do not count.
        other = self.game / 'data/DXGI_Helper.dll'
        other.write_bytes(helper)
        (self.game / 'DXGI_Helper.dll').mkdir()
        (self.game / 'bin/DXGI_Helper.dll').symlink_to(other)
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('dll_overrides = amd_ags_x64=d\n', self.profile_text())
        # A player's explicit graphics settings win, including the console workaround.
        (self.game / 'bin/DXGI_Helper.dll').unlink()
        (self.game / 'bin/DXGI_Helper.dll').write_bytes(helper)
        for graphics, dlls in ((2, 'amd_ags_x64=d'), (4, 'd3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b;amd_ags_x64=d')):
            with self.subTest(graphics=graphics):
                self.assertEqual(self.h('override', graphics=graphics)['rc'], 0)
                r = self.run_launch()
                self.assertEqual(r['prepare']['rc'], 0, r)
                self.assertIn(f'dll_overrides = {dlls}\n', self.profile_text())

    def test_auto_dxgi_import_survives_an_engine_graphics_rule(self):
        self.runtime()
        self.install(dll=False)
        exe = self.game / 'bin/Game.exe'
        vulkan = make_test_pe.make_game(imports=('vulkan-1.dll',), delay=('dxgi.dll',)).build()
        sil = make_test_pe.make_game(imports=('opengl32.dll', 'dxgi.dll')).build() + b'SIL_WINDOWS_USE_\0'
        for image, graphics, dlls in ((vulkan, 'dxvk', 'd3d8,d3d9,d3d10core,d3d11,dxgi=n'), (sil, 'opengl', 'dxgi=n')):
            with self.subTest(graphics=graphics):
                exe.write_bytes(image)
                r = self.run_launch()
                self.assertEqual(r['prepare']['rc'], 0, r)
                self.assertIn(f'graphics = {graphics}\n', self.profile_text())
                self.assertIn(f'dll_overrides = {dlls}\n', self.profile_text())

    def test_graphics_and_builtin_ddraw_from_the_profile_reach_the_runtime(self):
        self.runtime(caps=('return', 'exit', 'vkd3d'))
        self.install(stub='ddraw', extra=('bin/DDRAW.dll',))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        # Wine's own DirectDraw instead of the bundled wrapper: dll_overrides ddraw=b, the title adds opengl32=n.
        self.assertEqual(self.h('override', ddraw=1)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['profile']['ddraw']), (0, 1), r)
        self.assertIn('dll_overrides = ddraw=b\n', self.profile_text())
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual((c['status'], c['dll_overrides'], c['effective_dll']), (PW_OK, 'ddraw=b', 'ddraw=b;opengl32=n'))
        # Every graphics choice (GAME_GRAPHICS_*) with the DirectDraw choice kept; the pinned parser accepts each.
        for graphics, line, dll in [(0, 'auto', 'ddraw=b'), (1, 'dxvk', 'd3d8,d3d9,d3d10core,d3d11,dxgi=n;ddraw=b'),
                                    (2, 'opengl', 'ddraw=b'), (3, 'gdi', 'ddraw=b'),
                                    (4, 'dxvk', 'd3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b;ddraw=b')]:
            with self.subTest(graphics=graphics):
                self.assertEqual(self.h('override', graphics=graphics)['rc'], 0)
                r = self.run_launch()
                self.assertEqual((r['prepare']['rc'], r['profile']['graphics'], r['profile']['overrides'] & 8), (0, graphics, 8), r)
                text = self.profile_text()
                self.assertIn('graphics = %s\n' % line, text)
                c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
                self.assertEqual((c['status'], c['dll_overrides']), (PW_OK, dll), text)
        # Back to the game's DirectDraw: no override line for OpenGL.
        self.assertEqual(self.h('override', graphics=2, ddraw=0)['rc'], 0)
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertNotIn('dll_overrides', self.profile_text())

    def test_player_controls_override_the_old_game_keyboard_default(self):
        self.runtime()
        self.install(stub='ddraw', extra=('bin/DDRAW.dll',))
        self.assertEqual(self.h('override', input=0, preset=1)['rc'], 0)   # the player chose the Xbox pad
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['profile']['input'], r['profile']['preset'], r['profile']['overrides'] & 16), (0, 0, 1, 16))
        self.assertIn('mode = xinput\n', self.profile_text())
        # A modern game (D3D11 import, test fixture default) keeps the pad without any choice.
        shutil.rmtree(self.game)
        shutil.rmtree(self.private / 'profiles')
        self.install()
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['profile']['input'], r['profile']['preset']), (0, 0, 1))

    def test_editor_graphics_and_ddraw_choices_merge_without_touching_controls(self):
        self.runtime()
        self.install(stub='ddraw', extra=('bin/DDRAW.dll',))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        r = self.h('edit', game=self.game, release=0, controls=0, graphics=3, ddraw=1)
        p = r['profile']
        self.assertEqual((r['rc'], p['graphics'], p['overrides'] & 8, p['ddraw']), (0, 3, 8, 1))
        self.assertEqual((p['input'], p['preset'], p['overrides'] & 16), (2, 3, 0))        # detected default kept, no override
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        text = self.profile_text()
        self.assertIn('graphics = gdi\n', text)
        self.assertIn('dll_overrides = ddraw=b\n', text)
        self.assertIn('mode = keyboard\n', text)
        # "Automatycznie": the override goes away and the detected API (OpenGL for DirectDraw) is back.
        p = self.h('edit', game=self.game, release=0, controls=0, graphics=0)['profile']
        self.assertEqual((p['graphics'], p['detected_graphics'], p['overrides'] & 8, p['ddraw']), (2, 2, 0, 1))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('graphics = opengl\n', self.profile_text())

    def test_profile_game_launch_choices_and_runtime_options_reach_the_runtime_profile(self):
        """"Profil gry": another .exe of the install (its folder, its architecture), own arguments, runtime options and an
        env line reach the generated .profile (pinned and fork parsers); "Automatycznie"/"Przywróć ze Steam" restore the
        Steam values; "Automatycznie" for controls gives the per-game default back."""
        self.runtime(caps=('return', 'exit', 'stick_keys', 'dualsense', 'library128'))
        self.install(extra=('tools/Alt Game.exe', 'tools/data/x.bin'))
        (self.game / 'tools/Alt Game.exe').write_bytes(self.exes[('ddraw', APPID)])   # a 32-bit PE
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        f = self.h('files', game=self.game)
        self.assertEqual((f['rc'], f['files_total']), (0, 2))
        self.assertEqual([(x['path'], x['role'], x['arch']) for x in f['files']], [('bin/Game.exe', 0, 64), ('tools/Alt Game.exe', 0, 32)])
        self.assertEqual(f['dirs'], ['', 'bin', 'tools', 'data', 'tools/data'])
        r = self.h('edit', game=self.game, release=0, controls=0, exe_pick='tools/Alt Game.exe', exe_arch=32, args_text='-x "a b" -lang=pl',
                   rt_desktop='1280x720', rt_fps=1, rt_cpu=2, rt_view=1, env='DXVK_LOG_LEVEL=none')
        p = r['profile']
        self.assertEqual((r['rc'], p['executable'], p['arch'], p['working_dir'], p['arguments'], p['overrides'] & 7),
                         (0, 'tools/Alt Game.exe', 32, '', '-x "a b" -lang=pl', 3))
        self.assertEqual((p['desktop'], p['show_fps'], p['cpu'], p['env']), ([1280, 720], 1, 2, 1))
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['profile']['arch'], r['profile']['executable']), (0, 32, 'tools/Alt Game.exe'), r)
        text = self.profile_text()
        self.assertIn('\\tools\\Alt Game.exe\n', text)
        self.assertIn('arguments = -x "a b" -lang=pl\n', text)
        self.assertIn('architecture = pe32\n', text)
        for line in ('desktop = 1280x720\n', 'view = desktop\n', 'show_fps = true\n', 'cpu = translator\n', '[debug]\nenv = DXVK_LOG_LEVEL=none\n'):
            self.assertIn(line, text)
        for fork in (False, True):
            c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=fork)
            self.assertEqual((c['status'], c['width'], c['view'], c['show_fps'], c['cpu']), (PW_OK, 1280, 1, 1, 2))
            self.assertTrue(c['working_directory'].endswith('\\tools'), c['working_directory'])
            self.assertEqual(c['env'], [{'name': 'DXVK_LOG_LEVEL', 'value': 'none'}])
        # Working directory picked from the install folders, then automatic again.
        p = self.h('edit', game=self.game, release=0, controls=0, dir_pick='tools/data')['profile']
        self.assertEqual((p['working_dir'], p['overrides'] & 7), ('tools/data', 7))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('\\tools\\data\n', self.profile_text())
        # Automatic executable / "Przywróć ze Steam" / automatic folder: the Steam launch option again (64-bit: no cpu line).
        p = self.h('edit', game=self.game, release=0, controls=0, exe_auto=1, args_auto=1, dir_auto=1)['profile']
        self.assertEqual((p['executable'], p['arch'], p['arguments'], p['overrides'] & 7), ('bin/Game.exe', 64, '-windowed', 0))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        text = self.profile_text()
        self.assertIn('\\bin\\Game.exe\n', text); self.assertIn('arguments = -windowed\n', text); self.assertNotIn('cpu = ', text)
        self.assertIn('show_fps = true\n', text)
        # Controls: the player's keyboard, then "Automatycznie" (bit cleared) restores the per-game default (Xbox pad).
        p = self.h('edit', game=self.game, release=0, preset=3)['profile']
        self.assertEqual((p['input'], p['preset'], p['overrides'] & 16), (2, 3, 16))
        p = self.h('edit', game=self.game, release=0, controls=0, input_auto=1)['profile']
        self.assertEqual((p['input'], p['preset'], p['overrides'] & 16), (0, 1, 0))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('mode = xinput\n', self.profile_text())
        # Not installed: nothing to list.
        self.assertEqual(self.h('files', game=self.game, locate=1)['rc'], 1)

    def test_editor_save_landing_during_the_launch_is_never_lost(self):
        """Regression (console, 0e41925d7608): the player changed "Grafika" and started the game at once;
        the launch had loaded the profile before the save landed and then saved its whole copy with the
        detection, losing the override. The launch now merges only its own fields into the newest record
        under the store lock, and this launch uses the player's choice."""
        self.runtime()
        self.install(stub='ddraw', extra=('bin/DDRAW.dll',))
        first = self.run_launch()
        self.assertEqual((first['prepare']['rc'], first['profile']['graphics'], first['profile']['overrides'] & 8), (0, 2, 0))
        self.assertIn('graphics = opengl\n', self.profile_text())
        r = self.run_launch('start', land_graphics=3, land_ddraw=1, land_deadzone=35, now=1700000000)
        p = r['profile']
        self.assertEqual((r['landed'], r['prepare']['rc']), (1, 0), r)
        self.assertEqual((p['graphics'], p['overrides'] & 8, p['ddraw']), (3, 8, 1), 'the editor save survives the launch')
        self.assertEqual((p['detected_graphics'], p['drm'], p['executable']), (2, DRM_STEAMWORKS, 'bin/Game.exe'), 'detection still saved')
        self.assertTrue(p['overrides'] & 16)
        text = self.profile_text()
        self.assertIn('graphics = gdi\n', text)
        self.assertIn('dll_overrides = ddraw=b\n', text)
        # The session result is written the same way: last played + status, the choices stay.
        session = r['start']['session']
        self.logs(CLEAN_LOG)
        back = self.h('recover', 'from=prospero-win', f'session={session}', 'exit=0', now=1700000500)
        q = back['profile']
        self.assertEqual((back['finish'], q['compat'], q['last_played']), (0, COMPAT_WORKS, 1700000000))
        self.assertEqual((q['graphics'], q['ddraw'], q['overrides'] & 24), (3, 1, 24), back)

    def private_runtime(self):
        version = PRIVATE_RUNTIME                     # PS5PCGL_PRIVATE_RUNTIME_VERSION (docs/REBRAND.md)
        old = self.runtime(version=version)
        rt = self.work / 'data/ps5steam-runtime' / ('pw-' + version)
        old.rename(rt)
        self.assertTrue((rt / 'ps5pcgl-runtime.json').is_file())          # the manifest's name from .37
        dll = rt / 'win/wine/lib/wine/x86_64-unix/ntdll.prx'
        dll.parent.mkdir(parents=True)
        dll.write_bytes(b'ntdll')
        (self.work / 'app0/pw.bin').write_bytes(b'host')
        return rt, dll

    def test_loadexec_prepares_private_data_and_refuses_a_second_prefix_on_rollback(self):
        self.install()
        rt, dll = self.private_runtime()
        old = self.work / 'prospero'
        (old / 'profiles').mkdir()
        (old / 'profiles/steam-220.profile').write_bytes(b'old')
        save = Path('prefixes/steam-220/drive_c/users/prospero/Documents/save')
        (old / save).parent.mkdir(parents=True)
        (old / save).write_bytes(b'progress')
        new = self.private / 'prospero'
        for origin, target in [(0, 'return=PPSA99587'), (1, 'return=PPSA99587')]:   # tile games return to the app (1.2.18)
            r = self.run_launch('start', origin=origin)
            self.assertEqual(r['prepare']['version'], PRIVATE_RUNTIME, r)
            self.assertEqual((r['start']['method'], r['start']['error'], r['launches']), (4, E['REFUSED'], 1))
            self.assertEqual(r['argv'].split(), ['profile=steam-220', 'session=' + r['start']['session'], target,
                                                'runtime=/data/ps5pcgamelauncher-runtime/' + rt.name])
            self.assertEqual((new / save).read_bytes(), b'progress')
            self.assertTrue((new / 'input/ps5steam-xinput.input').is_file())
            self.assertIn('steam-220.profile', (new / 'profiles/profiles.lst').read_text())
        self.runtime()
        dll.unlink()
        r = self.run_launch('start')
        self.assertEqual(r['prepare']['error'], E['PREFIX'])
        self.assertIn('saves', r['prepare']['reason_en'])
        self.assertFalse((old / 'prefixes/steam-220').exists())

    def test_private_selection_requires_host_ntdll_and_matching_manifest(self):
        self.install()
        rt, dll = self.private_runtime()
        self.runtime()
        host, doc = self.work / 'app0/pw.bin', rt / 'ps5pcgl-runtime.json'
        for f, replacement in [(host, None), (dll, None), (doc, None), (doc, b'{'), (doc, manifest({}, VERSION).encode())]:
            content = f.read_bytes()
            if replacement is None:
                f.unlink()
            else:
                f.write_bytes(replacement)
            r = self.run_launch('start')
            self.assertEqual((r['prepare']['version'], r['start']['method']), (VERSION, 1))
            self.assertNotIn('runtime=', r['argv'])
            self.assertFalse((self.private / 'prospero').exists())
            f.write_bytes(content)

    def test_happy_path_prepares_every_stage_and_starts_the_runtime(self):
        self.runtime()
        self.install()
        r = self.run_launch('start', installed='220,330,440')
        p, s = r['prepare'], r['start']
        self.assertEqual((p['rc'], p['error'], p['stage']), (0, 0, STAGE['PROFILE']))
        self.assertEqual(r['stages'], [1, 2, 3, 4, 5, 6, 7, 8, 9])
        self.assertEqual((p['version'], p['drm'], p['compat'], p['steamworks'], p['unwrapped']), (VERSION, DRM_STEAMWORKS, COMPAT_UNKNOWN, 1, 0))
        self.assertEqual(len(p['sha']), 64)
        self.assertEqual((s['rc'], s['error'], s['method']), (0, 0, 1))
        self.assertEqual(r['launches'], 1)
        self.assertIn('profile=steam-220', r['argv'])
        self.assertIn('return=PPSA99587', r['argv'])
        self.assertIn('session=' + s['session'], r['argv'])
        # Prefix copied from the template and stamped; presets and the profile written.
        prefix = self.work / 'prospero/prefixes/steam-220'
        self.assertEqual((prefix / 'drive_c/windows/system32/kernel32.dll').read_bytes(), b'K' * 5000)
        self.assertEqual((prefix / 'drive_c/.ps5steam-template').read_text().strip(), VERSION)
        self.assertGreater(r['prefix_progress'], 0)
        self.assertEqual(r['last_done'], r['last_total'])
        self.assertTrue((self.work / 'prospero/input/ps5steam-xinput.input').is_file())
        text = self.profile_text()
        self.assertEqual(hashlib.sha256(text.encode()).hexdigest(), p['sha'])
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual(c['status'], PW_OK, text)
        self.assertEqual(c['name'], 'Gra Testowa')
        self.assertEqual(c['executable'], 'Z:' + str(self.game / 'bin/Game.exe').replace('/', '\\'))
        self.assertEqual(c['arguments'], '-windowed')
        self.assertIn('d3d11', c['effective_dll'])            # D3D11 import -> DXVK
        self.assertEqual(c['launch_refused'], 0)
        # profiles.lst: the game first; other installed games only with an existing profile.
        catalog = self.contract('catalog', self.work / 'prospero/profiles/profiles.lst')
        self.assertEqual((catalog['status'], catalog['names']), (PW_OK, ['steam-220.profile']))
        # Steamworks: gbe swapped in, the original kept, owned DLC listed.
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.emu64)
        self.assertEqual((self.game / 'bin/steam_api64.dll.orig').read_bytes(), self.orig64)
        app_ini = (self.game / 'bin/steam_settings/configs.app.ini').read_text()
        self.assertIn('unlock_all=0', app_ini)
        self.assertIn('9001=', app_ini)
        self.assertEqual((self.game / 'bin/steam_settings/steam_appid.txt').read_text().strip(), '220')
        self.assertIn('polish', (self.game / 'bin/steam_settings/configs.user.ini').read_text())
        # Game profile saved with the detection (details screen), executable from the launch option.
        self.assertEqual((r['profile']['executable'], r['profile']['arguments'], r['profile']['drm']), ('bin/Game.exe', '-windowed', DRM_STEAMWORKS))
        # A second launch reuses the prefix and the layer; other installed games with a profile join the list.
        (self.work / 'prospero/profiles/steam-330.profile').write_text(text.replace('220', '330'))
        r = self.run_launch('start', installed='220,330,440')
        self.assertEqual((r['prepare']['rc'], r['prepare']['prefix_already'], r['start']['rc']), (0, 1, 0))
        self.assertEqual(self.contract('catalog', self.work / 'prospero/profiles/profiles.lst')['names'], ['steam-220.profile', 'steam-330.profile'])
        self.assertEqual((self.game / 'bin/steam_api64.dll.orig').read_bytes(), self.orig64)

    def test_l2_steamapps_path_cloud_folders_and_dlc_turned_off(self):
        """Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): with "Ścieżka Steam" on the prefix links
        steamapps\\common\\<installdir> to the game folder and the .profile starts the game from there (the title's parser
        accepts it); the save folders op runs after the prefix exists; a DLC turned off is not owned for the Steamworks layer.
        Off, an older install (no options.bin) or no installdir: Z:\\<folder> as before."""
        self.runtime()
        self.install()
        common = self.work / 'prospero/prefixes/steam-220/drive_c/Program Files (x86)/Steam/steamapps/common'
        r = self.run_launch('prepare', installdir='Gra Testowa', cloudfolders=1, options='1/9001')
        self.assertEqual(r['prepare']['rc'], 0, r)
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual(c['status'], PW_OK)
        self.assertEqual(c['executable'], 'C:\\Program Files (x86)\\Steam\\steamapps\\common\\Gra Testowa\\bin\\Game.exe')
        self.assertEqual(os.readlink(common / 'Gra Testowa'), str(self.game))
        self.assertEqual((r['cloud_calls'], r['cloud_steamid']), (1, STEAMID))
        self.assertTrue(r['cloud_prefix'].endswith('prefixes/steam-220'))
        self.assertNotIn('9001=', (self.game / 'bin/steam_settings/configs.app.ini').read_text())   # turned off: not owned
        r = self.run_launch('prepare', installdir='Gra Testowa', options='2')                     # switched off
        self.assertEqual(r['prepare']['rc'], 0)
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual(c['executable'], 'Z:' + str(self.game / 'bin/Game.exe').replace('/', '\\'))
        self.assertIn('9001=', (self.game / 'bin/steam_settings/configs.app.ini').read_text())
        self.assertEqual(r['cloud_calls'], 0)                                                   # no op: nothing asked
        (self.game / '.ps5steam/options.bin').unlink()                                         # an install older than L2
        self.assertEqual(self.run_launch('prepare', installdir='Gra Testowa')['prepare']['rc'], 0)
        self.assertTrue(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')['executable'].startswith('Z:'))
        r = self.run_launch('prepare', options='1')                                            # no installdir in the appinfo
        self.assertEqual(r['prepare']['rc'], 0)
        self.assertTrue(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')['executable'].startswith('Z:'))

    def test_offline_lobby_profile_override_and_reset(self):
        self.runtime()
        for appid, default_disabled in ((2683150, 0), (APPID, 1)):
            self.game = self.game.with_name(f'steam-{appid}')
            self.install(record=False)
            self.assertEqual(self.h('record', self.game, 'bin/Game.exe', 'bin/steam_api64.dll', 'data/level.pak', appid=appid)['rc'], 0)
            for value, disabled in ((None, default_disabled), ('0', 1), ('1', 0), ('off', 1), ('on', 0),
                                    ('unknown', default_disabled), ('', default_disabled)):
                with self.subTest(appid=appid, value=value):
                    if value is not None:
                        line = 'PW_STEAM_LOBBY=' + value if value else ''
                        self.assertEqual(self.h('edit', appid=appid, game=self.game, release=0, controls=0, env=line)['rc'], 0)
                    r = self.run_launch(appid=appid)
                    self.assertEqual(r['prepare']['rc'], 0, r)
                    main = (self.game / 'bin/steam_settings/configs.main.ini').read_text().splitlines()
                    self.assertIn(f'disable_lobby_creation={disabled}', main)
                    self.assertIn('disable_networking=1', main)
                    self.assertIn('offline=1', main)
                    self.assertNotIn('PW_STEAM_LOBBY=', self.profile_text(appid))

    def test_offline_lobby_does_not_enable_the_local_steam_layer(self):
        self.runtime()
        self.local_dir = self.local_steam_copy(switch=None)
        opts = dict(steamid=STEAMID, local_steam=4000, stub_appid=4000, owns_stub=1)
        self.assertEqual(self.h('override', appid=LOCAL_ID, env_a='PW_STEAM_LOBBY=1')['rc'], 0)
        self.assertEqual(self.local_launch('prepare', **opts)['prepare']['steamworks'], 0)
        self.assertFalse((self.local_dir / 'steam_settings').exists())
        self.assertEqual(self.h('override', appid=LOCAL_ID, env_b='PW_LOCAL_STEAM=1')['rc'], 0)
        self.assertEqual(self.local_launch('prepare', **opts)['prepare']['steamworks'], 1)
        main = (self.local_dir / 'steam_settings/configs.main.ini').read_text().splitlines()
        self.assertIn('disable_lobby_creation=0', main)
        self.assertIn('disable_networking=1', main)

    def test_signature_checking_game_runs_with_the_steamclient_and_its_own_steam_api(self):
        """DiRT Rally checks Valve's signature of steam_api.dll and quits after the logo with gbe's library: the
        layer keeps the game's library, puts gbe's steamclient beside the game and names it in the prefix registry."""
        self.runtime(client=True)
        self.install(stub='sig')
        r = self.run_launch()
        p = r['prepare']
        self.assertEqual((p['rc'], p['steam_client'], p['client_fallback']), (0, 1, 0), r)
        client = self.game / '.ps5steam-steamclient'
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.orig64)      # the signed original stays
        self.assertFalse((self.game / 'bin/steam_api64.dll.orig').exists())
        self.assertEqual((client / 'steamclient.dll').read_bytes(), self.sc32)
        self.assertTrue((client / 'GameOverlayRenderer.dll').is_file())
        self.assertEqual((client / 'steam_settings/steam_appid.txt').read_text(), f'{APPID}\n')
        self.assertEqual((self.game / 'bin/steam_appid.txt').read_text(), f'{APPID}\n')        # Valve's steam_api: start folder
        reg = (self.work / f'prospero/prefixes/steam-{APPID}/user.reg').read_text()
        win = 'Z:' + str(client).replace('/', '\\').replace('\\', '\\\\')
        self.assertIn('[Software\\\\Valve\\\\Steam\\\\ActiveProcess] ', reg)
        self.assertIn(f'"SteamClientDll"="{win}\\\\steamclient.dll"\n', reg)
        self.assertIn('"pid"=dword:00000020\n', reg)
        c = self.contract('profile', self.work / f'prospero/profiles/steam-{APPID}.profile', self.work / 'prospero/input')
        self.assertEqual((c['status'], c['executable']), (PW_OK, 'Z:' + str(self.game / 'bin/Game.exe').replace('/', '\\')))
        self.assertEqual(r['profile']['steam_mode'], 0)                                         # automatic
        # "Emulacja Steam: Biblioteka steam_api" (+ the Cloud switch, merged by the editor): back to the swap.
        e = self.h('edit', game=self.game, release=0, controls=0, steam=1, cloud_off=1)['profile']
        self.assertEqual((e['steam_mode'], e['cloud_off']), (1, 1))
        p = self.run_launch()['prepare']
        self.assertEqual((p['rc'], p['steam_client']), (0, 0))
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.emu64)
        self.assertFalse(client.exists())
        self.assertFalse((self.game / 'bin/steam_appid.txt').exists())
        self.assertNotIn('ActiveProcess', (self.work / f'prospero/prefixes/steam-{APPID}/user.reg').read_text())
        # Automatic again, then the release hook (verify, update, uninstall) removes the steamclient folder.
        self.assertEqual(self.h('edit', game=self.game, release=0, controls=0, steam=0)['profile']['steam_mode'], 0)
        self.assertEqual(self.run_launch()['prepare']['steam_client'], 1)
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.orig64)
        self.h('release', 3, game=self.game)
        self.assertFalse(client.exists())
        self.assertFalse((self.game / 'bin/steam_appid.txt').exists())
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.orig64)

    def test_steamclient_wanted_on_an_older_runtime_bundle_keeps_the_library_mode(self):
        self.runtime()   # gbe without steamclient
        self.install(stub='sig')
        r = self.run_launch()
        p = r['prepare']
        self.assertEqual((p['rc'], p['steam_client'], p['client_fallback']), (0, 0, 1))
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.emu64)
        self.assertFalse((self.game / '.ps5steam-steamclient').exists())
        self.assertEqual((r['failed_code'], r['failed_error']), (847, 32))   # DIAG_CLIENT_MISSING, game arch

    def test_steamstub_is_removed_on_a_copy_after_the_licence_and_reused(self):
        self.runtime()
        self.install(stub='3.1')
        original = (self.game / 'bin/Game.exe').read_bytes()
        r = self.run_launch()
        p = r['prepare']
        self.assertEqual((p['rc'], p['stub'], p['unwrapped'], p['drm']), (0, 5, 1, DRM_UNWRAPPED), r)
        copy = self.game / 'bin/Game.ps5steam.exe'
        self.assertTrue(copy.is_file())
        self.assertEqual((self.game / 'bin/Game.exe').read_bytes(), original)     # the original is never touched
        self.assertEqual(r['profile']['unwrapped'], 'bin/Game.ps5steam.exe')
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertTrue(c['executable'].endswith('\\bin\\Game.ps5steam.exe'), c)
        mtime = copy.stat().st_mtime_ns
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['unwrapped']), (0, 1))
        self.assertEqual(copy.stat().st_mtime_ns, mtime)                          # still current: not unwrapped again

    def test_steamstub_of_a_unity_game_is_removed_in_place_and_put_back_by_release(self):
        """2026-11-02 (Car Mechanic Simulator 2015): a Unity player finds "<name>_Data" by its own file name, so the
        SteamStub-free program takes the original's name; the original waits as "<exe>.ps5steam-orig" until the release hook
        (updates, verification) puts it back; the next launch swaps again."""
        self.runtime()
        self.install(stub='3.1')
        (self.game / 'bin/game_DATA').mkdir()                                     # any letter case
        exe, orig = self.game / 'bin/Game.exe', self.game / 'bin/Game.exe.ps5steam-orig'
        (self.game / 'bin/Game.ps5steam.exe').write_bytes(b'MZ old copy')         # the next-to copy of an older launch
        original = exe.read_bytes()
        r = self.run_launch()
        p = r['prepare']
        self.assertEqual((p['rc'], p['stub'], p['unwrapped'], p['drm']), (0, 5, 1, DRM_UNWRAPPED), r)
        self.assertEqual(orig.read_bytes(), original)
        self.assertNotEqual(exe.read_bytes(), original)
        self.assertFalse((self.game / 'bin/Game.ps5steam.exe').exists())
        self.assertEqual(r['profile']['unwrapped'], 'bin/Game.exe')
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertTrue(c['executable'].endswith('\\bin\\Game.exe'), c)
        unwrapped, mtime = exe.read_bytes(), exe.stat().st_mtime_ns
        r = self.run_launch()                                                     # the swapped program is recognized
        self.assertEqual((r['prepare']['rc'], r['prepare']['unwrapped'], r['prepare']['drm']), (0, 1, DRM_UNWRAPPED))
        self.assertEqual(exe.stat().st_mtime_ns, mtime)
        self.h('release', 3, game=self.game)
        self.assertEqual(exe.read_bytes(), original); self.assertFalse(orig.exists())
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['unwrapped']), (0, 1))
        self.assertEqual(exe.read_bytes(), unwrapped); self.assertEqual(orig.read_bytes(), original)

    def test_steamstub_2x_is_removed_on_a_copy_and_reused(self):
        for stub, variant in (('2.1ok', 3), ('2.0ok', 2)):
            with self.subTest(stub=stub):
                self.runtime()
                shutil.rmtree(self.game, ignore_errors=True)
                self.install(stub=stub)
                original = (self.game / 'bin/Game.exe').read_bytes()
                r = self.run_launch()
                p = r['prepare']
                self.assertEqual((p['rc'], p['stub'], p['unwrapped'], p['drm']), (0, variant, 1, DRM_UNWRAPPED), r)
                copy = self.game / 'bin/Game.ps5steam.exe'
                self.assertTrue(copy.is_file())
                self.assertEqual((self.game / 'bin/Game.exe').read_bytes(), original)
                self.assertEqual(r['profile']['unwrapped'], 'bin/Game.ps5steam.exe')
                mtime = copy.stat().st_mtime_ns
                r = self.run_launch()
                self.assertEqual((r['prepare']['rc'], r['prepare']['unwrapped']), (0, 1))
                self.assertEqual(copy.stat().st_mtime_ns, mtime)                  # the published copy is reused

    def test_stub_of_another_app_needs_that_licence(self):
        self.runtime()
        self.install(stub='3.1', stub_appid=999)
        r = self.run_launch(stub_appid=999, owns_stub=0)
        self.assert_failed(r, E['LICENSE'], STAGE['DRM'], 'SteamStub')
        self.assertFalse((self.game / 'bin/Game.ps5steam.exe').exists())
        r = self.run_launch(stub_appid=999, owns_stub=1)
        self.assertEqual((r['prepare']['rc'], r['prepare']['unwrapped']), (0, 1))

    def test_input_modes_follow_runtime_capabilities(self):
        # Keyboard + WASD preset: without stick_keys the mouse preset and no stick lines (pinned parser accepts it).
        self.runtime()
        self.install()
        self.assertEqual(self.h('override', input=2, preset=2)['rc'], 0)
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertIn('preset = ps5steam-mouse', text)
        self.assertIn('mode = keyboard', text)
        self.assertNotIn('left_stick_up', text)
        self.assertIn('cross = space', text)
        c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
        self.assertEqual((c['status'], c['preset_status']), (PW_OK, PW_OK))
        # With our fork's stick_keys the WASD preset and the stick keys are written.
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=('return', 'exit', 'stick_keys', 'dualsense'))
        r = self.run_launch()
        text = self.profile_text()
        self.assertIn('preset = ps5steam-wasd', text)
        self.assertIn('left_stick_up = w', text)
        # DualSense: native mode with the capability, XInput fallback without it.
        self.assertEqual(self.h('override', input=1)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['input_fallback']), (0, 0))
        self.assertIn('mode = dualsense', self.profile_text())
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime()
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['input_fallback']), (0, 1))
        self.assertIn('mode = xinput', self.profile_text())

    def test_shipped_libscepad_is_never_disabled(self):
        """REDACTED (UE 4.27, PS5 2026-11-15): the program delay-loads libScePad and calls it at start, so libScePad=d
        (app 1.1.2-1.1.3) only turned the crash into a failed delay load (c06d007e). The game's own copy always loads."""
        self.runtime(caps=('return', 'exit', 'stick_keys', 'library128'))
        self.install(extra=('bin/libScePad.dll',))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('libScePad', self.profile_text())

    def test_default_pad_is_chosen_per_game_on_a_dualsense_runtime(self):
        """Runtime 0.2.0-ps5steam.3 (PC5 0004, capability "dualsense"): in mode = dualsense XInput sees no controller, so a
        game without the player's choice gets the native DualSense only when the install shows native support (SDL2/SDL3,
        libScePad, Unity Input System, Rewired); every other game keeps the Xbox pad, old keyboard games their keys."""
        dualsense = ('return', 'exit', 'stick_keys', 'dualsense', 'library128')
        self.runtime(caps=dualsense)
        self.install()
        r = self.run_launch()
        p = r['prepare']
        self.assertEqual((p['rc'], p['input_fallback'], r['profile']['input'], r['profile']['preset'], r['profile']['overrides'] & 16), (0, 0, 0, 1, 0))
        text = self.profile_text()
        self.assertIn('preset = ps5steam-xinput\n', text); self.assertIn('mode = xinput\n', text)   # XInput-only game: Xbox pad
        # The same game shipping a library that really reads the DualSense: the native DualSense (no Xbox-pad preset line).
        for signal in (('bin/SDL2.dll', b'MZ..SDL_JOYSTICK_HIDAPI_PS5\0'), ('bin/SDL3.dll', b'MZ sdl_joystick_hidapi_ps5'), 'bin/libScePad.dll',
                       ('Game_Data/Managed/Unity.InputSystem.dll', b'MZ\0DualSenseGamepadHID\0'),
                       ('Game_Data/Managed/Rewired_Core.dll', b'MZ' + 'Sony DualSense'.encode('utf-16-le'))):
            with self.subTest(signal=signal):
                shutil.rmtree(self.game)
                shutil.rmtree(self.private / 'profiles', ignore_errors=True)
                self.install(extra=(signal,))
                r = self.run_launch()
                self.assertEqual((r['prepare']['rc'], r['prepare']['input_fallback'], r['profile']['input']), (0, 0, 0))
                text = self.profile_text()
                self.assertIn('mode = dualsense\n', text)
                self.assertNotIn('preset = ', text)
                c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)
                self.assertEqual((c['status'], c['input']['mode']), (PW_OK, 2))   # PW_GAME_INPUT_DUALSENSE in the fork's parser
        # A runtime without the capability: the Xbox pad, no fallback note (nobody chose DualSense).
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime()
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['input_fallback']), (0, 0))
        text = self.profile_text()
        self.assertIn('preset = ps5steam-xinput\n', text); self.assertIn('mode = xinput\n', text)
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')['status'], PW_OK)
        # The player's Xbox pad stays XInput on the DualSense runtime, also for an SDL game.
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=dualsense)
        self.assertEqual(self.h('override', input=0, preset=1)['rc'], 0)
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0)
        self.assertIn('mode = xinput\n', self.profile_text())
        # An old DirectDraw game keeps its keyboard default (arrows) on the DualSense runtime.
        shutil.rmtree(self.game)
        shutil.rmtree(self.private / 'profiles')
        self.install(stub='ddraw', extra=('bin/DDRAW.dll',))
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['profile']['input'], r['profile']['preset']), (0, 2, 3))
        self.assertIn('mode = keyboard\n', self.profile_text())

    def test_trine_2_old_sdl2_and_bare_input_libraries_keep_the_xbox_pad(self):
        """Console 2026-10-27 (K12): Trine 2 got "DualSense (automatycznie)" and its right stick read L2. An SDL2 without the
        HIDAPI PS5 driver (before 2.0.14) and Unity Input System / Rewired builds without DualSense support only see a
        generic HID joystick: the default stays the Xbox pad; a statically linked SDL with the driver counts."""
        dualsense = ('return', 'exit', 'stick_keys', 'dualsense', 'library128')
        self.runtime(caps=dualsense)
        SDL, SDL_PS5, UNITY_DS, REWIRED_DS = 1 << 18, 1 << 23, 1 << 24, 1 << 25
        for extra in (('bin/SDL2.dll', b'MZ SDL 2.0.3 SDL_JOYSTICK_HIDAPI'), ('Game_Data/Managed/Unity.InputSystem.dll', b'MZ XInputController'),
                      ('Game_Data/Managed/Rewired_Core.dll', b'MZ DualShock4')):
            with self.subTest(extra=extra[0]):
                shutil.rmtree(self.game, ignore_errors=True); shutil.rmtree(self.private / 'profiles', ignore_errors=True)
                self.install(extra=(extra,))
                r = self.run_launch()
                self.assertEqual((r['prepare']['rc'], r['profile']['input']), (0, 0), r)
                self.assertEqual(r['profile']['imports'] & (SDL_PS5 | UNITY_DS | REWIRED_DS), 0)
                text = self.profile_text()
                self.assertIn('preset = ps5steam-xinput\n', text); self.assertIn('mode = xinput\n', text)
        self.assertTrue(r['profile']['imports'] & (1 << 21))      # Rewired seen, but without DualSense support
        shutil.rmtree(self.game); shutil.rmtree(self.private / 'profiles', ignore_errors=True)
        self.install(extra=(('bin/SDL2.dll', b'MZ old sdl'),))
        (self.game / 'bin/Game.exe').write_bytes(self.exes[('sdl_static', APPID)])
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertTrue(r['profile']['imports'] & SDL_PS5)
        self.assertIn('mode = dualsense\n', self.profile_text())

    def test_quantic_dream_engine_gets_gbe_steam_input_map(self):
        """0.2.0-ps5steam.13 (docs/RUNTIME_13.md): an executable with Quantic Dream's Steam Input class and its
        "GamepadSetting" action set gets steam_settings/controller/GamepadSetting.txt for gbe_fork; without the set, or
        another game, no map."""
        QD_INPUT, QD_GAMEPAD = 1 << 27, 1 << 28
        self.runtime()
        for stub, flags, mapped in (('qd', QD_INPUT | QD_GAMEPAD, True), ('qd_noset', QD_INPUT, False),
                                    ('d3d12_11', 0, False)):
            with self.subTest(stub=stub):
                shutil.rmtree(self.game, ignore_errors=True); shutil.rmtree(self.private / 'profiles', ignore_errors=True)
                self.install()
                (self.game / 'bin/Game.exe').write_bytes(self.exes[(stub, APPID)])
                r = self.run_launch()
                self.assertEqual(r['prepare']['rc'], 0, r)
                self.assertEqual(r['profile']['imports'] & (QD_INPUT | QD_GAMEPAD), flags)
                path = self.game / 'bin/steam_settings/controller/GamepadSetting.txt'
                self.assertEqual(path.exists(), mapped)
                if mapped:
                    self.assertIn('left_stick=LJOY=joystick_move\n', path.read_text())
                # PS5 2026-11-02 (Beyond: Two Souls): Steam Input kept through gbe, Xbox pad mode by default.
                text = self.profile_text()
                self.assertEqual('PW_QD_STEAM_INPUT=1' in text, mapped)
                if mapped:
                    self.assertIn('mode = xinput\n', text)

    def test_item33a_steam_input_map_from_the_games_manifest(self):
        """PEERS 33a: profile PW_STEAM_INPUT=auto|full|off (else the built-in list) - the game's steam_input_manifest.vdf
        configuration becomes steam_settings/controller/<set>.txt for gbe; off (the default) removes an earlier map."""
        self.runtime()
        self.install()
        (self.game / 'steam_input_manifest.vdf').write_text(STEAM_INPUT_MANIFEST)
        (self.game / 'cfg').mkdir()
        (self.game / 'cfg/Xbox.vdf').write_text(STEAM_INPUT_CONFIG)
        path = self.game / 'bin/steam_settings/controller/InGame.txt'
        r = self.run_launch()                                                   # default: off, no diag line
        self.assertEqual((r['prepare']['rc'], r['steam_input']), (0, -1), r)
        self.assertFalse(path.exists())
        self.assertEqual(self.h('override', env_a='PW_STEAM_INPUT=auto')['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['steam_input'], r['steam_input_value']), (0, 0, 1), r)
        self.assertEqual(path.read_text(), 'Jump=A\nMove=LJOY=joystick_move\n')
        self.assertIn('PW_STEAM_INPUT=auto', self.profile_text())             # passed on unchanged (the title ignores it)
        self.assertEqual(self.h('override', env_a='PW_STEAM_INPUT=off')['rc'], 0)
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertFalse(path.exists())
        self.assertFalse((self.game / 'bin/steam_settings/ps5steam-input.txt').exists())

    def test_direct3d_12_path_with_vkd3d_and_fallback_without_it(self):
        """Direct3D 12 (VKD3D-Proton of runtime .4, capability vkd3d): the d3d12 path for a game importing d3d12, shipping the
        Agility SDK or naming d3d12.dll; without VKD3D a game that also has an older Direct3D (or only the soft hint) falls
        back to DXVK, one that imports d3d12 alone is refused with the existing message, and so is the player's choice."""
        D3D12_LINE = 'dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b\n'
        DXVK_LINE = 'dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n\n'
        for stub, extra, with_vkd3d, without in (('d3d12', (), D3D12_LINE, None), ('d3d12_11', (), D3D12_LINE, DXVK_LINE),
                                                 ('d3d12_dyn', (), D3D12_LINE, DXVK_LINE),
                                                 ('none', (('bin/D3D12/D3D12Core.dll', b'MZ agility'),), D3D12_LINE, DXVK_LINE)):
            with self.subTest(stub=stub, extra=extra):
                shutil.rmtree(self.game, ignore_errors=True); shutil.rmtree(self.private / 'profiles', ignore_errors=True)
                shutil.rmtree(self.work / 'homebrew/PPSA99995', ignore_errors=True)
                self.runtime(caps=('return', 'exit', 'vkd3d'))
                self.install(extra=extra)
                if stub != 'none':
                    (self.game / 'bin/Game.exe').write_bytes(self.exes[(stub, APPID)])
                r = self.run_launch()
                self.assertEqual((r['prepare']['rc'], r['profile']['detected_graphics'], r['prepare']['graphics_fallback']), (0, 4, 0), r)
                text = self.profile_text()
                self.assertIn(D3D12_LINE, text); self.assertIn('graphics = dxvk\n', text)
                c = self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')
                self.assertEqual(c['status'], PW_OK)
                shutil.rmtree(self.work / 'homebrew/PPSA99995')
                self.runtime(caps=('return', 'exit'))
                r = self.run_launch()
                if without is None:
                    self.assert_failed(r, E['UNSUPPORTED'], 8, 'Direct3D 12')
                else:
                    self.assertEqual((r['prepare']['rc'], r['prepare']['graphics_fallback'], r['fallback_events']), (0, 1, 1), r)
                    self.assertIn(without, self.profile_text())
        # The player's own Direct3D 12 on a runtime without VKD3D: refused, never replaced.
        self.assertEqual(self.h('override', graphics=4)['rc'], 0)
        self.assert_failed(self.run_launch(), E['UNSUPPORTED'], 8, 'Direct3D 12')

    def test_pad_tuning_reaches_a_runtime_04_profile(self):
        """Dead zones and rumble of the game profile ([input] of runtime 0.2.0-ps5steam.4, capability deadzone); the .3
        runtime gets none of the keys (its parser refuses unknown [input] keys) and still starts the game."""
        self.runtime(caps=('return', 'exit', 'stick_keys', 'dualsense', 'library128'))
        self.install()
        self.assertEqual(self.h('override', deadzone=25, trigger_deadzone=10, rumble=50)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['tuning'], r['tuning_events']), (0, 0, 0), r)
        text = self.profile_text()
        self.assertNotIn('deadzone', text); self.assertNotIn('rumble', text)
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)['status'], PW_OK)
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=('return', 'exit', 'stick_keys', 'dualsense', 'library128', 'deadzone'), version='0.2.0-ps5steam.4')
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['tuning'], r['tuning_events']), (0, 1, 1), r)
        self.assertIn('mode = xinput\nstick_deadzone = 25\ntrigger_deadzone = 10\nrumble = 50\n', self.profile_text())
        # Defaults (runtime's own dead zones, full rumble) write nothing.
        self.assertEqual(self.h('override', deadzone=0, trigger_deadzone=0, rumble=100)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['tuning']), (0, 0))
        self.assertNotIn('deadzone', self.profile_text()); self.assertNotIn('rumble', self.profile_text())

    def test_cover_light_bar_for_a_console_light_bar_profile(self):
        """1.4.5 (docs/GAME_PAD.md "Light bar w kolorze okładki"): the colour the menu's light bar showed for this game's cover
        becomes [input] light_bar for a profile on "Jak konsola" (ds_extras only), tuning 2 | 16 and runtime.stage 856 (16);
        a colour of the profile wins, another game's colour, none and a runtime without ds_extras give no line."""
        four = ('return', 'exit', 'stick_keys', 'dualsense', 'library128', 'deadzone')
        self.runtime(caps=four + ('ds_extras', 'ds_summary', 'input_switch'), version='0.2.0-ps5steam.5')
        self.install()
        r = self.run_launch(coverappid=APPID, coverrgb=0x3366CC)
        self.assertEqual((r['prepare']['rc'], r['prepare']['tuning'] & (2 | 16), r['tuning_events']), (0, 2 | 16, 1), r)
        self.assertIn('light_bar = 3366CC\n', self.profile_text())
        self.assertNotIn('3366', json.dumps(r))   # never the colour in the report or diagnostics
        r = self.run_launch(coverappid=APPID, coverrgb=0)          # a black colour is a colour
        self.assertIn('light_bar = 000000\n', self.profile_text())
        for opts in (dict(coverappid=APPID + 1, coverrgb=0x3366CC), dict(coverappid=APPID), dict(coverappid=0, coverrgb=0x3366CC),
                     dict(coverappid=APPID, coverrgb=0x1000000), dict()):
            r = self.run_launch(**opts)
            self.assertEqual((r['prepare']['rc'], r['prepare']['tuning'] & 16, r['tuning_events']), (0, 0, 0), (opts, r))
            self.assertNotIn('light_bar', self.profile_text(), opts)
        # The profile's own colour wins over the cover's.
        self.assertEqual(self.h('override', light_bar=4)['rc'], 0)
        r = self.run_launch(coverappid=APPID, coverrgb=0x3366CC)
        self.assertEqual((r['prepare']['tuning'] & (2 | 16), r['tuning_events']), (2, 0), r)
        self.assertIn('light_bar = FF6000\n', self.profile_text())
        # A runtime without ds_extras: no light bar line at all (its parser refuses unknown keys).
        self.assertEqual(self.h('override', light_bar=0)['rc'], 0)
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=four, version='0.2.0-ps5steam.4')
        r = self.run_launch(coverappid=APPID, coverrgb=0x3366CC)
        self.assertEqual((r['prepare']['rc'], r['prepare']['tuning'], r['tuning_events']), (0, 0, 0), r)
        self.assertNotIn('light_bar', self.profile_text())

    def test_runtime_05_trigger_effects_light_bar_and_switch_follow_the_capabilities(self):
        """Record version 9 -> [input] trigger_rumble / trigger_resistance / light_bar (ds_extras) and switch / switch_preset
        (input_switch), docs/RUNTIME_05.md section 0. A runtime .4 gets none of them (its parser refuses the whole profile);
        report.tuning: 2 trigger effects / light bar, 4 switch. profile.stage 7 (+128) carries the pad signals of the launch."""
        four = ('return', 'exit', 'stick_keys', 'dualsense', 'library128', 'deadzone')
        self.runtime(caps=four, version='0.2.0-ps5steam.4')
        self.install()
        self.assertEqual(self.h('override', trigger_rumble=40, trigger_resistance=25, light_bar=4, input_switch=1, switch_preset=1)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['tuning'], r['pad_diag']), (0, 0, 128), r)
        self.assertGreaterEqual(r['detected_stage7'], 1)          # the detection's own stage 7 stays apart (< 128)
        text = self.profile_text()
        for key in ('trigger_', 'light_bar', 'switch'): self.assertNotIn(key, text)
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')['status'], PW_OK)
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=four + ('ds_extras', 'ds_summary', 'input_switch'), version='0.2.0-ps5steam.5')
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['tuning'], r['tuning_events']), (0, 2 | 4, 0), r)
        self.assertIn('mode = xinput\ntrigger_rumble = 40\ntrigger_resistance = 25\nlight_bar = FF6000\nswitch = 1\n'
                      'switch_preset = ps5steam-arrows\n', self.profile_text())
        # "Z profilu": the Xbox pad mode leaves the profile's arrows preset out - the switch still gets it.
        self.assertEqual(self.h('override', preset=3, input=0, switch_preset=0, trigger_rumble=0, trigger_resistance=0, light_bar=0)['rc'], 0)
        r = self.run_launch()
        text = self.profile_text()
        self.assertEqual((r['prepare']['rc'], r['prepare']['tuning']), (0, 4))
        self.assertNotIn('preset = ps5steam-arrows\nmode', text)
        self.assertIn('switch = 1\nswitch_preset = ps5steam-arrows\n', text)
        for key in ('trigger_', 'light_bar'): self.assertNotIn(key, text)
        # Keyboard mode with its own preset: switch_preset not needed (the preset line is written).
        self.assertEqual(self.h('override', preset=3, input=2)['rc'], 0)
        self.run_launch()
        text = self.profile_text()
        self.assertIn('preset = ps5steam-arrows\n', text); self.assertIn('switch = 1\n', text); self.assertNotIn('switch_preset', text)
        # Keyboard / mixed mode with a chosen switch preset: the runtime lays the profile's own key lines over switch_preset
        # (patch 0020), so the switch uses the profile's keys and switch_preset is not written (docs/RUNTIME_05.md section 0).
        for mode in (2, 3):
            self.assertEqual(self.h('override', preset=3, input=mode, switch_preset=2)['rc'], 0)
            r = self.run_launch()
            text = self.profile_text()
            self.assertEqual((r['prepare']['rc'], r['prepare']['tuning']), (0, 4), r)
            self.assertIn('switch = 1\n', text); self.assertNotIn('switch_preset', text)
        # WASD + mouse asked for the switch: the stick-key preset (the runtime declares stick_keys).
        self.assertEqual(self.h('override', preset=1, input=0, switch_preset=2)['rc'], 0)
        self.run_launch()
        self.assertIn('switch_preset = ps5steam-wasd\n', self.profile_text())
        # Always on (2026-10-30): the profile's former switch byte off, the Xbox pad preset (no keyboard keys) - Strzałki.
        self.assertEqual(self.h('override', preset=1, input=0, input_switch=0, switch_preset=0)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['tuning']), (0, 4), r)
        self.assertIn('switch = 1\nswitch_preset = ps5steam-arrows\n', self.profile_text())
        # 1.4.3 UX round: Ustawienia's "Klawisze po Create + trójkąt" (GameLaunchOps.switch_preset) for a profile on "Z profilu";
        # the profile's own choice wins.
        r = self.run_launch(switchdefault=2)
        self.assertEqual(r['prepare']['rc'], 0); self.assertIn('switch = 1\nswitch_preset = ps5steam-wasd\n', self.profile_text())
        self.assertEqual(self.h('override', preset=1, input=0, input_switch=0, switch_preset=1)['rc'], 0)
        self.run_launch(switchdefault=2)
        self.assertIn('switch = 1\nswitch_preset = ps5steam-arrows\n', self.profile_text())
        self.assertEqual(self.h('override', preset=1, input=0, input_switch=0, switch_preset=0)['rc'], 0)
        # The DualSense mode of the player: profile.stage 7 = 128 + 64; no switch even with the former byte on.
        self.assertEqual(self.h('override', input=1, input_switch=1)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['pad_diag']), (0, 128 | 64))
        self.assertIn('mode = dualsense\n', self.profile_text()); self.assertNotIn('switch', self.profile_text())

    def test_runtime_06_mouse_bindings_are_left_out_without_mouse_wheel_and_the_game_starts(self):
        """Record version 11 bindings (mouse_x1/x2, mouse_wheel_*; docs/GAME_PAD.md section 8): written only for a runtime
        declaring mouse_wheel (report.tuning 8, runtime.stage 863 = count). A runtime .5 would refuse the whole profile, so
        there they become "none" (not the preset's key), runtime.failed 863 = count, report.mouse_dropped - and the game starts."""
        five = ('return', 'exit', 'stick_keys', 'dualsense', 'library128', 'deadzone', 'ds_extras', 'ds_summary', 'input_switch')
        X1, WHEEL_UP, WHEEL_DOWN = 0x103, 0x105, 0x106
        self.runtime(caps=five, version='0.2.0-ps5steam.5')
        self.install()
        self.assertEqual(self.h('override', preset=3, input=2, bind_r1=WHEEL_DOWN, bind_l3=X1, bind_right_stick_up=WHEEL_UP)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['mouse_dropped'], r['wheel_failed'], r['wheel_stage'], r['prepare']['tuning'] & 8),
                         (0, 3, 3, -1, 0), r)
        text = self.profile_text()
        self.assertNotIn('mouse_x', text); self.assertNotIn('mouse_wheel', text)
        for line in ('r1 = none\n', 'l3 = none\n', 'right_stick_up = none\n', 'l1 = pageup\n'): self.assertIn(line, text)
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)['status'], PW_OK)
        # The runtime that gets this profile is .5: its own parser (patches up to 0020) takes it, "none" stick keys included.
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', v05=True)['status'], PW_OK)
        # Mixed mode: the same "none" (the pad's own button, not the preset's PgDn).
        self.assertEqual(self.h('override', input=3)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['mouse_dropped']), (0, 3), r)
        self.assertIn('r1 = none\n', self.profile_text()); self.assertNotIn('mouse_wheel', self.profile_text())
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', v05=True)['status'], PW_OK)
        # A pad mode writes no keys at all: nothing to leave out.
        self.assertEqual(self.h('override', input=0)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['mouse_dropped'], r['wheel_failed']), (0, 0, -1), r)
        # Runtime .6: the lines as chosen; the fork parser (patch 0021) takes them.
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=five + ('mouse_wheel',), version='0.2.0-ps5steam.6')
        self.assertEqual(self.h('override', input=2)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['mouse_dropped'], r['wheel_stage'], r['wheel_failed'], r['prepare']['tuning'] & 8),
                         (0, 0, 3, -1, 8), r)
        text = self.profile_text()
        for line in ('r1 = mouse_wheel_down\n', 'l3 = mouse_x1\n', 'right_stick_up = mouse_wheel_up\n'): self.assertIn(line, text)
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)['status'], PW_OK)
        # Control: the .5 parser refuses this .6 profile (why the lines are left out on .5).
        self.assertNotEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', v05=True)['status'], PW_OK)

    def test_editor_saves_trigger_rumble_dead_zones_light_bar_and_switch(self):
        """Regression: the editor's save (game_launch_profile_edit -> merge_edit) keeps the "Sterowanie" values of record
        versions 7 and 9 (trigger dead zone, rumble, trigger effects, light bar, in-game switch) and they reach the .profile."""
        four = ('return', 'exit', 'stick_keys', 'dualsense', 'library128', 'deadzone')
        self.runtime(caps=four + ('ds_extras', 'ds_summary', 'input_switch'), version='0.2.0-ps5steam.5')
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        r = self.h('edit', game=self.game, release=0, controls=0, trigger_deadzone=10, rumble=50, trigger_rumble=40,
                   trigger_resistance=25, light_bar=4, input_switch=1, switch_preset=1)
        p = r['profile']
        self.assertEqual((r['rc'], p['trigger_deadzone'], p['rumble'], p['trigger_rumble'], p['trigger_resistance'], p['light_bar'],
                          p['input_switch'], p['switch_preset'], p['overrides'] & 16), (0, 10, 50, 40, 25, 4, 1, 1, 16), r)
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        text = self.profile_text()
        for line in ('trigger_deadzone = 10\n', 'rumble = 50\n', 'trigger_rumble = 40\n', 'trigger_resistance = 25\n',
                     'light_bar = FF6000\n', 'switch = 1\n', 'switch_preset = ps5steam-arrows\n'):
            self.assertIn(line, text)
        # The extras are not control choices: "Automatycznie" controls keep them, back to the defaults clears the lines.
        p = self.h('edit', game=self.game, release=0, controls=0, input_auto=1)['profile']
        self.assertEqual((p['overrides'] & 16, p['trigger_rumble'], p['light_bar'], p['input_switch']), (0, 40, 4, 1))
        p = self.h('edit', game=self.game, release=0, controls=0, trigger_rumble=0, trigger_resistance=0, light_bar=0,
                   input_switch=0, switch_preset=0)['profile']
        self.assertEqual((p['trigger_rumble'], p['trigger_resistance'], p['light_bar'], p['input_switch'], p['switch_preset']), (0, 0, 0, 0, 0))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        text = self.profile_text()
        for key in ('trigger_rumble', 'trigger_resistance', 'light_bar'): self.assertNotIn(key, text)
        self.assertIn('switch = 1\n', text)   # the in-game switch is always on (2026-10-30), whatever the former byte

    def test_editor_saves_runtime_options_of_record_versions_12_to_14(self):
        """Regression (PS5 2026-11-17, app 1.2.1): merge_edit copied none of the "Opcje runtime" added with runtime .19 and .23,
        so "Procesy pomocnicze" (children) went back to "Nie" after leaving the editor and the launch never wrote PW_CHILDREN
        (diag 897 = 64); the same for players, audio, refresh, overlay, guard, no_frame and DXVK 3."""
        self.runtime(caps=('return', 'exit', 'stick_keys', 'library128', 'deadzone'), version='0.2.0-ps5steam.4')
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        want = dict(players=2, audio=1, refresh=1, overlay=2, guard=1, no_frame=2, children=1, dxvk=3, d3dx=2, fps_limit=3, windows_language=8)
        r = self.h('edit', game=self.game, release=0, controls=0, **want)
        self.assertEqual((r['rc'], {k: r['profile'][k] for k in want}), (0, want), r)
        # a launch-side update (detection, session) keeps the editor's values
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        p = self.h('edit', game=self.game, release=0, controls=0)['profile']
        self.assertEqual({k: p[k] for k in want}, want, p)
        # back to the defaults
        back = dict(players=0, audio=0, refresh=0, overlay=0, guard=0, no_frame=0, children=0, dxvk=0, d3dx=0, fps_limit=0, windows_language=0)
        p = self.h('edit', game=self.game, release=0, controls=0, **back)['profile']
        self.assertEqual({k: p[k] for k in back}, back, p)

    def test_controller_switch_requires_opt_in_menu_and_runtime_support(self):
        self.install()
        caps = ('return', 'exit', 'dualsense', 'pad_playstation', 'input_switch', 'overlay', 'stick_keys')
        for supported in (False, True):
            self.runtime(caps=caps + (('pad_switch',) if supported else ()), version=PRIVATE_RUNTIME)
            for mode, menu, enabled in ((0,1,0), (0,1,1), (1,1,1), (4,1,1), (2,1,1), (3,1,1), (0,2,1), (1,2,1), (4,1,0)):
                with self.subTest(supported=supported, mode=mode, menu=menu, enabled=enabled):
                    self.assertEqual(self.h('override', input=mode, overlay=menu, pad_switch=enabled, env_a='PW_PAD_SWITCH=1')['rc'], 0)
                    r = self.run_launch()
                    self.assertEqual(r['prepare']['rc'], 0, r)
                    expected = supported and enabled and menu == 1 and mode in (0,1,4)
                    text = self.profile_text()
                    self.assertNotIn('PW_PAD_SWITCH=', text)
                    self.assertEqual(bool(r['prepare']['tuning'] & 4), '\nswitch = 1\n' in text)
                    self.assertEqual('pad_switch = on' in text, bool(expected))
                    self.assertEqual('\nswitch = 1\n' in text, mode in (0,2,3) or bool(expected))
                    if expected:
                        self.assertIn('switch_preset = ps5steam-arrows\n', text)

        self.assertEqual(self.h('override', input=4, overlay=1, pad_switch=1, switch_preset=2, env_a='PW_PAD_SWITCH=1')['rc'], 0)
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('pad_switch = on', self.profile_text())
        self.assertIn('switch = 1\nswitch_preset = ps5steam-wasd\n', self.profile_text())

        # No room to append ",menu" to a legacy custom HUD. Keep the keyboard shortcut.
        self.assertEqual(self.h('override', input=0, overlay=1, pad_switch=1, env_a='DXVK_HUD=' + 'x'*95)['rc'], 0)
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertTrue(r['prepare']['tuning'] & 4)
        self.assertIn('\nswitch = 1\n', self.profile_text())
        self.assertNotIn('pad_switch = on', self.profile_text())
        # Without the menu a Sony start remains a fixed HID device.
        self.assertEqual(self.h('override', input=1, overlay=1, pad_switch=1, env_a='DXVK_HUD=' + 'x'*95)['rc'], 0)
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertFalse(r['prepare']['tuning'] & 4)
        self.assertNotIn('\nswitch = 1\n', self.profile_text())
        self.assertNotIn('pad_switch = on', self.profile_text())

    def test_xl_overlay_requires_manifest_support(self):
        self.install()
        for xl in (False, True):
            caps = ('return', 'exit', 'hud') + (('hud_xl',) if xl else ())
            self.runtime(caps=caps, version=PRIVATE_RUNTIME)
            self.assertEqual(self.h('override', show_fps=1, graphics=1)['rc'], 0)
            r = self.run_launch(hudxl=1, hudsmall=1)
            self.assertEqual(r['prepare']['rc'], 0, r)
            self.assertIn('size = %d\n' % (3 if xl else 2), self.profile_text())

    def test_runtime_37_performance_overlay_and_frame_limit(self):
        """Runtime .37 (capability hud, docs/PERF_OVERLAY.md, docs/RUNTIME_37.md section 0): "Nakładka wydajności: Włączona" is the
        title's overlay on VideoOut's second cursor ([hud] in Ustawienia's corner and size, DXVK's counter off) for every API;
        "Rozszerzona" keeps DXVK's HUD where DXVK draws and is the cursor overlay elsewhere. "Limit klatek": the profile's, or
        Ustawienia's for "Domyślny"; 40 only with 120 Hz output; the fork's parser takes the profile. A runtime without hud gets
        none of it (the counter and no limit, as before)."""
        caps = ('return', 'exit', 'stick_keys', 'library128', 'deadzone', 'refresh_120', 'hud')
        self.runtime(caps=caps, version='0.2.0-ps5pcgl.37')
        self.install()
        fork_ok = lambda: self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile',
                                                         self.work / 'prospero/input', fork=True)['status'], PW_OK)
        for graphics in (1, 2, 3):   # DXVK, OpenGL (Zink), GDI
            with self.subTest(graphics=graphics):
                self.assertEqual(self.h('override', show_fps=1, graphics=graphics)['rc'], 0)
                r = self.run_launch(hudcorner=2, hudsmall=1)
                text = self.profile_text()
                self.assertEqual((r['prepare']['rc'], r['prepare']['overlay']), (0, 3), r)
                self.assertIn('show_fps = false\n', text); self.assertNotIn('DXVK_HUD', text)
                self.assertIn('\n[hud]\nshow = on\ncorner = bottom_left\nsize = 1\n', text)
                fork_ok()
        r = self.run_launch(hudcorner=1)
        self.assertIn('\n[hud]\nshow = on\ncorner = top_right\nsize = 2\n', self.profile_text())
        self.assertEqual(self.h('override', show_fps=2, graphics=1)['rc'], 0)   # Rozszerzona with DXVK: its HUD, no [hud]
        r = self.run_launch()
        text = self.profile_text()
        self.assertEqual(r['prepare']['overlay'], 2); self.assertIn('env = DXVK_HUD=fps,frametimes,memory,gpuload\n', text)
        self.assertNotIn('[hud]', text); fork_ok()
        self.assertEqual(self.h('override', graphics=2)['rc'], 0)              # Rozszerzona elsewhere: the cursor overlay
        r = self.run_launch()
        self.assertEqual(r['prepare']['overlay'], 3); self.assertIn('[hud]\nshow = on\n', self.profile_text())
        self.assertEqual(self.h('override', show_fps=0, graphics=1)['rc'], 0)
        r = self.run_launch()
        self.assertEqual(r['prepare']['overlay'], 0); self.assertNotIn('[hud]', self.profile_text())
        # "Limit klatek": GLOBAL takes Ustawienia's (GAME_FPS_LIMIT_*: 1 off, 2 30, 3 40, 4 60), the profile's own wins
        for profile, default, refresh, line, dropped in ((0, 0, 0, None, 0), (0, 2, 0, 30, 0), (4, 2, 0, 60, 0), (1, 4, 0, None, 0),
                                                        (3, 0, 0, None, 1), (0, 3, 0, None, 1), (3, 0, 1, 40, 0), (0, 3, 1, 40, 0)):
            with self.subTest(profile=profile, default=default, refresh=refresh):
                self.assertEqual(self.h('override', fps_limit=profile, refresh=refresh)['rc'], 0)
                r = self.run_launch(fpsdefault=default)
                text = self.profile_text()
                self.assertEqual((r['prepare']['rc'], r['prepare']['fps_limit'], r['prepare']['fps_limit_dropped']),
                                 (0, line or 0, dropped), r)
                if line: self.assertIn('fps_limit = %d\n' % line, text)
                else: self.assertNotIn('fps_limit', text)
                fork_ok()
        # a runtime without hud (.36): the runtime's counter, no limit (an older parser refuses both keys)
        self.runtime(caps=('return', 'exit', 'stick_keys', 'library128', 'deadzone', 'refresh_120'), version='0.2.0-ps5steam.36')
        self.assertEqual(self.h('override', show_fps=1, fps_limit=2, refresh=0)['rc'], 0)
        r = self.run_launch(hudcorner=3)
        text = self.profile_text()
        self.assertEqual((r['prepare']['overlay'], r['prepare']['fps_limit'], r['prepare']['fps_limit_dropped']), (1, 0, 1), r)
        self.assertIn('show_fps = true\n', text); self.assertNotIn('[hud]', text); self.assertNotIn('fps_limit', text)

    def test_120hz_default_follows_the_global_setting_and_the_game_choice(self):
        """1.4.4 (docs/GAME_PROFILES.md "Wyjście 120 Hz"): the profile's refresh 0 Domyślne follows Ustawienia's "Wyjście 120 Hz"
        (GameLaunchOps.refresh_120), 1 Włączone and 2 Wyłączone are the game's own; [display] refresh = 120 only when the effective
        value is on (off: no line, 60 Hz as before - the runtime contract is unchanged). "Limit klatek" 40 follows the effective
        value: written with it, dropped (fps_limit_dropped) without it, also for a profile on the default frame limit."""
        caps = ('return', 'exit', 'stick_keys', 'library128', 'deadzone', 'refresh_120', 'hud')
        self.runtime(caps=caps, version='0.2.0-ps5pcgl.37')
        self.install()
        for refresh, hz, on in ((0, 0, 0), (0, 1, 1), (1, 0, 1), (1, 1, 1), (2, 0, 0), (2, 1, 0)):
            for profile_fps, default_fps in ((3, 0), (0, 3)):   # 40 of the game / 40 of Ustawienia on "Domyślny"
                with self.subTest(refresh=refresh, hz=hz, profile_fps=profile_fps):
                    self.assertEqual(self.h('override', refresh=refresh, fps_limit=profile_fps)['rc'], 0)
                    r = self.run_launch(hzdefault=hz, fpsdefault=default_fps)
                    text = self.profile_text()
                    self.assertEqual((r['prepare']['rc'], r['prepare']['fps_limit'], r['prepare']['fps_limit_dropped']),
                                     (0, 40 if on else 0, 0 if on else 1), r)
                    (self.assertIn if on else self.assertNotIn)('refresh = 120\n', text)
                    self.assertNotIn('refresh = 60', text)
                    (self.assertIn if on else self.assertNotIn)('fps_limit = 40\n', text)
                    self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile',
                                                   self.work / 'prospero/input', fork=True)['status'], PW_OK)
        # a runtime with hud but without refresh_120: no refresh line, so no 40 fps either - the game's own 120 Hz or Ustawienia's,
        # the game's 40 or Ustawienia's (review N5: 40 only with refresh_120 declared and the effective value on)
        self.runtime(caps=('return', 'exit', 'stick_keys', 'library128', 'deadzone', 'hud'), version='0.2.0-ps5pcgl.37')
        for refresh, hz, profile_fps, default_fps in ((0, 1, 3, 0), (0, 1, 0, 3), (1, 0, 3, 0), (1, 1, 0, 3)):
            with self.subTest(caps='no refresh_120', refresh=refresh, hz=hz, profile_fps=profile_fps):
                self.assertEqual(self.h('override', refresh=refresh, fps_limit=profile_fps)['rc'], 0)
                r = self.run_launch(hzdefault=hz, fpsdefault=default_fps)
                text = self.profile_text()
                self.assertEqual((r['prepare']['rc'], r['prepare']['fps_limit'], r['prepare']['fps_limit_dropped']), (0, 0, 1), r)
                self.assertNotIn('refresh =', text); self.assertNotIn('fps_limit', text)

    def test_runtime_37_automatic_menu_for_every_api(self):
        """Runtime .37 (capability hud, fork 0110: the in-game menu on VideoOut's cursor where DXVK's HUD does not draw it):
        "Nakładka w grze: Automatycznie" writes [overlay] menu = on for OpenGL (Zink), GDI and Direct3D 12 too; "Wyłączona" stays
        off. A runtime with the menu but without hud keeps the old rule (DXVK only)."""
        caps = ('return', 'exit', 'stick_keys', 'library128', 'deadzone', 'overlay', 'hud')
        self.runtime(caps=caps, version='0.2.0-ps5pcgl.37')
        self.install()
        for graphics in (1, 2, 3):   # DXVK, OpenGL (Zink), GDI
            with self.subTest(graphics=graphics):
                self.assertEqual(self.h('override', overlay=0, graphics=graphics)['rc'], 0)
                r = self.run_launch()
                self.assertEqual(r['prepare']['rc'], 0, r)
                self.assertIn('[overlay]\nmenu = on\n', self.profile_text())
                self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile',
                                               self.work / 'prospero/input', fork=True)['status'], PW_OK)
                self.assertEqual(self.h('override', overlay=2, graphics=graphics)['rc'], 0)   # Off
                self.run_launch()
                self.assertNotIn('[overlay]', self.profile_text())
        self.runtime(caps=('return', 'exit', 'stick_keys', 'library128', 'deadzone', 'overlay'), version='0.2.0-ps5steam.36')
        for graphics, menu in ((1, True), (2, False), (3, False)):
            with self.subTest(old=graphics):
                self.assertEqual(self.h('override', overlay=0, graphics=graphics)['rc'], 0)
                self.run_launch()
                self.assertEqual('[overlay]\nmenu = on\n' in self.profile_text(), menu)

    def test_performance_overlay_extended_is_dxvk_hud_for_dxvk_games(self):
        """"Nakładka wydajności: Rozszerzona" (show_fps byte 2): DXVK's HUD through [debug] env with show_fps = false for
        Direct3D 8-11 through DXVK (runtime .4 already, no capability); other APIs get the runtime's FPS counter. The pinned
        parser accepts both (DXVK_HUD is refused only next to show_fps = true)."""
        self.runtime(caps=('return', 'exit', 'stick_keys', 'library128', 'deadzone'), version='0.2.0-ps5steam.4')
        self.install()
        self.assertEqual(self.h('override', show_fps=2, graphics=1)['rc'], 0)
        r = self.run_launch()
        text = self.profile_text()
        self.assertEqual((r['prepare']['rc'], r['prepare']['overlay']), (0, 2), r)
        self.assertIn('show_fps = false\n', text)
        self.assertIn('\n[debug]\nenv = DXVK_HUD=fps,frametimes,memory,gpuload\n', text)
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')['status'], PW_OK)
        # Four variables of the player + the HUD = the parser's five lines.
        self.assertEqual(self.h('override', env_fill=4)['rc'], 0)
        r = self.run_launch()
        text = self.profile_text()
        self.assertEqual((r['prepare']['rc'], r['prepare']['overlay'], text.count('\nenv = ')), (0, 2, 5))
        self.assertTrue(text.rstrip().endswith('env = DXVK_HUD=fps,frametimes,memory,gpuload'))
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')['status'], PW_OK)
        # OpenGL (Zink) and GDI: the counter of the runtime instead.
        for graphics in (2, 3):
            with self.subTest(graphics=graphics):
                self.assertEqual(self.h('override', graphics=graphics)['rc'], 0)
                r = self.run_launch()
                text = self.profile_text()
                self.assertEqual((r['prepare']['rc'], r['prepare']['overlay']), (0, 1))
                self.assertIn('show_fps = true\n', text); self.assertNotIn('DXVK_HUD', text)
        self.assertEqual(self.h('override', show_fps=1, graphics=1)['rc'], 0)
        r = self.run_launch()
        self.assertEqual(r['prepare']['overlay'], 1); self.assertIn('show_fps = true\n', self.profile_text())

    def test_session_dualsense_summary_and_switch_count_reach_diagnostics(self):
        """runtime.stage 859 = use mask, runtime.failed 859 = unknown effects, runtime.stage 860 = switches (docs/RUNTIME_05.md
        section 0); a session without the lines (runtime .4) emits neither."""
        self.runtime()
        self.install()
        r = self.run_launch('start', now=1700000000)
        self.logs(CLEAN_LOG)
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700000500)
        self.assertEqual((back['finish'], back['ds_stage'], back['ds_failed'], back['switch_stage']), (0, -1, -1, -1))
        r = self.run_launch('start', now=1700000000)
        self.logs(CLEAN_LOG + rec(5, 'PW_WINE64 dualsense summary reads=10 writes=2 touch=0 motion=0 effects=0x22 light=1 motors=1 unknown=3') +
                  rec(6, 'PW_WINE64 input switch mode=mixed') + rec(7, 'PW_WINE64 input switch count=2'))
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700000500)
        self.assertEqual((back['finish'], back['outcome'], back['ds_stage'], back['ds_failed'], back['switch_stage']), (0, 1, 1 | 2 | 4 | 8 | 16, 3, 2))
        r = self.run_launch('start', now=1700000000)
        self.logs(CLEAN_LOG + rec(5, 'PW_WINE64 dualsense summary reads=10 writes=0 touch=0 motion=9 effects=0x0 light=0 motors=0 unknown=0'))
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700000500)
        self.assertEqual((back['ds_stage'], back['ds_failed'], back['switch_stage']), (1 | 64, -1, -1))

    @unittest.skipUnless((ROOT / 'docker/runtime/prefix-cjk.reg').is_file(), 'runtime part of CJK (docker/runtime/prefix-cjk.reg) not merged yet')
    def test_cjk_registry_applies_after_upgrade_to_an_existing_prefix(self):
        self.runtime()
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        prefix = self.work / 'prospero/prefixes/steam-220'
        hive = prefix / 'system.reg'
        hive.write_text('WINE REGISTRY Version 2\n\n' + r'[Software\\Wine] 1' + '\n"GameValue"="keep"\n')
        font = 'drive_c/windows/Fonts/NotoSansCJKsc-Regular.otf'
        version = '0.2.0-ps5pcgl.39'
        rt = self.runtime(version=version, template_extra={font: b'font'})
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, []), r)
        self.assertEqual((prefix / font).read_bytes(), b'font')
        self.assertNotIn('Noto Sans CJK SC', hive.read_text())

        shutil.copyfile(ROOT / 'docker/runtime/prefix-cjk.reg', rt / 'prefix-cjk.reg')
        (prefix / font).unlink()
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, []), r)
        self.assertFalse((prefix / '.ps5steam-reg-cjk').exists())

        (prefix / font).write_bytes(b'font')
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, [12]), r)
        migrated = hive.read_text()
        self.assertIn('"GameValue"="keep"', migrated)
        self.assertIn('"MS Gothic"="Noto Sans CJK SC"', migrated)
        self.assertIn(r'"Tahoma"=str(7):"NotoSansCJKsc-Regular.otf,Noto Sans CJK SC\0"', migrated)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, [13]), r)
        self.assertEqual(hive.read_text(), migrated)

    @unittest.skipUnless((ROOT / 'docker/runtime/prefix-cjk.reg').is_file(), 'runtime part of CJK (docker/runtime/prefix-cjk.reg) not merged yet')
    def test_cjk_registry_uses_the_font_in_the_thin_prefix_base(self):
        version = '0.2.0-ps5pcgl.39'
        font = 'drive_c/windows/Fonts/NotoSansCJKsc-Regular.otf'
        self.thin_runtime(version=version, template_extra={font: b'font', 'system.reg': b'WINE REGISTRY Version 2\n'})
        shutil.copyfile(ROOT / 'docker/runtime/prefix-cjk.reg',
                        self.work / 'homebrew/PPSA99995/prefix-cjk.reg')
        self.install()
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, [12]), r)
        prefix = self.work / 'prospero/prefixes/steam-220'
        self.assertFalse((prefix / font).exists())
        self.assertIn('"SimSun"="Noto Sans CJK SC"', (prefix / 'system.reg').read_text())
        self.assertEqual((self.work / 'prospero/base' / version / font.removeprefix('drive_c/')).read_bytes(), b'font')

    def test_media_and_dotnet_registry_reach_existing_prefixes_once(self):
        """Runtime .4 (capabilities media, dotnet): prefix-media.reg / prefix-dotnet.reg of the runtime package merged into
        system.reg of the game's prefix once (stamp), again for a changed fragment; a runtime without the capability or
        without the file leaves the prefix alone and the launch goes on (best effort, runtime.failed 855 errno)."""
        self.runtime()
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        prefix = self.work / 'prospero/prefixes/steam-220'
        hive = prefix / 'system.reg'
        hive.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        # Every launch: ActiveComputerName, which wineboot would make (GetComputerName; Minion Masters), once.
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('\n[System\\\\ControlSet001\\\\Control\\\\ComputerName\\\\ActiveComputerName] 0\n'
                      '"ComputerName"="PS5"\n', hive.read_text())
        self.assertIn('[Hardware\\\\Description\\\\System\\\\CentralProcessor\\\\0] ', hive.read_text())   # night 2026-11-16 A21
        before = hive.read_text()
        media = '[Software\\\\Classes\\\\CLSID\\\\{1F1E273D-12C0-4B3A-8E9B-1933C2498AEA}] 1793126645\n@="wg_h264_decoder"\n'
        net = '[Software\\\\Microsoft\\\\.NETFramework] 1\n"InstallRoot"="C:\\\\windows\\\\Microsoft.NET\\\\Framework64\\\\"\n'
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, []))           # .3: no capability, nothing read
        self.assertEqual(hive.read_text(), before)
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        rt = self.runtime(caps=('return', 'exit', 'media', 'dotnet'), version=VERSION)
        (rt / 'prefix-media.reg').write_text(media)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry'], r['registry_error']), (0, [0, 6], errno.ENOENT), r)   # dotnet file missing
        self.assertEqual(hive.read_text(), before + '\n' + media)
        (rt / 'prefix-dotnet.reg').write_text(net)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, [1, 4]), r)                                       # media already
        self.assertEqual(hive.read_text(), before + '\n' + media + '\n' + net)
        self.assertTrue((prefix / '.ps5steam-reg-media').is_file()); self.assertTrue((prefix / '.ps5steam-reg-dotnet').is_file())
        (rt / 'prefix-media.reg').write_text(media.replace('wg_h264_decoder', 'wg_h264_decoder2'))
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, [0, 5]), r)
        self.assertEqual(hive.read_text().count('wg_h264_decoder'), 1)
        self.assertIn('wg_h264_decoder2', hive.read_text())
        # Runtime .23 (PEERS B32, Wine 1138): prefix-wgi.reg has no capability - merged once when the runtime folder carries it.
        wgi = ('[Software\\\\Microsoft\\\\WindowsRuntime\\\\ActivatableClassId\\\\Windows.Gaming.Input.ArcadeStick] 0\n'
               '"DllPath"="C:\\\\windows\\\\system32\\\\windows.gaming.input.dll"\n')
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, [1, 5]), r)                                       # no file: no kind 2
        (rt / 'prefix-wgi.reg').write_text(';; WGI classes\n\n' + wgi)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, [1, 5, 8]), r)
        self.assertIn(wgi, hive.read_text()); self.assertTrue((prefix / '.ps5steam-reg-wgi').is_file())
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['registry']), (0, [1, 5, 9]), r)
        self.assertEqual(hive.read_text().count('Windows.Gaming.Input.ArcadeStick'), 1)

    def test_wave4_dead_zone_only_for_a_runtime_that_declares_it(self):
        # The pinned fork (return, exit, stick_keys, library128) has no dead zone key: never written, profile accepted.
        self.runtime(caps=('return', 'exit', 'stick_keys', 'library128'))
        self.install()
        self.assertEqual(self.h('override', input=2, preset=2, deadzone=35)['rc'], 0)
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('deadzone', self.profile_text())
        self.assertIn('left_stick_up = w', self.profile_text())          # the fork's own capability is used
        # A runtime declaring the capability gets the player's value.
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(caps=('return', 'exit', 'stick_keys', 'deadzone'))
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertIn('stick_deadzone = 35\n', self.profile_text())

    def test_wine_diagnostic_log_reaches_the_profile_only_for_a_runtime_with_wine_debug(self):
        """'Log diagnostyczny Wine' (Opcje runtime): the editor's level is kept in the game profile and becomes
        [debug] winedebug for every 0.2.0 runtime (the title's own key since v0.2.0); another runtime that does not
        declare wine_debug gets no such key (its parser could refuse the whole profile) and the game still starts."""
        self.runtime()
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertNotIn('winedebug', self.profile_text())                                  # off: the title's own channels
        e = self.h('edit', game=self.game, release=0, controls=0, wine_debug=1)['profile']
        self.assertEqual(e['wine_debug'], 1)
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('\n[debug]\nwinedebug = err+all,+seh,+loaddll,+process\n', self.profile_text())
        path = self.work / f'prospero/profiles/steam-{APPID}.profile'
        for fork in (False, True):
            c = self.contract('profile', path, self.work / 'prospero/input', fork=fork)
            self.assertEqual((c['status'], c['winedebug']), (PW_OK, 'err+all,+seh,+loaddll,+process'))
        self.assertEqual(self.h('edit', game=self.game, release=0, controls=0, wine_debug=2)['profile']['wine_debug'], 2)
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('winedebug = warn+all,+seh,+loaddll,+process,+file,+module\n', self.profile_text())
        # A runtime of another version without the declaration: no key, the launch goes on.
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        self.runtime(version='0.3.0-test.1')
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('winedebug', self.profile_text())
        self.assertEqual(self.h('edit', game=self.game, release=0, controls=0, wine_debug=0)['profile']['wine_debug'], 0)

    def test_own_wine_channels_win_over_the_log_level(self):
        """'Własne kanały Wine' (record version 10, 2026-10-30): the player's channel list becomes [debug] winedebug in place
        of the level's; removed, the level applies again. An invalid list never reaches a saved profile."""
        self.runtime()
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        e = self.h('edit', game=self.game, release=0, controls=0, wine_debug=2, wine_channels='+reg,+seh')['profile']
        self.assertEqual((e['wine_debug'], e['wine_channels']), (2, '+reg,+seh'))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('\n[debug]\nwinedebug = +reg,+seh\n', self.profile_text())
        c = self.contract('profile', self.work / f'prospero/profiles/steam-{APPID}.profile', self.work / 'prospero/input')
        self.assertEqual((c['status'], c['winedebug']), (PW_OK, '+reg,+seh'))
        self.assertEqual(self.h('edit', game=self.game, release=0, controls=0, wine_channels='+REG')['rc'], -1)
        e = self.h('edit', game=self.game, release=0, controls=0, wine_channels='-')['profile']
        self.assertEqual((e['wine_debug'], e['wine_channels']), (2, ''))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('winedebug = warn+all,+seh,+loaddll,+process,+file,+module\n', self.profile_text())

    def test_wave4_steamworks_gets_owned_dlc_without_depots_and_the_game_language(self):
        self.runtime()
        self.install()
        r = self.run_launch(listdlc='9001,9002,0,220,9003', language='german')
        self.assertEqual((r['prepare']['rc'], r['listdlc_calls']), (0, 1), r)
        app_ini = (self.game / 'bin/steam_settings/configs.app.ini').read_text()
        dlcs = sorted(int(line.split('=')[0]) for line in app_ini.splitlines() if line.split('=')[0].isdigit())
        self.assertEqual(dlcs, [9001, 9002, 9003])          # depot DLC + listofdlc, no duplicates, no 0, not the game
        self.assertIn('language=german\n', (self.game / 'bin/steam_settings/configs.user.ini').read_text())
        # The list call failing keeps the depot DLC; no language set = console language (host: english).
        r = self.run_launch(listdlc='fail', language='-')
        self.assertEqual(r['prepare']['rc'], 0, r)
        app_ini = (self.game / 'bin/steam_settings/configs.app.ini').read_text()
        self.assertEqual(sorted(int(l.split('=')[0]) for l in app_ini.splitlines() if l.split('=')[0].isdigit()), [9001])
        self.assertIn('language=english\n', (self.game / 'bin/steam_settings/configs.user.ini').read_text())
        # A cancel during the list call stops before the prefix.
        r = self.run_launch(listdlc='9002', cancel_stage=STAGE['STEAMWORKS'])
        self.assertEqual((r['prepare']['rc'], r['prepare']['error']), (-1, E['CANCELLED']))

    def test_item23a_source_sdk_base_apps_owned_by_the_account_reach_gbe(self):
        """PEERS_2026-11-16 item 23a (wired in game_launch.c): a Source SDK Base app the account owns (Black Mesa asks for 215)
        goes to steam_settings/owned_app_ids.txt and depots.txt (stock gbe's BIsSubscribedApp), never to the DLC list; an app
        the account does not own (or an unknown licence) is not written."""
        self.runtime()
        self.install()
        settings = self.game / 'bin/steam_settings'
        r = self.run_launch(stub_appid=215, owns_stub=1)
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((settings / 'owned_app_ids.txt').read_text().split(), ['215'])
        self.assertIn('215', (settings / 'depots.txt').read_text().split())
        app_ini = (settings / 'configs.app.ini').read_text()
        self.assertNotIn('215=', app_ini)                                       # not a DLC
        r = self.run_launch(stub_appid=215, owns_stub=0)                         # not owned: the file goes
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertFalse((settings / 'owned_app_ids.txt').exists())
        self.assertNotIn('215', (settings / 'depots.txt').read_text().split() if (settings / 'depots.txt').exists() else [])
        r = self.run_launch(stub_appid=218, owns_stub=-1)                        # unknown licence: only 1 counts
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertFalse((settings / 'owned_app_ids.txt').exists())

    def test_item23c_install_script_language_subkey_follows_the_game_language(self):
        """PEERS_2026-11-16 item 23c (wired in game_launch.c): the Registry section of installscript.vdf takes the language
        subkey of the launch's game language (Far Cry 3), else the English one; a changed language merges again."""
        self.runtime()
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        hive = self.work / 'prospero/prefixes/steam-220/system.reg'
        hive.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        (self.game / 'installscript.vdf').write_text(
            '"InstallScript" { "Registry" { "HKEY_LOCAL_MACHINE\\\\Software\\\\Ubisoft\\\\Far Cry 3" { "string" { '
            '"english" { "Language" "English" } "polish" { "Language" "Polish" } "german" { "Language" "Deutsch" } } } } }')
        r = self.run_launch(language='german')
        self.assertEqual((r['prepare']['rc'], r['prepare']['lang']['language']), (0, 'german'), r)
        text = hive.read_text()
        self.assertIn('"Language"="Deutsch"\n', text); self.assertNotIn('"Language"="English"', text)
        r = self.run_launch(language='polish')                                   # another language: merged again
        self.assertEqual((r['prepare']['rc'], r['prepare']['lang']['language']), (0, 'polish'), r)
        text = hive.read_text()
        self.assertIn('"Language"="Polish"\n', text); self.assertNotIn('"Language"="Deutsch"', text)
        r = self.run_launch(language='french')                                   # no French subkey: English
        self.assertEqual((r['prepare']['rc'], r['prepare']['lang']['language']), (0, 'french'), r)
        self.assertIn('"Language"="English"\n', hive.read_text())

    # ---- "Język gry" (docs/GAME_PROFILES.md): default, per-game override, automatic fallback ----------------
    def user_ini(self):
        return (self.game / 'bin/steam_settings/configs.user.ini').read_text()

    def supported_txt(self):
        return (self.game / 'bin/steam_settings/supported_languages.txt').read_text().split()

    def test_game_language_falls_back_to_english_when_the_game_lacks_it_dirt_rally(self):
        """DiRT Rally: "polish" without Polish files crashed after the logo; Steam reports English to such a game."""
        self.runtime()
        self.install()
        dirt = 'brazilian,english,french,german,italian,russian,spanish'
        r = self.run_launch(language='polish', applangs=dirt, langdepots='english,french,german,italian,spanish,russian,brazilian')
        p = r['prepare']
        self.assertEqual(p['rc'], 0, r)
        self.assertEqual((p['lang']['language'], p['lang']['reason']), ('english', 2))
        self.assertEqual(p['lang']['note'], 'polski niedostępny — angielski')
        self.assertIn('language=english\n', self.user_ini())
        self.assertEqual(sorted(self.supported_txt()), sorted(dirt.split(',')))   # the game's own list (gbe answers from it)
        # The list is kept for offline starts: Steam unreachable, the launch data and the language list from the last start.
        r = self.run_launch(language='polish', appinfo=-1, applangs='fail')
        self.assertEqual((r['prepare']['rc'], r['prepare']['appinfo_cached'], r['prepare']['lang']['language']), (0, 1, 'english'), r)
        self.assertIn('language=english\n', self.user_ini())
        # The game has the language: used as chosen.
        r = self.run_launch(language='german', applangs=dirt)
        self.assertEqual((r['prepare']['lang']['language'], r['prepare']['lang']['reason'], r['prepare']['lang']['note']),
                         ('german', 0, ''))
        self.assertIn('language=german\n', self.user_ini())

    def test_game_language_from_depots_only_and_unknown_list(self):
        self.runtime()
        self.install()
        # No appinfo list (op missing): the language depots tell it (English always with them).
        r = self.run_launch(language='polish', langdepots='german,french')
        self.assertEqual((r['prepare']['lang']['language'], r['prepare']['lang']['reason']), ('english', 2), r)
        self.assertEqual(sorted(self.supported_txt()), ['english', 'french', 'german'])
        self.assertFalse((self.game / '.ps5steam/languages.bin').exists())   # stored only from an appinfo answer
        # Nothing known (no list, no language depots, nothing stored): the chosen language, every gbe language listed.
        r = self.run_launch(language='polish', applangs='none')
        self.assertEqual((r['prepare']['lang']['language'], r['prepare']['lang']['reason']), ('polish', 1), r)
        self.assertIn('language=polish\n', self.user_ini())
        self.assertEqual(len(self.supported_txt()), 30)
        # No English in the game: its first language in the settings order.
        r = self.run_launch(language='polish', applangs='japanese,german')
        self.assertEqual((r['prepare']['lang']['language'], r['prepare']['lang']['reason'],
                          r['prepare']['lang']['note']), ('german', 3, 'polski niedostępny — niemiecki'), r)

    def test_game_language_override_in_the_profile_wins_over_the_default(self):
        self.runtime()
        self.install()
        r = self.run_launch(language='polish', applangs='english,french,german')
        self.assertIn('language=english\n', self.user_ini())
        # "Język gry: francuski" (settings index 4) in the profile editor: kept by the editor save, used by the launch.
        e = self.h('edit', game=self.game, release=0, controls=0, game_language=4)
        self.assertEqual((e['rc'], e['profile']['game_language']), (0, 4), e)
        self.assertEqual(self.h('langchoice')['choice'], 4)
        r = self.run_launch(language='polish', applangs='english,french,german')
        self.assertEqual((r['prepare']['lang']['language'], r['prepare']['lang']['reason']), ('french', 0), r)
        self.assertEqual(r['profile']['game_language'], 4)   # the launch's own save keeps the player's choice
        self.assertIn('language=french\n', self.user_ini())
        # An override the game lacks falls back the same way ("polski" = 1).
        self.h('edit', game=self.game, release=0, controls=0, game_language=1)
        r = self.run_launch(language='german', applangs='english,french,german')
        self.assertEqual(r['prepare']['lang']['note'], 'polski niedostępny — angielski', r)
        # Back to "Domyślny": the settings default again.
        self.h('edit', game=self.game, release=0, controls=0, game_language=0)
        r = self.run_launch(language='german', applangs='english,french,german')
        self.assertEqual(r['prepare']['lang']['language'], 'german', r)
        self.assertEqual(self.h('langchoice')['choice'], 0)

    def test_game_language_picker_lists_the_game_languages(self):
        self.runtime()
        # Not installed, no network: unknown list, every language offered.
        r = self.h('languages', network=0, language='polish')
        self.assertEqual((r['rc'], r['supported'], r['source'], r['effective'], r['reason']), (0, 0, 0, 'polish', 1), r)
        self.assertEqual(len(r['choices']), 30)
        self.assertEqual(r['choices'][:3], ['polish', 'english', 'german'])          # settings order
        # Not installed, network: the appinfo list.
        r = self.h('languages', network=1, language='polish', applangs='english,french')
        self.assertEqual((r['choices'], r['effective'], r['note'], r['source'], r['applangs_calls']),
                         (['english', 'french'], 'english', 'polski niedostępny — angielski', 1, 1), r)
        # Installed and launched once: the stored list, no network call; the player's choice always listed.
        self.install()
        self.run_launch(language='polish', applangs='english,french', langdepots='french')
        self.h('override', game_language=5)   # hiszpański
        r = self.h('languages', network=1, game=self.game, language='polish', applangs='english')
        self.assertEqual((r['applangs_calls'], r['source'], r['choice'], r['wanted'], r['effective'], r['reason']), (0, 3, 5, 'spanish', 'english', 2), r)
        self.assertEqual(r['choices'], ['english', 'french', 'spanish'])

    def test_game_language_epic_uses_the_override_as_epiclocale(self):
        self.runtime()
        self.epic_game()
        r = self.epic_launch('start', language='polish')
        self.assertEqual((r['prepare']['lang']['language'], r['prepare']['lang']['reason']), ('polish', 1), r)
        self.assertIn('-epiclocale=pl', self.epic_args())
        self.assertEqual(self.h('override', appid=EPIC_ID, game_language=3)['rc'], 0)   # niemiecki
        r = self.epic_launch('start', language='polish')
        self.assertEqual(r['start']['rc'], 0, r)
        self.assertIn('-epiclocale=de', self.epic_args())
        l = self.h('languages', appid=EPIC_ID, language='polish')
        self.assertEqual((l['rc'], l['supported'], l['effective'], len(l['choices'])), (0, 0, 'german', 30), l)

    def test_wave4_profiles_list_is_cleaned_of_stale_entries_at_start(self):
        self.runtime(caps=('return', 'exit', 'library128'))
        profiles = self.work / 'prospero/profiles'
        lst = profiles / 'profiles.lst'
        # No /data grant or no index yet: nothing to do.
        self.assertEqual(self.h('cleanup', nodata=1)['rc'], 1)
        self.assertEqual((self.h('cleanup')['rc'], self.h('cleanup')['dropped']), (0, 0))
        self.assertFalse(lst.exists())
        self.install()
        self.assertEqual(self.run_launch('start', installed='220')['start']['rc'], 0)
        text = self.profile_text()
        for appid in (330, 440):
            (profiles / f'steam-{appid}.profile').write_text(text.replace('220', str(appid)))
        # 330: installed with a profile; 440: profile left, game gone; 550: listed without a .profile.
        lst.write_text('pinball.profile\nsteam-220.profile\nsteam-330.profile\nsteam-440.profile\nsteam-550.profile\n')
        before = lst.stat().st_mtime_ns
        r = self.h('cleanup', installed='220,330')
        self.assertEqual((r['rc'], r['dropped']), (0, 2), r)
        names = self.contract('catalog', lst)['names']
        self.assertEqual(names, ['pinball.profile', 'steam-220.profile', 'steam-330.profile'])
        self.assertTrue((profiles / 'steam-440.profile').exists())     # files are never removed here
        # Nothing stale: the file is not rewritten.
        before = lst.stat().st_mtime_ns
        self.assertEqual(self.h('cleanup', installed='220,330')['dropped'], 0)
        self.assertEqual(lst.stat().st_mtime_ns, before)
        # A runtime that cannot be checked: the list (and its limit) is left alone.
        lst.write_text('steam-220.profile\nsteam-550.profile\n')
        shutil.move(str(self.work / 'homebrew/PPSA99995'), str(self.work / 'rt-away'))
        r = self.h('cleanup', installed='220')
        self.assertEqual((r['rc'], r['dropped']), (0, 0))
        self.assertEqual(lst.read_text(), 'steam-220.profile\nsteam-550.profile\n')
        shutil.move(str(self.work / 'rt-away'), str(self.work / 'homebrew/PPSA99995'))
        # Without the install table only missing .profile files count.
        lst.write_text('steam-220.profile\nsteam-440.profile\nsteam-550.profile\npinball.profile\n')
        r = self.h('cleanup', noinstalled=1)
        self.assertEqual((r['rc'], r['dropped']), (0, 1))
        self.assertEqual(self.contract('catalog', lst)['names'], ['pinball.profile', 'steam-220.profile', 'steam-440.profile'])

    # ---- every failure step -----------------------------------------------------------------
    def test_runtime_and_data_failures(self):
        self.install()
        r = self.run_launch(nodata=1)
        self.assert_failed(r, E['NO_DATA'], STAGE['RUNTIME'])
        self.assertEqual(r['root_kind'], 0)
        r = self.run_launch()
        self.assert_failed(r, E['RUNTIME_MISSING'], STAGE['RUNTIME'])
        rt = self.runtime(damage='eboot.bin')
        r = self.run_launch()
        self.assert_failed(r, E['RUNTIME_DAMAGED'], STAGE['RUNTIME'], 'uszkodzone')
        shutil.rmtree(rt)
        self.runtime(gbe=False)
        r = self.run_launch()
        self.assert_failed(r, E['RUNTIME_DAMAGED'], STAGE['STEAMWORKS'])
        self.assertTrue(r['prepare']['reason'])
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.orig64)   # nothing swapped
        shutil.rmtree(rt)
        shutil.rmtree(self.template)
        self.runtime(template=False)
        r = self.run_launch()
        self.assert_failed(r, E['RUNTIME_DAMAGED'], STAGE['PREFIX'], 'szablonu')
        self.runtime()
        (self.template / 'system.reg').write_bytes(b'changed')
        r = self.run_launch()
        self.assert_failed(r, E['PREFIX'], STAGE['PREFIX'], 'uszkodzony')
        self.assertFalse((self.work / 'prospero/prefixes/steam-220').exists())

    def test_install_licence_and_appinfo_failures(self):
        self.runtime()
        self.install()
        self.assert_failed(self.run_launch(locate=1), E['NOT_INSTALLED'], STAGE['INSTALL'])
        self.assert_failed(self.run_launch(locate=2), E['BUSY'], STAGE['INSTALL'], 'Pobieraniu')
        self.assert_failed(self.run_launch(locate=3), E['NOT_INSTALLED'], STAGE['INSTALL'], 'Nośnik')
        self.assert_failed(self.run_launch(owns=0), E['LICENSE'], STAGE['LICENSE'])
        self.assert_failed(self.run_launch(owns=-1), E['OFFLINE'], STAGE['LICENSE'], 'Zaloguj')
        self.assert_failed(self.run_launch(steamid=0), E['OFFLINE'], STAGE['LICENSE'])
        # No launch data from Steam and none cached by an earlier online start: refused.
        self.assert_failed(self.run_launch(appinfo=1), E['OFFLINE'], STAGE['EXECUTABLE'], 'danych gry')
        # Nothing was touched by a refused launch.
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.orig64)
        self.assertFalse((self.work / 'prospero/prefixes').exists())
        (self.game / '.ps5steam/install.rec').unlink()
        self.assert_failed(self.run_launch(), E['NOT_INSTALLED'], STAGE['INSTALL'], 'niekompletne')

    def test_family_copy_offline_access_loss_block_and_player_binding(self):
        self.runtime()
        self.install()
        save = self.game / 'saves/slot'
        save.parent.mkdir(exist_ok=True)
        save.write_bytes(b'local save')
        out = self.run_launch('start', family=1, presence=1, cloudfolders=1)
        self.assertEqual((out['start']['rc'],out['presence_calls'],out['cloud_steamid']),(0,1,STEAMID))
        out = self.run_launch('start', family=2, presence=1, owns=-2, appinfo=1)
        self.assertEqual((out['start']['rc'],out['presence_calls'],out['prepare']['appinfo_cached']),(0,0,1))
        for args,why in [({'family':3},'blocked'),({'family':5},'confirm'),({'family':1,'appinfo':-23},'license'),({'owns':0},'Family')]:
            out = self.run_launch('start', **args)
            self.assertEqual(out['prepare']['rc'],-1)
            self.assertIn(why,out['prepare']['reason_en'])
        for args in [{'family':4},{'family':1,'steamid_start':STEAMID+1}]:
            out=self.run_launch('start', presence=1, **args)
            self.assertEqual((out['start']['rc'],out['presence_calls'],out['launches']),(-1,0,0))
        self.assertEqual(save.read_bytes(),b'local save')
        self.assertTrue((self.game / 'bin/Game.exe').is_file())

    def test_steam_branch_emulator_and_cached_launch_match(self):
        self.runtime()
        self.install()
        ini = self.game / 'bin/steam_settings/configs.app.ini'
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertIn('branch_name=public', ini.read_text())
        self.assert_failed(self.run_launch(branch='legacy', appinfo=1), E['OFFLINE'], STAGE['EXECUTABLE'])
        self.assertEqual(self.run_launch(branch='legacy')['prepare']['rc'], 0)
        self.assertIn('branch_name=legacy', ini.read_text())
        self.assertEqual(self.run_launch(branch='legacy', appinfo=1)['prepare']['appinfo_cached'], 1)
        # Withdrawn by the developer: the installed copy still starts from its own cached data.
        self.assertEqual(self.run_launch(branch='legacy', appinfo=-24)['prepare']['appinfo_cached'], 1)
        for opts in [dict(branch='other', appinfo=-24), dict(branch='other', appinfo=1), dict(appinfo=1)]:
            self.assert_failed(self.run_launch(**opts), E['OFFLINE'], STAGE['EXECUTABLE'])

    def test_early_offline_start_uses_installed_branch_when_private_choice_lost(self):
        self.runtime()
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        data = b'PS5BRCH1' + b'legacy'.ljust(65, b'\0') + bytes(64 * 9)
        (self.game / '.ps5steam/branch.bin').write_bytes(data + struct.pack('<I', zlib.crc32(data)))
        self.assert_failed(self.run_launch(appinfo=1), E['OFFLINE'], STAGE['EXECUTABLE'])
        self.assertEqual(self.run_launch(branch='legacy')['prepare']['rc'], 0)
        out = self.run_launch('start', owns=-2, appinfo=1)
        self.assertEqual((out['start']['rc'], out['prepare']['appinfo_cached']), (0, 1))
        self.assertIn('branch_name=legacy', (self.game / 'bin/steam_settings/configs.app.ini').read_text())

    def test_personal_start_with_saved_appinfo_after_cm_failure(self):
        self.runtime()
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'],0)
        for owns,rc in [(1,-5),(-2,-5),(-2,1)]:
            out=self.run_launch('start',owns=owns,appinfo=rc)
            self.assertEqual((out['start']['rc'],out['prepare']['appinfo_cached']),(0,1))

    def test_offline_launch_with_saved_licence_and_cached_launch_data(self):
        # The player's decision 2026-10-26: installed games start offline. A licence from the saved library (-2) opens the
        # gate; an online start caches the launch data (.ps5steam/appinfo.bin) that a later offline start uses.
        self.runtime()
        self.install()
        r = self.run_launch(owns=-2)
        self.assertEqual((r['prepare']['rc'], r['prepare']['licence_cached'], r['prepare']['appinfo_cached']), (0, 1, 0), r)
        self.assertTrue((self.game / '.ps5steam/appinfo.bin').exists())
        r = self.run_launch(owns=-2, appinfo=1)
        self.assertEqual((r['prepare']['rc'], r['prepare']['licence_cached'], r['prepare']['appinfo_cached']), (0, 1, 1), r)
        # A cache of another game (or a damaged file) is never used.
        data = bytearray((self.game / '.ps5steam/appinfo.bin').read_bytes()); data[16] ^= 0xFF
        (self.game / '.ps5steam/appinfo.bin').write_bytes(bytes(data))
        self.assert_failed(self.run_launch(appinfo=1), E['OFFLINE'], STAGE['EXECUTABLE'], 'danych gry')

    def test_executable_and_compatibility_failures(self):
        self.runtime()
        self.install(exe=False)
        r = self.run_launch()
        self.assert_failed(r, E['EXECUTABLE'], STAGE['DRM'])
        self.assertEqual(r['profile']['compat'], COMPAT_UNSUPPORTED)
        shutil.rmtree(self.game)
        self.install(stub='2.1')
        r = self.run_launch()
        self.assert_failed(r, E['DRM'], STAGE['DRM'], 'niewspierane: SteamStub 2.1 (x86)')
        self.assertTrue(r['prepare']['reason_en'].startswith('unsupported: SteamStub 2.1 (x86)'), r['prepare'])
        self.assertEqual((r['profile']['compat'], r['profile']['drm']), (COMPAT_UNSUPPORTED, DRM_STEAMSTUB))   # status for the details screen
        self.assertFalse((self.game / 'bin/Game.ps5steam.exe').exists())
        # The player may still mark it as working (gbe emulation only): then the launch proceeds.
        self.assertEqual(self.h('override', compat=COMPAT_WORKS)['rc'], 0)
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertEqual(self.h('override', compat=COMPAT_UNSUPPORTED)['rc'], 0)
        self.assert_failed(self.run_launch(), E['UNSUPPORTED'], STAGE['DRM'], 'oznaczone')
        # Denuvo: refused like an anti-cheat, with its own note (Planet Coaster, Marvel's Midnight Suns).
        shutil.rmtree(self.game); shutil.rmtree(self.private / 'profiles')
        self.install(stub='denuvo')
        r = self.run_launch()
        self.assert_failed(r, E['UNSUPPORTED'], STAGE['DRM'], 'Denuvo')
        self.assertTrue(r['prepare']['reason_en'].startswith('unsupported: Denuvo'), r['prepare'])
        self.assertEqual((r['profile']['compat'], r['profile']['drm']), (COMPAT_UNSUPPORTED, DRM_UNSUPPORTED))
        # A missing executable override is reported, not replaced silently.
        shutil.rmtree(self.game)
        shutil.rmtree(self.private / 'profiles')
        self.install()
        self.assertEqual(self.h('override', exe_override='bin/Missing.exe')['rc'], 0)
        self.assert_failed(self.run_launch(), E['EXECUTABLE'], STAGE['EXECUTABLE'], 'nie istnieje')
        # Direct3D 12 needs the runtime's VKD3D capability.
        shutil.rmtree(self.private / 'profiles')
        self.assertEqual(self.h('override', graphics=4)['rc'], 0)
        r = self.run_launch()
        self.assert_failed(r, E['UNSUPPORTED'], STAGE['PROFILE'], 'Direct3D 12')

    def test_start_failures_library_full_refused_and_no_backend(self):
        self.runtime()
        self.install()
        lst = self.work / 'prospero/profiles/profiles.lst'
        lst.parent.mkdir(parents=True)
        lst.write_text(''.join(f'game{i}.profile\n' for i in range(32)))
        r = self.run_launch('start')
        self.assertEqual((r['prepare']['rc'], r['start']['rc'], r['start']['error']), (0, -1, E['LIBRARY_FULL']))
        self.assertEqual(r['failed_code'], 809)
        self.assertEqual(r['launches'], 0)
        lst.write_text('game0.profile\n')
        r = self.run_launch('start', lnc=0x80020003)
        self.assertEqual((r['start']['rc'], r['start']['error']), (-1, E['REFUSED']))
        self.assertEqual(r['launches'], 1)
        r = self.run_launch('start', backend=0)
        self.assertEqual((r['prepare']['rc'], r['start']['rc'], r['start']['error']), (0, -1, E['UNAVAILABLE']))
        self.assertEqual(self.contract('catalog', lst)['names'], ['game0.profile', 'steam-220.profile'])

    def test_cancel_stops_at_the_next_step_without_a_partial_prefix(self):
        self.runtime()
        self.install()
        r = self.run_launch(cancel_stage=STAGE['PREFIX'])
        self.assert_failed(r, E['CANCELLED'], STAGE['PREFIX'])
        prefixes = self.work / 'prospero/prefixes'
        self.assertFalse((prefixes / 'steam-220').exists())
        r = self.run_launch(cancel_stage=STAGE['EXECUTABLE'])
        self.assert_failed(r, E['CANCELLED'], STAGE['EXECUTABLE'])
        # The next launch resumes and completes.
        r = self.run_launch('start')
        self.assertEqual((r['prepare']['rc'], r['start']['rc']), (0, 0))
        self.assertEqual((prefixes / 'steam-220/drive_c/.ps5steam-template').read_text().strip(), VERSION)

    # ---- return from the runtime --------------------------------------------------------------
    def logs(self, text, index=0, profile='steam-220'):
        logs = self.work / 'prospero/logs'
        logs.mkdir(parents=True, exist_ok=True)
        (logs / f'session-{index}.log').write_text(report_line(profile, 1700000010) + text)
        (logs / 'next.txt').write_text(str(index + 1))

    def test_last_session_reason_is_kept_for_the_library(self):
        """Night 2026-11-15 P1 (docs/SESSION_REASON.md): game_launch_finish classifies the session log and keeps the reason in
        <private>/launch/<stem>.last; runtime.stage 880 = code (+ 1000000 + Visual C++ year); a clean session clears it."""
        self.runtime()
        self.install()
        self.assertEqual(self.h('last')['rc'], 1)
        r = self.run_launch('start', now=1700000000)
        self.logs(rec(1, 'WINE 0024:err:module:import_dll Library MFC80.DLL (which is needed by L"Z:\\\\x\\\\GameSub.exe") not found') +
                  rec(2, 'PW_WINE64 exit sink_calls=1') + rec(3, 'PW_WINE64 session_end reason=wine-exit'))
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700000500)
        self.assertEqual((back['finish'], back['outcome'], back['reason_stage'], back['reason_vc']), (0, 3, 2, 2005))
        self.assertEqual(back['changes'], 0)
        last = self.h('last')
        self.assertEqual((last['rc'], last['last']['code'], last['last']['name'], last['last']['vc'], last['last']['at']),
                         (0, 2, 'MFC80.DLL', 2005, 1700000000))
        self.assertTrue((self.private / 'launch' / f'steam-{APPID}.last').is_file())
        r = self.run_launch('start', now=1700000000)
        self.logs(CLEAN_LOG)
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700000500)
        self.assertEqual((back['outcome'], back['reason_stage'], back['reason_vc']), (1, 0, -1))
        self.assertEqual(self.h('last')['last']['code'], 0)
        # no session log: the outcome alone (NO_LOG)
        r = self.run_launch('start', now=1700002000)
        shutil.rmtree(self.work / 'prospero/logs')
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', now=1700002500)
        self.assertEqual((back['outcome'], back['reason_stage']), (6, 11))

    MEMFIX = rec(2, "WINE wine-ps5: a fixed reservation of 0x10000000000 bytes at 0x58000000000 lies beyond the title's address "
                    "space (host limit 0x7f0000000000, reported top 0x7ffffffeffff): status 0xc0000018")

    def test_memory_fix_is_offered_once_after_a_short_session_with_wine_1260s_refusal(self):
        """1.4.5 (docs/GAME_PROFILES.md "Poprawka pamięci po awarii"): a session that ended within 3 minutes with Wine 1260's
        refusal in its log tail offers PW_PS5_HIGH_RESERVE_SHIFT=1 + PW_PS5_VIRTUAL_LIMIT=1 for the game (runtime .38+); Yes writes
        both into the profile's env, No changes nothing; either answer is kept and the game is not asked again until its profile is
        reset. Runtime 906: 1 offered, 2 answered, 3 runtime too old, 4 named already, 10 Yes, 11 No."""
        self.runtime(version='0.2.0-ps5pcgl.38')
        self.install()
        def session(log, last=60, end=1700009000):
            # the window: the log's head time (1700000010) to its last write (mtime), not the app's late recovery (end)
            r = self.run_launch('start', now=1700000000)
            self.logs(log)
            os.utime(self.work / 'prospero/logs/session-0.log', (1700000010 + last, 1700000010 + last))
            return self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=end)
        back = session(CRASH_LOG + self.MEMFIX)
        self.assertEqual((back['finish'], back['memfix'], back['memfix_stage']), (0, 1, 1))
        self.assertEqual(back['changes'], 0)
        back = session(CRASH_LOG + self.MEMFIX, last=500)                                    # not soon after the start
        self.assertEqual((back['memfix'], back['memfix_stage']), (0, 6))
        back = session(CRASH_LOG + self.MEMFIX, last=-20)                                    # written before its head time
        self.assertEqual((back['memfix'], back['memfix_stage']), (0, 6))
        self.assertEqual(session(CRASH_LOG)['memfix'], 0)                                    # no refusal in the log
        self.assertEqual(session(CLEAN_LOG + self.MEMFIX)['memfix'], 1)                      # any outcome
        # No: nothing written, kept, not asked again
        r = self.h('memfix', 0)
        self.assertEqual((r['rc'], r['profile']['env'], r['memfix_stage']), (0, 0, 11))
        self.assertEqual((self.private / 'launch' / f'steam-{APPID}.memfix').read_text(), 'ps5pcgl-memfix/1\nanswer=no\n')
        back = session(CRASH_LOG + self.MEMFIX)
        self.assertEqual((back['memfix'], back['memfix_stage']), (0, 2))
        # the profile reset forgets the answer; Yes writes both lines, the next start has them, the game is not asked again
        self.assertEqual(self.h('memfix_reset')['rc'], 0)
        self.assertFalse((self.private / 'launch' / f'steam-{APPID}.memfix').exists())
        self.assertEqual(session(CRASH_LOG + self.MEMFIX)['memfix'], 1)
        r = self.h('memfix', 1)
        self.assertEqual((r['rc'], r['profile']['env'], r['memfix_stage']), (0, 2, 10))
        r = self.run_launch(); self.assertEqual(r['prepare']['rc'], 0, r)
        lines = self.env_lines(self.profile_text())
        self.assertIn('PW_PS5_HIGH_RESERVE_SHIFT=1', lines); self.assertIn('PW_PS5_VIRTUAL_LIMIT=1', lines)
        back = session(CRASH_LOG + self.MEMFIX)
        self.assertEqual((back['memfix'], back['memfix_stage']), (0, 2))
        # the profile names the shift itself (=0: the player's choice): never asked; Yes then keeps the player's line
        self.assertEqual(self.h('memfix_reset')['rc'], 0)
        self.assertEqual(self.h('override', env_a='PW_PS5_HIGH_RESERVE_SHIFT=0')['rc'], 0)
        back = session(CRASH_LOG + self.MEMFIX)
        self.assertEqual((back['memfix'], back['memfix_stage']), (0, 4))
        r = self.h('memfix', 1)
        self.assertEqual((r['rc'], r['profile']['env']), (0, 2))
        # no free env line for the shift: ENOSPC, nothing kept (asked again after the next such session)
        self.assertEqual(self.h('memfix_reset')['rc'], 0)
        self.assertEqual(self.h('override', env_fill=5)['rc'], 0)
        r = self.h('memfix', 1)
        self.assertEqual((r['rc'], r['errno'], r['memfix_failed'], r['profile']['env']), (-1, 28, 28, 5))
        self.assertFalse((self.private / 'launch' / f'steam-{APPID}.memfix').exists())
        # a runtime before Wine 1266: no offer
        self.assertEqual(self.h('memfix_reset')['rc'], 0)
        self.runtime(version='0.2.0-ps5pcgl.37')
        back = session(CRASH_LOG + self.MEMFIX)
        self.assertEqual((back['memfix'], back['memfix_stage']), (0, 3))
        # purging the game's data (its profile with the fix) forgets the answer too (review fix)
        self.runtime(version='0.2.0-ps5pcgl.38')
        self.assertEqual(self.h('memfix', 0)['rc'], 0)
        self.assertTrue((self.private / 'launch' / f'steam-{APPID}.memfix').exists())
        self.assertEqual(self.h('purge')['rc'], 0)
        self.assertFalse((self.private / 'launch' / f'steam-{APPID}.memfix').exists())

    CAPS19 = ('return', 'exit', 'vkd3d', 'memory_guard', 'audio_surround', 'refresh_120', 'players4', 'pad_playstation', 'overlay', 'base_layers')

    def thin_runtime(self, caps=CAPS19, version='0.2.0-ps5steam.19', template_extra=None):
        """A runtime .19 whose template knows the thin layout (template.json "thin", docs/RUNTIME_19.md section 0.6)."""
        self.runtime(caps=caps, version=version, template_extra=template_extra)
        doc = json.loads((self.template / 'template.json').read_text())
        doc['thin'] = {'format': 'ps5pcgl-thin/1', 'base_root': 'drive_c/windows/', 'stamp': 'thin/1:<version>'}
        doc['dirs'] = ['drive_c/windows/temp']
        (self.template / 'template.json').write_text(json.dumps(doc))
        return version

    def test_runtime_19_new_game_gets_a_thin_prefix_base_layer_and_guard(self):
        """Integration of runtime .19 (docs/RUNTIME_INTEGRATION_19.md): a new game gets the runtime's base layer
        (<prospero>/base/<version>/windows + marker) and a thin prefix; its profile names the layer ([prefix] base), the guard
        state file and the notification texts ([guard]), the in-game menu with the catalogue's words ([overlay]) and the
        record version 12 settings - and the fork's parser takes it. After the session the state file's guard close becomes
        the last session's reason (13 memory, 14 no frame); runtime.stage 884/885 carry codes only."""
        v = self.thin_runtime()
        self.install()
        self.assertEqual(self.h('override', players=3, audio=1, refresh=1, no_frame=1, input=4)['rc'], 0)
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        prefix = self.work / 'prospero/prefixes/steam-220'
        base = self.work / 'prospero/base' / v
        self.assertEqual((prefix / 'drive_c/.ps5steam-template').read_text(), f'thin/1:{v}\n')
        self.assertFalse((prefix / 'drive_c/windows/system32/kernel32.dll').exists())
        self.assertTrue((prefix / 'drive_c/windows/temp').is_dir())
        self.assertTrue((prefix / 'drive_c/users/prospero/Documents/x.txt').is_file())
        self.assertEqual((base / 'windows/system32/kernel32.dll').read_bytes(), b'K' * 5000)
        self.assertTrue((base / '.ps5pcgl-base').read_text().startswith(f'ps5pcgl-base/1 {v} 1 5000'))
        self.assertEqual(r['base_mask'], (1 << 1) | (1 << 3))
        text = self.profile_text()
        state = self.work / 'prospero/state/steam-220.state'
        for line in (f'[prefix]\nbase = {base}/windows\n', '[guard]\nno_frame_s = 60\nstate = %s\n' % state,
                     'warn_text = Grze kończy się pamięć — zapisz grę.\n', '[overlay]\nmenu = on\ntext_title = Menu gry\n',
                     'text_keyboard_hint = X pisz  [] usuń  /\\ spacja  O wstecz\n', 'players = 3\n', 'mode = playstation\n',
                     '[audio]\nspeakers = 5.1\n', 'refresh = 120\n'):
            self.assertIn(line, text)
        self.assertNotIn('memory = off', text)
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input', fork=True)['status'], PW_OK)
        # The redist pool line appears once the pool exists (MFC/PhysX of owned games' installers).
        (self.work / 'prospero/redist/windows/syswow64').mkdir(parents=True)
        self.assertEqual(self.h('override', guard=1, overlay=2)['rc'], 0)
        r = self.run_launch()
        text = self.profile_text()
        self.assertIn(f'base = {base}/windows\nbase = {self.work}/prospero/redist/windows\n', text)
        self.assertIn('[guard]\nmemory = off\n', text); self.assertNotIn('[overlay]', text)
        self.assertEqual(r['base_mask'], (1 << 2) | (1 << 4))      # layer ready, thin prefix kept
        # A session the guard closed: the state file decides the reason (a stale file was removed before the launch).
        state.write_text('stale')
        r = self.run_launch('start', now=1700000000)
        self.assertFalse(state.exists())
        state.write_text('format=ps5pcgl-session-state/1\nsession=-\nstate=ended\nreason=memory_resident\nwarning=memory_resident\n'
                         'end=close-timeout\nmodel=ps5\nresident_peak_mib=1801\ndirect_free_min_mib=300\nflexible_free_min_mib=-\n'
                         'warnings=1\nsuspensions=0\nlongest_frame_gap_s=2\nframes=5000\nuptime_s=900\n')
        self.logs(CRASH_LOG)
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700000500)
        self.assertEqual((back['finish'], back['reason_stage'], back['guard_stage'], back['guard_failed']), (0, 13, 11, -1))
        self.assertEqual(back['console_model'], 1)  # SESSION_STATE_MODEL_PS5
        self.assertEqual(self.h('last')['last']['code'], 13)
        r = self.run_launch('start', now=1700001000)
        state.write_text('format=ps5pcgl-session-state/1\nsession=-\nstate=ended\nreason=no_frame\nwarning=none\nend=close-timeout\n'
                         'model=pro\nresident_peak_mib=-\ndirect_free_min_mib=-\nflexible_free_min_mib=-\nwarnings=0\nsuspensions=1\n'
                         'longest_frame_gap_s=181\nframes=10\nuptime_s=400\n')
        self.logs(CRASH_LOG)
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700001500)
        last = self.h('last')['last']
        self.assertEqual((back['reason_stage'], back['guard_stage'], last['code'], last['seconds']), (14, 4, 14, 181))
        self.assertEqual(back['console_model'], 2)  # SESSION_STATE_MODEL_PRO
        # A title that ended without a word (state still "running"): the log decides; a damaged file: failure code only.
        r = self.run_launch('start', now=1700002000)
        state.write_text('format=ps5pcgl-session-state/1\nsession=-\nstate=running\nreason=none\nwarning=none\nend=-\nmodel=ps5\n'
                         'resident_peak_mib=10\ndirect_free_min_mib=10\nflexible_free_min_mib=10\nwarnings=0\nsuspensions=0\n'
                         'longest_frame_gap_s=0\nframes=0\nuptime_s=1\n')
        self.logs(CRASH_LOG)
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700002500)
        self.assertEqual((back['guard_stage'],), (100,)); self.assertNotIn(back['reason_stage'], (13, 14))

    def test_runtime_19_keys_need_their_capabilities_and_existing_prefixes_stay_thick(self):
        """Runtime .18 (none of the .19 capabilities): no [guard]/[overlay]/[audio]/[prefix], players or refresh, PlayStation
        falls back to the Xbox pad; an existing thick prefix is never made thin when the runtime gets base_layers."""
        self.runtime(caps=('return', 'exit', 'vkd3d'), version='0.2.0-ps5steam.18')
        self.install()
        self.assertEqual(self.h('override', players=2, audio=2, refresh=1, input=4)['rc'], 0)
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['input_fallback']), (0, 1), r)
        text = self.profile_text()
        for word in ('[guard]', '[overlay]', '[audio]', '[prefix]', 'players', 'refresh', 'playstation'):
            self.assertNotIn(word, text)
        self.assertIn('mode = xinput\n', text)
        self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile', self.work / 'prospero/input')['status'], PW_OK)
        prefix = self.work / 'prospero/prefixes/steam-220'
        self.assertTrue((prefix / 'drive_c/windows/system32/kernel32.dll').is_file())
        shutil.rmtree(self.work / 'homebrew/PPSA99995')
        v = self.thin_runtime()
        r = self.run_launch()
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((prefix / 'drive_c/.ps5steam-template').read_text(), f'{v}\n')   # refreshed, still thick
        self.assertNotIn(f'base = {self.work}/prospero/base', self.profile_text())
        self.assertEqual(r['base_mask'], 0)

    def test_reset_windows_keeps_saves_and_installed_programs(self):
        """Night 2026-11-15 P3 (docs/WINDOWS_RESET.md): "Reset Windows" renames the prefix, the next launch builds a new one
        from the template and carries users/*/{AppData,Documents,Saved Games} and Program Files* over; the rest goes."""
        self.runtime()
        self.install()
        prefix = self.work / 'prospero/prefixes/steam-220'
        self.assertEqual(self.h('windows_reset')['rc'], 1)   # no prefix yet: nothing to reset
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        save = prefix / 'drive_c/users/prospero/Saved Games/Game/slot0'
        save.parent.mkdir(parents=True)
        save.write_text('slot')
        (prefix / 'drive_c/users/prospero/Documents/x.txt').write_text('mine')
        physx = prefix / 'drive_c/Program Files (x86)/NVIDIA Corporation/PhysX/PhysXCore.dll'
        physx.parent.mkdir(parents=True)
        physx.write_bytes(b'P')
        junk = prefix / 'drive_c/windows/system32/broken.dll'
        junk.write_bytes(b'J')
        (prefix / 'system.reg').write_text('damaged\n')
        r = self.h('windows_reset')
        self.assertEqual((r['rc'], r['reset_stage']), (0, 1))
        self.assertFalse(prefix.exists())
        self.assertTrue((self.work / 'prospero/prefixes/steam-220.reset-old').is_dir())
        self.assertEqual(self.h('windows_reset')['rc'], 1)   # already waiting for the next launch
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['reset_stage']), (0, 2))
        self.assertEqual(save.read_text(), 'slot')
        self.assertEqual((prefix / 'drive_c/users/prospero/Documents/x.txt').read_text(), 'mine')
        self.assertEqual(physx.read_bytes(), b'P')
        self.assertEqual((prefix / 'drive_c/Program Files (x86)/Steam/readme.txt').read_bytes(), b'r')
        self.assertFalse(junk.exists())
        self.assertTrue((prefix / 'system.reg').read_text().startswith('REGEDIT4'))
        self.assertFalse((self.work / 'prospero/prefixes/steam-220.reset-old').exists())
        self.assertEqual((prefix / 'drive_c/.ps5steam-template').read_text().strip(), VERSION)
        # a waiting reset of a game whose data is purged goes with it
        self.assertEqual(self.h('windows_reset')['rc'], 0)
        self.assertEqual(self.h('purge')['rc'], 0)
        self.assertFalse((self.work / 'prospero/prefixes/steam-220.reset-old').exists())

    def test_return_parsing_finishes_the_session_and_updates_the_profile(self):
        self.runtime()
        self.install()
        r = self.run_launch('start', now=1700000000)
        session = r['start']['session']
        self.logs(CLEAN_LOG)
        back = self.h('recover', 'from=prospero-win', f'session={session}', 'exit=0', now=1700000500)
        self.assertEqual((back['rc'], back['finish'], back['appid'], back['outcome'], back['state']), (0, 0, APPID, 1, 3))
        self.assertEqual((back['profile']['compat'], back['profile']['last_played'], back['profile']['note']), (COMPAT_WORKS, 1700000000, ''))
        self.assertEqual(self.h('recover', now=1700000600)['rc'], 1)             # nothing pending any more
        # A new detection keeps the session result.
        self.assertEqual(self.run_launch()['profile']['compat'], COMPAT_WORKS)
        # A crash marks problems; without return arguments the newest pending entry is used (unpatched runtime / tile).
        r = self.run_launch('start', now=1700000000)
        self.logs(CRASH_LOG, index=1)
        back = self.h('recover', now=1700000700)
        self.assertEqual((back['rc'], back['outcome'], back['profile']['compat']), (0, 2, COMPAT_ISSUES))
        self.assertIn('błędem', back['profile']['note'])
        # A user override of the compatibility is never changed by a session.
        self.assertEqual(self.h('override', compat=COMPAT_WORKS)['rc'], 0)
        r = self.run_launch('start', now=1700000000)
        self.logs(CRASH_LOG, index=2)
        back = self.h('recover', now=1700000800)
        self.assertEqual((back['outcome'], back['profile']['compat']), (2, COMPAT_WORKS))

    def test_launcher_handoff_makes_the_handed_program_the_start_file(self):
        """Runtime .15 (Wine 1069-1072 from PC5): the profile names the hand-off file and the game folder; a launcher's
        hand-off ("<Windows path>\\n<command line>\\n<working folder>\\n") becomes the start file, its arguments and folder
        when the session finishes, and the file goes. A program outside the game folder is refused."""
        # Env values end at 95 bytes: a short work folder, as the console's /data paths are.
        shutil.rmtree(self.work, ignore_errors=True)
        self.work = Path(tempfile.mkdtemp(prefix='gl', dir='/tmp'))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0']:
            (self.work / d).mkdir()
        self.private = self.work / 'data/ps5steam'
        self.game = self.private / 'games' / f'steam-{APPID}'
        self.runtime()
        self.install()
        shutil.copyfile(self.game / 'bin/Game.exe', self.game / 'bin/Real.exe')
        r = self.run_launch('start', now=1700000000); self.assertEqual(r['start']['rc'], 0, r)
        prefix = self.work / 'prospero/prefixes/steam-220'
        text = self.profile_text()
        self.assertIn(f'env = PW_HANDOFF={prefix}/.ps5steam-handoff\n', text)
        self.assertIn(f'env = PW_HANDOFF_DIR={self.game}\n', text)
        self.assertEqual((prefix / '.ps5steam-handoff-dir').read_text(), str(self.game))
        dos = lambda p: 'Z:' + str(p).replace('/', '\\')
        (prefix / '.ps5steam-handoff').write_text(f'{dos(self.game / "bin/Real.exe")}\n"{dos(self.game / "bin/Game.exe")}" -dx11 -skip\n{dos(self.game / "bin")}\n')
        self.logs(CLEAN_LOG)
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700000500)
        p = back['profile']
        self.assertEqual((back['rc'], p['executable'], p['arguments'], p['working_dir'], p['overrides'] & 7), (0, 'bin/Real.exe', '-dx11 -skip', 'bin', 7))
        self.assertEqual((back['outcome'], back['changes']), (1, CHANGE_EXECUTABLE | CHANGE_ARGUMENTS))
        self.assertFalse((prefix / '.ps5steam-handoff').exists())
        marker = prefix / '.ps5steam-handoff-epic'
        self.assertEqual(marker.read_text(), 'bin/Real.exe\n0\n')
        # Outside the game folder: refused, the start file stays.
        r = self.run_launch('start', now=1700000000); self.assertEqual(r['start']['rc'], 0, r)
        (prefix / '.ps5steam-handoff').write_text('Z:\\data\\other\\Evil.exe\n"Evil.exe"\n\n')
        self.logs(CLEAN_LOG, index=1)
        back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', 'exit=0', now=1700000600)
        self.assertEqual((back['rc'], back['profile']['executable']), (0, 'bin/Real.exe'))
        self.assertEqual(back['changes'], 0)
        self.assertFalse((prefix / '.ps5steam-handoff').exists())
        for index, name in enumerate(('breakpad_server.exe', 'EasyAntiCheat_Setup.exe'), start=2):
            with self.subTest(name=name):
                shutil.copyfile(self.game / 'bin/Game.exe', self.game / 'bin' / name)
                start = self.run_launch('start', now=1700000000)
                self.assertEqual(start['start']['rc'], 0, start)
                handed = dos(self.game / 'bin' / name)
                (prefix / '.ps5steam-handoff').write_text(f'{handed}\n"{handed}" --helper\n\n')
                self.logs(CLEAN_LOG + rec(5, f'WINE wine-ps5: hand-off to {handed}: this program ends and the title starts it'),
                          index=index)
                back = self.h('recover', 'from=prospero-win', f'session={start["start"]["session"]}', 'exit=0', now=1700000700)
                self.assertEqual((back['rc'], back['launcher_exit'], back['handoff_stage'], back['changes']), (0, 1, 2, 0), back)
                p = back['profile']
                self.assertEqual((p['executable'], p['arguments'], p['working_dir'], p['overrides'] & 7),
                                 ('bin/Real.exe', '-dx11 -skip', 'bin', 7))
                self.assertEqual(marker.read_text(), 'bin/Real.exe\n0\n')
                self.assertFalse((prefix / '.ps5steam-handoff').exists())

    def test_legacy_handoff_repair_requires_attribution_and_keeps_editor_choices(self):
        self.runtime()
        names = ('breakpad_server.exe', 'Crash_Reporter.exe', 'Crash-Reporter.exe', 'CrashReporter.exe', 'setup.exe')
        self.install(extra=[(f'bin/{name}', self.exes[('none', APPID)]) for name in names])
        first = self.run_launch()
        self.assertEqual(first['prepare']['rc'], 0, first)
        detected_dir = first['profile']['working_dir']
        marker = self.work / 'prospero/prefixes/steam-220/.ps5steam-handoff-epic'
        cases = [
            ('breakpad_server.exe', 'matching', True, False, 0),
            ('breakpad_server.exe', 'matching', False, False, 0),
            ('breakpad_server.exe', 'different', True, False, None),
            ('breakpad_server.exe', 'invalid', True, False, None),
            ('breakpad_server.exe', 'missing', False, False, None),
            ('breakpad_server.exe', 'missing', True, False, 0),
            ('Crash_Reporter.exe', 'missing', True, False, 0),
            ('Crash-Reporter.exe', 'missing', True, False, 0),
            ('CrashReporter.exe', 'missing', True, False, 0),
            ('setup.exe', 'missing', True, False, None),
            ('setup.exe', 'matching', True, False, 0),
            ('breakpad_server.exe', 'matching', True, True, None),
            ('breakpad_server.exe', 'missing', True, True, None),
        ]
        for name, record, all_flags, editor, expected in cases:
            with self.subTest(name=name, record=record, all_flags=all_flags, editor=editor):
                path = f'bin/{name}'
                self.assertEqual(self.h('edit', exe_auto=1, args_auto=1, dir_auto=1)['rc'], 0)
                if record == 'missing':
                    marker.unlink(missing_ok=True)
                else:
                    marker.write_text({'matching': f'{path}\n0\n', 'different': 'bin/Other.exe\n0\n',
                                       'invalid': f'{path}\n0junk\n'}[record])
                fields = dict(rumble=22)
                if editor:
                    fields.update(exe_pick=path, args_text='--report', dir_pick='data')
                else:
                    fields.update(exe_override=path)
                    if all_flags:
                        fields.update(arguments='--report', working_dir='data')
                saved = self.h('edit' if editor else 'override', **fields)
                self.assertEqual(saved['rc'], 0, saved)
                result = self.run_launch()
                self.assertEqual(result['prepare']['rc'], 0, result)
                profile = result['profile']
                if expected is None:
                    self.assertEqual((result['handoff_stage'], profile['executable'], profile['overrides'] & 7),
                                     (-1, path, 7 if all_flags else 1))
                else:
                    self.assertEqual((result['handoff_stage'], profile['executable'], profile['overrides'] & 7),
                                     (3, 'bin/Game.exe', expected))
                    self.assertEqual((profile['arguments'], profile['working_dir']),
                                     ('-windowed', detected_dir))
                    self.assertNotIn(name, self.profile_text())
                    again = self.run_launch()
                    self.assertEqual((again['prepare']['rc'], again['handoff_stage'], again['profile']['executable']),
                                     (0, -1, 'bin/Game.exe'))
                self.assertEqual(profile['rumble'], 22)

    def test_failed_handoff_repair_save_still_starts_detected_steam_and_epic_executables(self):
        self.runtime()
        self.install(extra=[('bin/breakpad_server.exe', self.exes[('none', APPID)])])
        epic_game = self.epic_game()
        shutil.copyfile(epic_game / 'Bin/Game.exe', epic_game / 'Bin/breakpad_server.exe')
        for stem, folder, launch in (('steam-220', 'bin', self.run_launch), ('epic-7', 'Bin', self.epic_launch)):
            with self.subTest(stem=stem):
                start = launch('prepare')
                self.assertEqual(start['prepare']['rc'], 0, start)
                exe = f'{folder}/breakpad_server.exe'
                opts = dict(exe_override=exe, arguments='--report', working_dir=folder)
                if stem == 'epic-7':
                    poisoned = launch('override', **opts)
                else:
                    poisoned = self.h('override', **opts)
                self.assertEqual(poisoned['rc'], 0, poisoned)
                marker = self.work / f'prospero/prefixes/{stem}/.ps5steam-handoff-epic'
                marker.write_text(f'{exe}\n0\n')
                (self.private / f'profiles/{stem}.bin.tmp').mkdir()
                result = launch('start')
                self.assertEqual((result['prepare']['rc'], result['start']['rc'], result['handoff_failed']), (0, 0, 4), result)
                self.assertEqual(result['profile']['executable'], exe)
                profile = (self.work / f'prospero/profiles/{stem}.profile').read_text()
                self.assertIn(f'\\{folder}\\Game.exe\n', profile)
                self.assertNotIn('breakpad_server.exe', profile)
                self.assertNotIn('--report', profile)

    def test_tile_origin_launch_exits_to_home(self):
        self.runtime()
        self.install()
        r = self.run_launch('start', origin=1)
        self.assertEqual(r['start']['rc'], 0)
        self.assertIn('exit=1', r['argv'])
        self.assertNotIn('return=', r['argv'])

    # ---- download manager release hook and tiles -------------------------------------------
    def test_release_hook_restores_dlls_and_removes_the_copy_tile_and_profile(self):
        self.runtime()
        self.install(stub='3.1')
        lst = self.work / 'prospero/profiles/profiles.lst'
        self.assertEqual(self.run_launch('start')['start']['rc'], 0)
        tile = self.h('tile', name='Gra Testowa', template=ROOT / 'third_party/ps5-forwarder-format/template')
        self.assertEqual((tile['rc'], tile['title']), (1, 'PPSA99200'))
        self.assertIn('steam-220.profile', lst.read_text())
        # Verify / update: original DLL back, layer files and the SteamStub-free copy gone, profile updated.
        r = self.h('release', 3, game=self.game)
        self.assertEqual(r['rc'], 0)
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.orig64)
        self.assertFalse((self.game / 'bin/steam_api64.dll.orig').exists())
        self.assertFalse((self.game / 'bin/Game.ps5steam.exe').exists())
        self.assertEqual((r['profile']['unwrapped'], r['profile']['drm']), ('', DRM_STEAMSTUB))
        self.assertTrue((self.work / 'homebrew/PPSA99200').is_dir())                # a repair keeps the tile
        # Uninstall: tile, prospero-win profile and its list line removed; foreign lines and the prefix (saves) kept.
        lst.write_text('pinball.profile\n' + lst.read_text())
        r = self.h('release', 4, game=self.game)
        self.assertEqual(r['rc'], 0)
        self.assertFalse((self.work / 'homebrew/PPSA99200').exists())
        self.assertFalse((self.work / 'prospero/profiles/steam-220.profile').exists())
        self.assertEqual(self.contract('catalog', lst)['names'], ['pinball.profile'])
        self.assertTrue((self.work / 'prospero/prefixes/steam-220/drive_c').is_dir())
        # Missing folders and games without a profile are not an error.
        self.assertEqual(self.h('release', 4, game=self.work / 'nothing', appid=777)['rc'], 0)

    def test_wave4_editor_save_merges_into_the_profile_the_release_hook_changed(self):
        # The editor's snapshot predates the release hook; saving it must not bring the deleted SteamStub copy back.
        self.runtime()
        self.install(stub='3.1')
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertTrue(self.h('profile')['profile']['unwrapped'])
        r = self.h('edit', game=self.game)
        self.assertEqual(r['rc'], 0)
        p = r['profile']
        self.assertEqual((p['unwrapped'], p['drm'], p['preset']), ('', DRM_STEAMSTUB, 2))
        self.assertTrue(p['overrides'] & 16)
        self.assertEqual(self.h('edit', game=self.game, release=0, preset=1)['profile']['preset'], 1)

    def test_wave4_damaged_profile_is_reset_to_defaults(self):
        self.runtime()
        self.install()
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertEqual(self.h('corrupt')['rc'], 0)
        self.assert_failed(self.run_launch(), E['PROFILE'], STAGE['EXECUTABLE'], 'Profil gry')
        r = self.h('reset')
        self.assertEqual((r['rc'], r['profile']['rc']), (0, 1))
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        self.assertEqual(self.h('reset')['rc'], 0)   # absent: nothing to remove

    def test_forget_hook_removes_per_account_files_after_logout(self):
        self.runtime()
        self.install(stub='3.1')
        self.assertEqual(self.run_launch()['prepare']['rc'], 0)
        settings = self.game / 'bin/steam_settings'
        self.assertTrue((settings / 'configs.user.ini').is_file())
        r = self.h('forget', game=self.game)
        self.assertEqual(r['rc'], 0)
        self.assertFalse((settings / 'configs.user.ini').exists())             # SteamID of the old account gone
        self.assertFalse((self.game / 'bin/Game.ps5steam.exe').exists())       # licence-bound copy gone
        self.assertEqual((self.game / 'bin/steam_api64.dll').read_bytes(), self.emu64)   # the next launch rewrites the rest
        self.assertEqual((r['profile']['unwrapped'], r['profile']['drm']), ('', DRM_STEAMSTUB))
        r = self.run_launch()
        self.assertEqual((r['prepare']['rc'], r['prepare']['unwrapped']), (0, 1))
        self.assertTrue((settings / 'configs.user.ini').is_file())

    def test_home_tile_is_created_replaced_and_needs_data(self):
        template = ROOT / 'third_party/ps5-forwarder-format/template'
        r = self.h('tile', name='Wiedźmin 3', template=template)
        self.assertEqual((r['rc'], r['title'], r['replaced']), (1, 'PPSA99200', 0))   # SMP unreachable: registration pending
        folder = self.work / 'homebrew/PPSA99200'
        fwd = json.loads((folder / 'forwarder.json').read_text())
        self.assertEqual((fwd['target'], fwd['args']), ('PPSA99587', ['--launch', 'steam:220', '--exit-after-game']))
        self.assertEqual(json.loads((folder / 'ps5steam-tile.json').read_text())['appid'], APPID)
        self.assertEqual(json.loads((folder / 'sce_sys/param.json').read_text())['titleId'], 'PPSA99200')
        self.assertEqual((folder / 'sce_sys/icon0.png').read_bytes()[:8], b'\x89PNG\r\n\x1a\n')
        r = self.h('tile', name='Wiedźmin 3', template=template, cover=0)
        self.assertEqual((r['rc'], r['title'], r['replaced']), (1, 'PPSA99200', 1))
        r = self.h('tile', appid=330, template=template)
        self.assertEqual((r['rc'], r['title']), (1, 'PPSA99201'))
        r = self.h('tile', nodata=1, template=template)
        self.assertEqual((r['rc'], r['errno']), (-1, 13))                          # EACCES: no /data grant
        r = self.h('tile', template=self.work / 'missing')
        self.assertEqual(r['rc'], -1)

    # ---- Epic games (docs/EPIC_LAUNCH.md) -------------------------------------------------------
    def epic_game(self, **opts):
        game = self.private / 'games' / 'epic-7'
        (game / 'Bin').mkdir(parents=True, exist_ok=True)
        (game / 'Bin/Game.exe').write_bytes(make_test_pe.make_game(arch=64, imports=('kernel32.dll', 'd3d11.dll'), tls=True).build())
        (game / 'Content').mkdir(exist_ok=True)
        (game / 'Content/data.pak').write_bytes(b'D' * 100)
        self.assertEqual(self.h('epicrecord', game, 'Bin/Game.exe', 'Content/data.pak', appid=EPIC_ID, **opts)['rc'], 0)
        return game

    def epic_launch(self, cmd='start', **opts):
        base = dict(appid=EPIC_ID, game=self.private / 'games' / 'epic-7', name='Gra Epic', epic=1, exchange=EXCHANGE)
        base.update(opts)
        return self.h(cmd, **base)

    def epic_profile(self):
        return self.work / 'prospero/profiles/epic-7.profile'

    @staticmethod
    def playtime_queue(path):
        """EPIC_PLAYTIME_QUEUE_FILE: (id, state 1 open / 2 closed, appName, account, session, start, end) per entry."""
        data = path.read_bytes()
        assert data[:4] == b'EPQ1' and zlib.crc32(data[:-4]) == struct.unpack('<I', data[-4:])[0]
        count, out = struct.unpack('<I', data[44:48])[0], []
        for i in range(count):
            r = data[48 + i * 162:48 + (i + 1) * 162]
            text = lambda a, b: r[a:b].split(b'\0')[0].decode()
            out.append((struct.unpack('<I', r[:4])[0], r[4], text(6, 70), text(70, 102), text(102, 138), *struct.unpack('<QQ', r[138:154])))
        return out

    def epic_args(self):
        return next(l for l in self.epic_profile().read_text().splitlines() if l.startswith('arguments = '))[12:]

    def test_steam_presence_payload_starts_only_for_signed_in_steam_games_and_never_blocks(self):
        """docs/PLAYTIME.md section 2: the presence hook runs right before the runtime start of a Steam game with a session."""
        self.runtime()
        self.install()
        r = self.run_launch('start', presence=1)
        self.assertEqual((r['start']['rc'], r['launches'], r['presence_calls'], r['presence']), (0, 1, 1, '220'), r)
        r = self.run_launch('start', presence=2)                      # the payload did not start: the game still does
        self.assertEqual((r['start']['rc'], r['launches'], r['presence_calls']), (0, 1, 1), r)
        r = self.run_launch('start', presence=1, lnc=0x80020003)      # refused launch: the request is dropped again
        self.assertEqual((r['start']['rc'], r['presence']), (-1, '220,0'), r)
        r = self.run_launch('start', presence=1)
        self.assertEqual(r['presence_calls'], 1)
        r = self.run_launch('start', presence=3)                      # console glue on the host: no embedded payload
        self.assertEqual((r['start']['rc'], r['launches']), (0, 1), r)
        self.assertFalse(list(self.work.rglob('presence.req')))       # nothing left for a payload that never came
        self.assertFalse(list(self.work.rglob('presence.stop')))

    def test_steam_presence_is_not_started_without_a_steam_session_or_for_epic(self):
        self.runtime()
        self.install()
        r = self.run_launch('start', presence=1, steamid_start=0)
        self.assertEqual((r['prepare']['rc'], r['start']['rc'], r['presence_calls']), (0, 0, 0), r)
        self.epic_game(command='-nosplash', extra='-dx11')
        r = self.epic_launch('start', now=1700000000, presence=1)
        self.assertEqual((r['start']['rc'], r['launches'], r['presence_calls']), (0, 1, 0), r)

    # ---- GOG games (docs/GOG_LAUNCH.md) ---------------------------------------------------------
    def test_invisible_war_gog_first_start_and_map_handoffs(self):
        # Keep PW_HANDOFF and PW_HANDOFF_DIR under the runtime's 95-byte limit.
        shutil.rmtree(self.work, ignore_errors=True)
        self.work = Path(tempfile.mkdtemp(prefix='gl', dir='/tmp'))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0']:
            (self.work / d).mkdir()
        self.private = self.work / 'data/ps5steam'
        self.runtime()
        appid = (2 << 28) | 5
        game = self.private / 'games/gog-5'
        (game / 'System').mkdir(parents=True)
        main, ion = 'System/DX2Main.exe', 'System/Ion Launcher.exe'
        for exe in (main, ion):
            (game / exe).write_bytes(self.exes[('none', APPID)])
        def record(product):
            self.assertEqual(self.h('gogrecord', game, main, ion, appid=appid, product=product,
                                    gog_exe=main, gog_args='-NoIMeanItReally')['rc'], 0)
        record(1207659068)
        prefix = self.work / 'prospero/prefixes/gog-5'
        profile = self.work / 'prospero/profiles/gog-5.profile'
        logs = self.work / 'prospero/logs'
        logs.mkdir(exist_ok=True)
        dos = lambda p: 'Z:' + str(p).replace('/', '\\')
        args = '-NoIMeanItReally'
        for i, (exe, words) in enumerate([(ion, r'DX2MAIN.exe \\.\DISPLAY1 "dummy" Map.gmp?-LoadTravel'),
                                          (main, 'Map.gmp?-LoadTravel'),
                                          (main, 'dummy Map.gmp?-LoadTravel'),
                                          (main, 'Map.gmp?-LoadTravel dummy')]):
            r = self.h('start', appid=appid, game=game, now=1700000000 + 60 * i)
            self.assertEqual(r['start']['rc'], 0, r)
            self.assertIn('arguments = ' + args + '\n', profile.read_text())
            path = dos(game / exe)
            (prefix / '.ps5steam-handoff').write_text(f'{path}\n"{path}" {words}\n{dos(game / "System")}\n')
            (logs / f'session-{i}.log').write_text(report_line('gog-5', 1700000010 + 60 * i) + EARLY_EXIT_LOG)
            (logs / 'next.txt').write_text(str(i + 1))
            back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', appid=appid,
                          game=game, now=1700000050 + 60 * i)
            self.assertEqual(back['profile']['arguments'], words, back)
            args = words if exe == ion else 'Map.gmp?-LoadTravel dummy'
        for product, expected in [(1207659068, args), (12345, '-NoIMeanItReally ' + args)]:
            if product != 1207659068:
                record(product)
            r = self.h('prepare', appid=appid, game=game)
            self.assertEqual(r['prepare']['rc'], 0, r)
            self.assertIn('arguments = ' + expected + '\n', profile.read_text())

    def test_gog_early_exit_applies_only_saved_handoff_changes(self):
        # Keep PW_HANDOFF and PW_HANDOFF_DIR under the runtime's 95-byte limit.
        shutil.rmtree(self.work, ignore_errors=True)
        self.work = Path(tempfile.mkdtemp(prefix='gl', dir='/tmp'))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0']:
            (self.work / d).mkdir()
        self.private = self.work / 'data/ps5steam'
        self.runtime()
        appid = (2 << 28) | 5
        game = self.private / 'games/gog-5'
        (game / 'Bin').mkdir(parents=True)
        (game / 'Data').mkdir()
        (game / 'Bin/Launcher.exe').write_bytes(self.exes[('none', APPID)])
        (game / 'Bin/Real.exe').write_bytes(self.exes[('none', APPID)])
        self.assertEqual(self.h('gogrecord', game, 'Bin/Launcher.exe', 'Bin/Real.exe', appid=appid,
                                gog_exe='Bin/Launcher.exe')['rc'], 0)
        prefix = self.work / 'prospero/prefixes/gog-5'
        profile = self.work / 'prospero/profiles/gog-5.profile'
        logs = self.work / 'prospero/logs'
        logs.mkdir()
        dos = lambda p: 'Z:' + str(p).replace('/', '\\')

        def finish(index, exe='Bin/Real.exe', args=' -game', workdir='Data', damage=False):
            r = self.h('start', appid=appid, game=game, now=1700000000 + 60 * index)
            self.assertEqual(r['start']['rc'], 0, r)
            handoff = prefix / '.ps5steam-handoff'
            if exe:
                handoff.write_text(f'{dos(game / exe)}\n"{dos(game / exe)}"{args}\n{dos(game / workdir)}\n')
            (logs / f'session-{index}.log').write_text(report_line('gog-5', 1700000010 + 60 * index) + EARLY_EXIT_LOG +
                                                     rec(3, 'PW_WINE64 overlay summary opens=1 modes=1') +
                                                     rec(4, 'PW_WINE64 url summary taken=1 refused=0'))
            (logs / 'next.txt').write_text(str(index + 1))
            if damage:
                (self.private / 'profiles/gog-5.bin').write_bytes(b'damaged')
            back = self.h('recover', 'from=prospero-win', f'session={r["start"]["session"]}', appid=appid, game=game,
                          now=1700000050 + 60 * index)
            self.assertEqual((back['rc'], back['outcome']), (0, 3), back)
            self.assertFalse(handoff.exists())
            return back

        back = finish(0)
        self.assertEqual(back['changes'], CHANGE_EXECUTABLE | CHANGE_ARGUMENTS | CHANGE_WORKDIR)
        self.assertEqual((back['profile']['executable'], back['profile']['arguments'], back['profile']['working_dir']),
                         ('Bin/Real.exe', '-game', 'Data'))
        self.assertEqual((prefix / '.ps5steam-handoff-epic').read_text(), 'Bin/Real.exe\n0\n')
        self.assertEqual(finish(1, exe=None)['changes'], 0)
        self.assertEqual(self.contract('profile', profile, self.work / 'prospero/input')['executable'], dos(game / 'Bin/Real.exe'))
        self.assertEqual(finish(2)['changes'], 0)
        self.assertEqual(finish(3, args=' -updated')['changes'], CHANGE_ARGUMENTS)
        self.assertEqual(finish(4, exe='Bin/../Bin/Real.exe')['changes'], 0)
        back = finish(5, args=' -something', damage=True)
        self.assertEqual((back['finish'], back['changes']), (-1, 0))

    def test_gog_launch_task_working_dir_arguments_registry_and_no_account(self):
        """GOG games start without any account (DRM-free): exe, workingDir and arguments of the primary FileTask
        (gog-game.bin), the profile's arguments after them, the GOG keys merged into the prefix for scriptInterpreter games,
        the Galaxy SDK note, and the 512-byte / 31-word limits."""
        self.runtime()
        gog_id = (2 << 28) | 5
        game = self.private / 'games' / 'gog-5'
        (game / 'DOSBOX').mkdir(parents=True, exist_ok=True)
        (game / 'DOSBOX/DOSBox.exe').write_bytes(make_test_pe.make_game(arch=32, imports=('kernel32.dll', 'Galaxy.dll'), tls=True).build())
        (game / 'data').mkdir(exist_ok=True)
        (game / 'data/game.cfg').write_bytes(b'C' * 10)
        self.assertEqual(self.h('gogrecord', game, 'DOSBOX/DOSBox.exe', 'data/game.cfg', appid=gog_id, gog_exe='DOSBOX/DOSBox.exe',
                                gog_workdir='data', gog_args='-conf "..\\dosbox game.conf" -noconsole', gog_flags=7)['rc'], 0)
        r = self.h('start', appid=gog_id, game=game, name='Gra GOG', now=1700000000)
        p, st = r['prepare'], r['start']
        self.assertEqual((p['rc'], st['rc'], r['launches'], p['gog_galaxy']), (0, 0, 1, 1), r)
        prof = self.work / 'prospero/profiles/gog-5.profile'
        c = self.contract('profile', prof, self.work / 'prospero/input')
        self.assertEqual((c['status'], c['id']), (PW_OK, 'gog-5'))
        self.assertEqual(c['executable'], 'Z:' + str(game / 'DOSBOX/DOSBox.exe').replace('/', '\\'))
        self.assertEqual(c['working_directory'], 'Z:' + str(game / 'data').replace('/', '\\'))
        self.assertTrue(c['arguments'].startswith('-conf "..\\dosbox game.conf" -noconsole'), c['arguments'])   # '\' kept for Wine
        hive_file = next(self.work.rglob('prefixes/gog-5/system.reg'))   # the fake template's hive is not Wine's: a real one now
        hive_file.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        self.assertEqual(self.h('prepare', appid=gog_id, game=game)['prepare']['rc'], 0)
        hive = hive_file.read_text()
        self.assertTrue((hive_file.parent / '.ps5steam-reg-gog5').is_file())
        self.assertIn('[Software\\\\GOG.com\\\\Games\\\\1207658930]', hive)
        self.assertIn('[Software\\\\Wow6432Node\\\\GOG.com\\\\Games\\\\1207658930]', hive)
        self.assertIn('"lang_code"="pl-PL"', hive)
        self.assertIn('"exe"="Z:', hive)
        # O9 (research/PEERS_2026-12-12.md): key timestamps come from the install record, not the clock - a later launch writes
        # the same fragment, so the merge is skipped (the hive stays as it was).
        fragment = (game / '.ps5steam/gog-registry.reg').read_bytes(); time.sleep(1.1)
        self.assertEqual(self.h('prepare', appid=gog_id, game=game)['prepare']['rc'], 0)
        self.assertEqual((game / '.ps5steam/gog-registry.reg').read_bytes(), fragment)
        self.assertEqual(hive_file.read_text(), hive)
        # Player arguments come after the task's; too many words fail before the runtime.
        self.assertEqual(self.h('override', appid=gog_id, arguments=' '.join('w%d' % i for i in range(40)))['rc'], 0)
        r = self.h('prepare', appid=gog_id, game=game)
        self.assertEqual((r['prepare']['rc'], r['prepare']['error']), (-1, E['PROFILE']), r)
        self.assertIn('za długie', r['prepare']['reason'])
        # No gog-game.bin: "Sprawdź pliki".
        (game / '.ps5steam/gog-game.bin').unlink()
        r = self.h('prepare', appid=gog_id, game=game)
        self.assertEqual((r['prepare']['rc'], r['prepare']['error']), (-1, E['NOT_INSTALLED']), r)
        self.assertIn('GOG', r['prepare']['reason'])

    def test_gog_registry_merge_skipped_when_only_the_clock_changes(self):
        """O9 (research/PEERS_2026-12-12.md): the GOG keys' time stamp is the install record's last change, never the clock -
        the first launch merges (855 = 8), a later launch at another time writes the same fragment and skips (9, hive kept);
        a real change (language, launch exe, an update of the install) merges again; diagnostics only constant codes."""
        self.runtime()
        gog_id = (2 << 28) | 5
        game = self.private / 'games' / 'gog-5'
        (game / 'bin').mkdir(parents=True, exist_ok=True)
        for exe in ('Game.exe', 'Other.exe'):
            (game / 'bin' / exe).write_bytes(make_test_pe.make_game(arch=64, imports=('kernel32.dll',), tls=True).build())
        rec = lambda **o: self.assertEqual(self.h('gogrecord', game, 'bin/Game.exe', 'bin/Other.exe', appid=gog_id, gog_flags=3,
                                                  **{'gog_exe': 'bin/Game.exe', 'gog_updated': 1700000123, **o})['rc'], 0)
        rec()
        self.assertEqual(self.h('prepare', appid=gog_id, game=game, now=1700000000)['prepare']['rc'], 0)
        hive_file = next(self.work.rglob('prefixes/gog-5/system.reg'))
        hive_file.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        (hive_file.parent / '.ps5steam-reg-gog5').unlink(missing_ok=True)   # the fake template's hive: merge into a real one

        def launch(now):
            r = self.h('prepare', appid=gog_id, game=game, now=now)
            self.assertEqual((r['prepare']['rc'], r['registry_error']), (0, -1), r)
            self.assertTrue(all(isinstance(c, int) and 0 <= c < 16 for c in r['registry']), r)
            return r['registry'][-1], hive_file.read_text(), (game / '.ps5steam/gog-registry.reg').read_bytes()

        code, hive, frag = launch(1700000000)
        self.assertEqual(code, 8)   # first launch: merged
        self.assertIn('[Software\\\\GOG.com\\\\Games\\\\1207658930] 1700000123\n', hive)
        self.assertIn('"lang_code"="pl-PL"', hive)
        self.assertNotIn(b'1700000000', frag)   # the launch clock is nowhere in the fragment
        for now in (1700000000, 1800000000, 1900000000):   # same install, other times: skipped, hive and fragment unchanged
            code2, hive2, frag2 = launch(now)
            self.assertEqual((code2, hive2, frag2), (9, hive, frag))
        rec(gog_lang='de-DE')   # the player switched the game's language: merged again
        code, hive, frag = launch(1900000000)
        self.assertEqual(code, 8)
        self.assertIn('"lang_code"="de-DE"', hive)
        self.assertNotIn('"lang_code"="pl-PL"', hive)
        self.assertEqual(launch(1900000001)[0], 9)
        rec(gog_lang='de-DE', gog_exe='bin/Other.exe')   # another launch exe
        code, hive, _ = launch(1900000002)
        self.assertEqual(code, 8)
        self.assertIn('Other.exe', hive)
        rec(gog_lang='de-DE', gog_exe='bin/Other.exe', gog_updated=1700000999)   # the install was updated/verified: new stamp
        code, hive, _ = launch(1900000003)
        self.assertEqual(code, 8)
        self.assertIn('[Software\\\\GOG.com\\\\Games\\\\1207658930] 1700000999\n', hive)
        self.assertEqual(launch(2000000000)[0], 9)

    def test_gog_install_script_keys_folders_and_user_values(self):
        """1.2.8 (docs/GOG_LAUNCH.md "Skrypt instalacyjny"): the actions of goggame-<product>.script at every start, also for a
        game without the scriptInterpreter flag - HKLM keys in both views (Call of Juarez's WriteDir/DestinationDir), the
        folders of supportData (Gunslinger's out/save), HKCU values; a DLC's script after the base's."""
        self.runtime()
        gog_id = (2 << 28) | 5
        game = self.private / 'games' / 'gog-5'
        game.mkdir(parents=True, exist_ok=True)
        (game / 'CoJ.exe').write_bytes(make_test_pe.make_game(arch=32, imports=('kernel32.dll',), tls=True).build())
        self.assertEqual(self.h('gogrecord', game, 'CoJ.exe', appid=gog_id, gog_exe='CoJ.exe', gog_workdir='', gog_args='', gog_flags=2)['rc'], 0)
        act = lambda kind, **a: {'install': {'action': kind, 'arguments': a}, 'languages': ['*']}
        (game / 'goggame-1207658930.script').write_text(json.dumps({'actions': [
            act('setRegistry', root='HKEY_LOCAL_MACHINE', subkey='Software\\Techland\\CallOfJuarez', valueName='DestinationDir', valueData='{app}', valueType='string'),
            act('setRegistry', root='HKEY_LOCAL_MACHINE', subkey='Software\\Techland\\CallOfJuarez', valueName='WriteDir', valueData='Call of Juarez\\', valueType='string'),
            act('supportData', target='{localappdata}/Techland/COJGunslinger/out/save', type='folder'),
            act('setRegistry', root='HKEY_CURRENT_USER', subkey='Software\\Techland', valueName='Lang', valueData=1, valueType='dword'),
            act('Execute', executable='{app}/setup.exe')]}))
        r = self.h('prepare', appid=gog_id, game=game)
        self.assertEqual(r['prepare']['rc'], 0, r)
        prefix = next(self.work.rglob('prefixes/gog-5'))
        hive_file = prefix / 'system.reg'
        hive_file.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        r = self.h('prepare', appid=gog_id, game=game); self.assertEqual(r['prepare']['rc'], 0, r)
        hive = hive_file.read_text()
        app = ('Z:' + str(game).replace('/', '\\')).replace('\\', '\\\\')
        for view in ('Software\\\\Techland', 'Software\\\\Wow6432Node\\\\Techland'):
            self.assertIn(f'[{view}\\\\CallOfJuarez] 1700000000\n"DestinationDir"="{app}"\n"WriteDir"="Call of Juarez\\\\"\n', hive)
        self.assertNotIn('GOG.com', hive)   # no scriptInterpreter flag: the script's keys alone
        self.assertTrue((prefix / 'drive_c/users/prospero/AppData/Local/Techland/COJGunslinger/out/save').is_dir())
        self.assertRegex((prefix / 'user.reg').read_text(), r'\[Software\\\\Techland\][^\n]*\n"Lang"=dword:00000001\n')
        self.assertEqual(r['gog_script'], [3, -1], r)   # 2 HKLM + 1 HKCU values; the folder was made by the first start; Execute is not "skipped"

    def test_native_d3dx_from_a_sibling_games_cabinet(self):
        """1.2.8 (docs/D3DX_NATIVE.md): "Natywny D3DX" On takes the start file's folder's D3DX imports, the DLL out of a DirectX
        cabinet of a game folder beside it into the prefix's syswow64 and "d3dx9_29=n" into the profile; Off removes it."""
        import msi_fixture
        self.runtime()
        gog_id = (2 << 28) | 5
        game = self.private / 'games' / 'gog-5'
        game.mkdir(parents=True, exist_ok=True)
        (game / 'CoJ.exe').write_bytes(make_test_pe.make_game(arch=32, imports=('kernel32.dll', 'd3d9.dll'), tls=True).build())
        (game / 'ChromeEngine3.dll').write_bytes(make_test_pe.make_game(arch=32, imports=('kernel32.dll', 'd3dx9_29.dll'), dll=True).build())
        self.assertEqual(self.h('gogrecord', game, 'CoJ.exe', appid=gog_id, gog_exe='CoJ.exe', gog_workdir='', gog_args='', gog_flags=2)['rc'], 0)
        other = self.private / 'games' / 'gog-6' / 'DirectX'; other.mkdir(parents=True, exist_ok=True)
        native = make_test_pe.make_game(arch=32, imports=('kernel32.dll',), dll=True, seed=7).build()
        (other / 'Feb2006_d3dx9_29_x86.cab').write_bytes(msi_fixture.stored_cab({'d3dx9_29.dll': native}))
        r = self.h('prepare', appid=gog_id, game=game); self.assertEqual(r['prepare']['rc'], 0, r)   # Automatic, no table row: nothing
        prefix = next(self.work.rglob('prefixes/gog-5'))
        self.assertFalse((prefix / 'drive_c/windows/syswow64/d3dx9_29.dll').exists())
        self.assertEqual(self.h('override', appid=gog_id, d3dx=1)['rc'], 0)
        r = self.h('prepare', appid=gog_id, game=game); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertEqual((prefix / 'drive_c/windows/syswow64/d3dx9_29.dll').read_bytes(), native)
        self.assertIn('d3dx9_29=n', (self.work / 'prospero/profiles/gog-5.profile').read_text())
        self.assertEqual(self.h('override', appid=gog_id, d3dx=2)['rc'], 0)
        r = self.h('prepare', appid=gog_id, game=game); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertFalse((prefix / 'drive_c/windows/syswow64/d3dx9_29.dll').exists())
        self.assertNotIn('d3dx9_29', (self.work / 'prospero/profiles/gog-5.profile').read_text())

    def test_fixes_table_keyed_by_gog_product_and_epic_app_name(self):
        """PEERS C40 review: a GOG game finds its rows by the product id of gog-game.bin (a registry value in user.reg; its words
        follow the FileTask's on GOG's line, 1.2.8), an Epic game by its appName (its words reach Epic's line too);
        PW_GAME_FIXES=0 turns the GOG game's rows off."""
        self.runtime()
        gog_id = (2 << 28) | 5
        game = self.private / 'games' / 'gog-5'
        (game / 'DOSBOX').mkdir(parents=True, exist_ok=True)
        (game / 'DOSBOX/DOSBox.exe').write_bytes(make_test_pe.make_game(arch=32, imports=('kernel32.dll',), tls=True).build())
        (game / 'data').mkdir(exist_ok=True)
        (game / 'data/game.cfg').write_bytes(b'C' * 10)
        self.assertEqual(self.h('gogrecord', game, 'DOSBOX/DOSBox.exe', 'data/game.cfg', appid=gog_id, gog_exe='DOSBOX/DOSBox.exe',
                                gog_workdir='data', gog_args='-noconsole', gog_flags=7)['rc'], 0)
        r = self.h('prepare', appid=gog_id, game=game, fixes=1); self.assertEqual(r['prepare']['rc'], 0, r)
        prof = (self.work / 'prospero/profiles/gog-5.profile').read_text()
        # GOG's line: the FileTask's words, the player's, then the table's (engine_args through gog_launch_line).
        self.assertIn('arguments = -noconsole -gogfix\n', prof)
        user = next(self.work.rglob('prefixes/gog-5/user.reg')).read_text()
        self.assertRegex(user, r'\[Software\\\\GogFix\] \d+\n"On"=dword:00000001\n')
        self.assertEqual(r['game_fixes'], [8, 128 | 4], r)   # rows + words (GOG's line takes them, 1.2.8)
        self.assertEqual(self.h('override', appid=gog_id, env_a='PW_GAME_FIXES=0')['rc'], 0)
        r = self.h('prepare', appid=gog_id, game=game, fixes=1); self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('-gogfix', (self.work / 'prospero/profiles/gog-5.profile').read_text()); self.assertEqual(r['game_fixes'], [16], r)
        # Epic: the appName finds the row; its word reaches the profile's arguments and Epic's account line.
        self.epic_game(command='-nosplash')
        r = self.epic_launch('start', now=1700000000, fixes=1); self.assertEqual(r['prepare']['rc'], 0, r)
        args = self.epic_args()
        self.assertEqual(args.split().count('-epicfix'), 1, args); self.assertNotIn('-gogfix', args)
        self.assertTrue(r['game_fixes'] and set(r['game_fixes']) == {128 | 4}, r)   # prepare and the start's own build: words each time

    def test_loadexec_return_discards_open_playtime_and_scrubs_epic_profile(self):
        self.epic_game()
        self.private_runtime()
        r = self.epic_launch()
        self.assertEqual((r['start']['method'], r['start']['error']), (4, E['REFUSED']))
        self.assertFalse((self.private / 'epic-playtime-queue.bin').exists())
        self.assertNotIn(EXCHANGE, (self.private / 'prospero/profiles/epic-7.profile').read_text())

    def test_epic_launch_with_exchange_code_and_scrub_after_the_session(self):
        self.runtime()
        game = self.epic_game(command='-nosplash', extra='-dx11')
        r = self.epic_launch('start', now=1700000000)
        p, s = r['prepare'], r['start']
        self.assertEqual((p['rc'], p['stage'], s['rc'], r['launches'], r['exchange_calls'], r['ownership_calls']), (0, STAGE['PROFILE'], 0, 1, 1, 0), r)
        self.assertIn('profile=epic-7', r['argv'])
        args = self.epic_args()
        self.assertTrue(args.startswith('-nosplash -dx11 -AUTH_LOGIN=unused -AUTH_PASSWORD=%s -AUTH_TYPE=exchangecode -epicapp=Sugar -epicenv=Prod -EpicPortal'
                                        % EXCHANGE), args)
        for word in ['-epicusername="Gracz Epic"', '-epicuserid=0123456789abcdef0123456789abcdef', '-epiclocale=pl', '-epicsandboxid=' + 'a' * 32]:
            self.assertIn(word, args)
        self.assertNotIn('eg1~LAUNCH-TOKEN', self.epic_profile().read_text())   # the access token never reaches a file
        c = self.contract('profile', self.epic_profile(), self.work / 'prospero/input')
        self.assertEqual((c['status'], c['id'], c['name']), (PW_OK, 'epic-7', 'Gra Epic'))
        self.assertEqual(c['executable'], 'Z:' + str(game / 'Bin/Game.exe').replace('/', '\\'))
        self.assertEqual(c['working_directory'], 'Z:' + str(game / 'Bin').replace('/', '\\'))
        self.assertIn('-AUTH_PASSWORD=' + EXCHANGE, c['arguments'])
        catalog = self.contract('catalog', self.work / 'prospero/profiles/profiles.lst')
        self.assertEqual((catalog['status'], catalog['names']), (PW_OK, ['epic-7.profile']), (self.work / 'prospero/profiles/profiles.lst').read_text())
        self.assertEqual(r['profile']['executable'], 'Bin/Game.exe')
        # Back from the runtime: the session ends, the one-time code leaves the profile (the rest stays).
        logs = self.work / 'prospero/logs'
        logs.mkdir(parents=True, exist_ok=True)
        (logs / 'session-0.log').write_text(report_line('epic-7', 1700000010) + CLEAN_LOG)
        os.utime(logs / 'session-0.log', (1700000400, 1700000400))   # the log's last write = the end of the session
        (logs / 'next.txt').write_text('1')
        # Playtime (docs/PLAYTIME.md): the launch opened a queue entry with the launch's account.
        queue = self.private / 'epic-playtime-queue.bin'
        self.assertEqual(self.playtime_queue(queue), [(EPIC_ID, 1, 'Sugar', '0123456789abcdef0123456789abcdef', s['session'], 0, 0)])
        back = self.h('recover', 'from=prospero-win', f"session={s['session']}", 'exit=0', now=1700000500)
        self.assertEqual((back['rc'], back['finish'], back['appid'], back['outcome']), (0, 0, EPIC_ID, 1), back)
        # ... closed with the log's head time and its last write (before the scrub rewrote the log).
        self.assertEqual(self.playtime_queue(queue), [(EPIC_ID, 2, 'Sugar', '0123456789abcdef0123456789abcdef', s['session'], 1700000010, 1700000400)])
        self.assertEqual(back['profile']['compat'], COMPAT_WORKS)
        text = self.epic_profile().read_text()
        self.assertNotIn('AUTH_PASSWORD', text)
        self.assertNotIn(EXCHANGE, text)
        self.assertIn('-AUTH_TYPE=exchangecode -epicapp=Sugar', text)
        self.assertEqual(self.contract('profile', self.epic_profile(), self.work / 'prospero/input')['status'], PW_OK)

    def test_epic_and_gog_games_moved_to_extended_storage_still_launch(self):
        """1.4.2 review: a move copied only Steam's metadata, so a moved Epic/GOG game lost its launch record (epic-game.bin,
        gog-game.bin) and stored manifest while its source was already deleted. Moved to the M.2 slot (and an Epic game on to
        USB extended storage), both prepare like before the move."""
        self.runtime()
        self.epic_game(command='-nosplash')
        r = self.h('move', appid=EPIC_ID, src=1, dst=33)
        self.assertEqual(r['rc'], 0, r)
        moved = Path(r['dir'])
        self.assertEqual(moved, self.work / 'mnt/ext1/ps5pcgamelauncher/games/epic-7')
        self.assertFalse((self.private / 'games/epic-7').exists())
        p = self.epic_launch('prepare', game=moved)['prepare']
        self.assertEqual(p['rc'], 0, p)
        r = self.h('move', appid=EPIC_ID, src=33, dst=32)
        self.assertEqual(r['rc'], 0, r)
        self.assertEqual(self.epic_launch('prepare', game=Path(r['dir']))['prepare']['rc'], 0)
        gog_id = (2 << 28) | 5
        game = self.private / 'games' / 'gog-5'
        (game / 'bin').mkdir(parents=True, exist_ok=True)
        (game / 'bin/Game.exe').write_bytes(make_test_pe.make_game(arch=64, imports=('kernel32.dll',), tls=True).build())
        self.assertEqual(self.h('gogrecord', game, 'bin/Game.exe', appid=gog_id)['rc'], 0)
        r = self.h('move', appid=gog_id, src=1, dst=33)
        self.assertEqual(r['rc'], 0, r)
        self.assertFalse(game.exists())
        p = self.h('prepare', appid=gog_id, game=r['dir'], name='Gra GOG')['prepare']
        self.assertEqual(p['rc'], 0, p)

    def test_epic_launch_offline_rules_and_exchange_failure(self):
        self.runtime()
        self.epic_game()
        # Signed out (offline): every game starts without the account words (the player's decision 2026-10-26; some games
        # need them), as Legendary --offline; the report says so for the launch screen.
        r = self.epic_launch('start', epic_session=0)
        self.assertEqual((r['prepare']['rc'], r['prepare']['epic_offline'], r['start']['rc'], r['start']['epic_offline'], r['exchange_calls']),
                         (0, 1, 0, 1, 0), r)
        self.assertEqual(self.epic_args(), '-nosplash')
        self.epic_game(epicflags=64 | 4 | 8)
        r = self.epic_launch('start', epic_session=0)
        self.assertEqual((r['prepare']['rc'], r['start']['rc'], r['exchange_calls']), (0, 0, 0), r)
        # Signed in but Epic gives no exchange code (unreachable): the game starts offline, no code is left behind.
        self.epic_game()
        r = self.epic_launch('start', exchange='fail')
        self.assertEqual((r['prepare']['rc'], r['start']['rc'], r['start']['epic_offline'], r['launches']), (0, 0, 1, 1), r)
        self.assertNotIn('AUTH', self.epic_profile().read_text())
        # A game of a publisher's launcher never starts.
        self.epic_game(epicflags=64 | 2)
        r = self.epic_launch('prepare')
        self.assertEqual((r['prepare']['rc'], r['prepare']['error']), (-1, E['UNSUPPORTED']), r)
        # Epic hooks missing (no Epic account in this build): as before, not launched by this pipeline.
        r = self.h('prepare', appid=EPIC_ID, game=self.private / 'games' / 'epic-7')
        self.assertEqual((r['prepare']['rc'], r['prepare']['error']), (-1, E['UNAVAILABLE']), r)

    def test_epic_launcher_handoff_without_epic_words(self):
        """Amnesia: The Dark Descent (Epic, 2026-11-16): Epic starts Launcher.exe, which starts Amnesia.exe with no arguments;
        Amnesia takes its command line as a config file path, so Epic's account words broke it ("Unable to open config file
        '-AUTH_LOGIN=...'"). A program a launcher handed over without Epic's words starts without them (and without the
        manifest's command, its launcher's); one handed over with them gets fresh ones; stale ones never stay in the profile."""
        # Env values end at 95 bytes: a short work folder, as the console's /data paths are.
        shutil.rmtree(self.work, ignore_errors=True)
        self.work = Path(tempfile.mkdtemp(prefix='gl', dir='/tmp'))
        for d in ['download0', 'data', 'homebrew', 'prospero', 'app0']:
            (self.work / d).mkdir()
        self.private = self.work / 'data/ps5steam'
        self.runtime()
        game = self.epic_game()
        shutil.copyfile(game / 'Bin/Game.exe', game / 'Bin/Real.exe')
        prefix = self.work / 'prospero/prefixes/epic-7'
        dos = lambda p: 'Z:' + str(p).replace('/', '\\')
        logs = self.work / 'prospero/logs'
        logs.mkdir(parents=True, exist_ok=True)

        def session(handoff, index):
            r = self.epic_launch('start', now=1700000000 + index)
            self.assertEqual(r['start']['rc'], 0, r)
            # The start's own .profile (Epic renders it again at the start) names the hand-off file and the game folder.
            text = self.epic_profile().read_text()
            self.assertIn(f'env = PW_HANDOFF={prefix}/.ps5steam-handoff\n', text)
            self.assertIn(f'env = PW_HANDOFF_DIR={game}\n', text)
            (prefix / '.ps5steam-handoff').write_text(handoff)
            # A launcher can draw frames itself and then end cleanly when Wine hands off the game's executable.
            log = CLEAN_LOG + rec(5, f'WINE wine-ps5: hand-off to {dos(game / "Bin/Real.exe")}: this program ends and the title starts it')
            (logs / f'session-{index}.log').write_text(report_line('epic-7', 1700000010) + log)
            (logs / 'next.txt').write_text(str(index + 1))
            back = self.h('recover', 'from=prospero-win', f"session={r['start']['session']}", 'exit=0', now=1700000500 + index)
            self.assertEqual((back['rc'], back['outcome'], back['launcher_exit']), (0, 1, 1), back)
            return back

        # 1. The launcher gives its game no words: the next starts have none (no exchange code is even made).
        back = session(f'{dos(game / "Bin/Real.exe")}\n"{dos(game / "Bin/Real.exe")}"\n{dos(game / "Bin")}\n', 0)
        self.assertEqual(back['changes'], CHANGE_EXECUTABLE | CHANGE_EPIC_ARGS)
        p = back['profile']
        self.assertEqual((p['executable'], p['arguments']), ('Bin/Real.exe', ''))
        self.assertEqual((prefix / '.ps5steam-handoff-epic').read_text(), 'Bin/Real.exe\n0\n')
        r = self.epic_launch('start', now=1700001000)
        self.assertEqual((r['prepare']['rc'], r['start']['rc'], r['exchange_calls'], r['start']['epic_offline']), (0, 0, 0, 0), r)
        self.assertNotIn('arguments = ', self.epic_profile().read_text())   # no words at all: no arguments line
        self.assertNotIn('AUTH', self.epic_profile().read_text())
        c = self.contract('profile', self.epic_profile(), self.work / 'prospero/input')
        self.assertEqual((c['status'], c['executable']), (PW_OK, dos(game / 'Bin/Real.exe')))

        # 2. The launcher passes Epic's words on: the stale ones are dropped from the profile, fresh ones come at the start.
        (logs / 'session-1.log').write_text(report_line('epic-7', 1700000010) + CLEAN_LOG)
        (logs / 'next.txt').write_text('2')
        self.h('recover', 'from=prospero-win', f"session={r['start']['session']}", 'exit=0', now=1700001500)
        back = session(f'{dos(game / "Bin/Real.exe")}\n"{dos(game / "Bin/Real.exe")}" -windowed -AUTH_LOGIN=unused '
                       f'-AUTH_PASSWORD=STALECODE -AUTH_TYPE=exchangecode -epicapp=Sugar -EpicPortal -epicuserid=feed -windowed2\n\n', 2)
        self.assertEqual(back['changes'], CHANGE_ARGUMENTS | CHANGE_WORKDIR | CHANGE_EPIC_ARGS)
        p = back['profile']
        self.assertEqual(p['arguments'], '-windowed -windowed2')
        self.assertEqual((prefix / '.ps5steam-handoff-epic').read_text(), 'Bin/Real.exe\n1\n')
        r = self.epic_launch('start', now=1700002000)
        self.assertEqual(r['start']['rc'], 0, r)
        args = self.epic_args()
        self.assertIn('-AUTH_PASSWORD=' + EXCHANGE, args)
        self.assertTrue(args.startswith('-AUTH_LOGIN=unused '), args)   # not the manifest's -nosplash: that is the launcher's
        self.assertIn('-windowed -windowed2', args)
        self.assertNotIn('STALECODE', args)
        self.assertNotIn('feed', args)
        # A change in whether the real program expects store arguments can be the only saved change.
        handed = f'{dos(game / "Bin/Real.exe")}\n"{dos(game / "Bin/Real.exe")}" -windowed -windowed2\n\n'
        self.assertEqual(session(handed, 3)['changes'], CHANGE_EPIC_ARGS)
        self.assertEqual(session(handed, 4)['changes'], 0)
        marker = prefix / '.ps5steam-handoff-epic'
        marker.unlink()
        marker.mkdir()
        self.assertEqual(session(handed, 5)['changes'], 0)
        marker.rmdir()

        # 3. Another start file than the handed one (the player's choice): Epic's words as usual.
        (prefix / '.ps5steam-handoff-epic').write_text('Bin/Real.exe\n0\n')
        self.assertEqual(self.h('override', appid=EPIC_ID, exe_override='Bin/Game.exe')['rc'], 0)
        r = self.epic_launch('start', now=1700003000)
        self.assertEqual(r['start']['rc'], 0, r)
        self.assertTrue(self.epic_args().startswith('-nosplash -AUTH_LOGIN=unused -AUTH_PASSWORD=' + EXCHANGE), self.epic_args())

    def test_epic_ownership_token_file_argument_and_cleanup(self):
        self.runtime()
        self.epic_game(epicflags=64 | 16)
        r = self.epic_launch('start', now=1700000000)
        self.assertEqual((r['start']['rc'], r['ownership_calls']), (0, 1), r)
        ovt = self.work / 'prospero/prefixes/epic-7/drive_c/users/prospero/AppData/Local/Temp/ps5pcgl-7.ovt'
        self.assertEqual(ovt.read_bytes(), b'OVT-TOKEN-BYTES')
        # A token file left by a build before item 67 (old name) is removed by the same cleanup.
        stale = ovt.with_name('ps5steam-7.ovt'); stale.write_bytes(b'OLD-TOKEN')
        self.assertIn('-epicovt="Z:' + str(ovt).replace('/', '\\') + '"', self.epic_args())
        self.assertEqual(self.contract('profile', self.epic_profile(), self.work / 'prospero/input')['status'], PW_OK)
        # The app starts again without having seen the session end: the cleanup removes the code and the token.
        # The runtime title logs the whole argument line (console 2026-10-26): such lines leave every log.
        logs = self.work / 'prospero/logs'; logs.mkdir(parents=True, exist_ok=True)
        (logs / 'session-3.log').write_text('REC seq=1 PW_WINE64 caller\nREC seq=12 PW_WINE64 arguments words=10 line=-AUTH_LOGIN=unused '
                                           '-AUTH_PASSWORD=00ff -epicuserid=abc\nREC seq=13 PW_WINE64 ntdll\n')
        (logs / 'issue-x.log').write_text('x -epicovt="Z:\\t.ovt" y\nkeep\n'); (logs / 'next.txt').write_text('-AUTH_PASSWORD=zz\n')
        c = self.h('cleanup', appid=EPIC_ID, installed=str(EPIC_ID))
        self.assertEqual(c['rc'], 0, c)
        self.assertEqual((logs / 'session-3.log').read_text(), 'REC seq=1 PW_WINE64 caller\nREC seq=13 PW_WINE64 ntdll\n')
        self.assertEqual((logs / 'issue-x.log').read_text(), 'keep\n')
        self.assertEqual((logs / 'next.txt').read_text(), '-AUTH_PASSWORD=zz\n')   # only *.log files are touched
        self.assertFalse(ovt.exists(), (self.work / 'prospero/profiles/profiles.lst').read_text())
        self.assertFalse(stale.exists())
        args = self.epic_args()
        self.assertNotIn('epicovt', args); self.assertNotIn('AUTH_PASSWORD', args)
        # No token: no start.
        r = self.epic_launch('start', ovt='fail')
        self.assertEqual((r['start']['rc'], r['start']['error'], r['launches']), (-1, E['LICENSE'], 0), r)

    def test_epic_denuvo_game_gets_the_ownership_token_without_the_catalog_flag(self):
        """DEATHLOOP (#4, console 2026-12-28): past the protection it asked to be started by the Epic launcher, for want of -epicovt."""
        self.runtime(version='0.2.0-ps5pcgl.45')
        game = self.epic_game()
        (game / 'Bin/Game.exe').write_bytes(self.exes[('denuvo', APPID)])
        self.assertEqual(self.h('epicrecord', game, 'Bin/Game.exe', 'Content/data.pak', appid=EPIC_ID)['rc'], 0)
        self.assertEqual(self.h('override', appid=EPIC_ID, sud=1)['rc'], 0)
        r = self.epic_launch('start')
        self.assertEqual((r['start']['rc'], r['ownership_calls']), (0, 1), r)
        self.assertIn('-epicovt="Z:', self.epic_args())
        r = self.epic_launch('start', ovt='fail')     # not asked for by the catalog: the game says so itself
        self.assertEqual((r['start']['rc'], r['launches']), (0, 1), r)
        self.assertNotIn('epicovt', self.epic_args())

    def test_epic_eos_overlay_installed_and_named_in_the_prefix_registry(self):
        # art of rally (console 2026-10-26): "Missing overlay DLL" without HKCU\Software\Epic Games\EOS OverlayPath.
        self.runtime()
        self.epic_game()
        reg = self.work / 'prospero/prefixes/epic-7/user.reg'
        r = self.epic_launch('prepare', overlay='ok')
        self.assertEqual((r['prepare']['rc'], r['overlay_calls']), (0, 1), r)
        text = reg.read_text()
        self.assertIn('[Software\\\\Epic Games\\\\EOS]', text)
        line = next(l for l in text.splitlines() if l.startswith('"OverlayPath"='))
        path = line.split('=', 1)[1].strip('"')
        self.assertTrue(path.startswith('Z:/') and path.endswith('/epic-overlay'), line)
        self.assertTrue((Path(path[2:]) / 'EOSOVH-Win64-Shipping.dll').is_file())
        self.assertEqual(text.count('"OverlayPath"='), 1)
        # Again: one value, not two; another value of the key survives.
        reg.write_text(text.replace(line, line + '\n"Other"="keep"'))
        r = self.epic_launch('prepare', overlay='ok')
        text = reg.read_text()
        self.assertEqual((r['prepare']['rc'], text.count('"OverlayPath"='), '"Other"="keep"' in text), (0, 1, True), r)
        # The overlay hook fails but the old install stays usable: the value stays, the launch goes on.
        r = self.epic_launch('prepare', overlay='fail')
        self.assertEqual((r['prepare']['rc'], reg.read_text().count('"OverlayPath"=')), (0, 1), r)
        # No usable overlay (folder gone, hook fails): the value goes, the launch still goes on.
        shutil.rmtree(Path(path[2:]))
        r = self.epic_launch('prepare', overlay='fail')
        self.assertEqual((r['prepare']['rc'], '"OverlayPath"=' in reg.read_text(), '"Other"="keep"' in reg.read_text()), (0, False, True), r)
        # Signed out: no hook call, no overlay, launch preparation unaffected.
        r = self.epic_launch('prepare', overlay='ok', epic_session=0)
        self.assertEqual(r['overlay_calls'], 0, r)
        # An account-portal game (Alex Kidd in Miracle World DX: EOS crashed on the scope consent after the exchange code login):
        # no overlay install, no OverlayPath (an old value goes), the launch goes on.
        self.epic_launch('prepare', overlay='ok')
        self.assertIn('"OverlayPath"=', reg.read_text())
        self.epic_game(app='90a9dbcace12452ebd9cab6d8d750490')
        r = self.epic_launch('prepare', overlay='ok')
        self.assertEqual((r['prepare']['rc'], r['overlay_calls']), (0, 0), r)
        self.assertNotIn('"OverlayPath"=', reg.read_text())
        self.assertIn('"Other"="keep"', reg.read_text())
        # ... and it starts without Epic's account words (no exchange code: EOS signs in through its portal, a QR code),
        # with the manifest's command still there, not reported as offline.
        r = self.epic_launch('start', overlay='ok', now=1700000000)
        self.assertEqual((r['prepare']['rc'], r['start']['rc'], r['start']['epic_offline'], r['overlay_calls']), (0, 0, 0, 0), r)
        self.assertEqual(self.epic_args(), '-nosplash')
        self.assertNotIn('AUTH', self.epic_profile().read_text())

    def test_epic_profile_pickers_list_the_stored_manifest(self):
        self.runtime()
        self.epic_game()
        f = self.epic_launch('files')
        self.assertEqual(f['rc'], 0, f)
        self.assertEqual([x['path'] for x in f['files']], ['Bin/Game.exe'])
        self.assertEqual(f['dirs'], ['', 'Bin', 'Content'])

if __name__ == '__main__':
    unittest.main()
