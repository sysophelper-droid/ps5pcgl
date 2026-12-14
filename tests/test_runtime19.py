# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.19 (docs/RUNTIME_19.md), item A1: fork 0054 (the title's memory and frame guard with its
session-state file, [audio] speakers from PC5 0116 with Wine 1078, [display] refresh = 120 from PC5 0096 with Wine
1079/1080) and RADV 0010 (120 Hz kept under VRR). The guard's and the state file's new sources are taken from the patch
and their host tests compiled and run here."""
import json
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from tests.leak_terms import leak_terms

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
VERSION, PREVIOUS = '0.2.0-ps5steam.19', '0.2.0-ps5steam.18'
CAPS = ('memory_guard', 'audio_surround', 'refresh_120')


def patch_0054() -> str:
    return next(PATCHES.glob('0054-*.patch')).read_text()


def new_files(text: str) -> dict[str, str]:
    """The files a git patch creates, with their contents."""
    files = {}
    for block in re.split(r'^diff --git ', text, flags=re.M)[1:]:
        if '\nnew file mode' not in block.split('@@', 1)[0]:
            continue
        name = re.search(r'^\+\+\+ b/(\S+)', block, re.M).group(1)
        body = block.split('\n@@', 1)[1].split('\n', 1)[1]
        lines = []
        for line in body.split('\n'):
            if line.startswith('+'):
                lines.append(line[1:])
            elif line.startswith('-- ') or line.startswith('diff --git'):
                break
        files[name] = '\n'.join(lines) + '\n'
    return files


def modules_of(wine: dict, version: str) -> dict:
    """The shipped modules' pins as runtime `version` had them: the current pins with each later runtime's
    previous_modules_sha256 laid over them, newest first (a null there: the module was not shipped yet)."""
    later = sorted((v for v in wine['previous_modules_sha256'] if int(v.rsplit('.', 1)[1]) >= int(version.rsplit('.', 1)[1])),
                   key=lambda v: -int(v.rsplit('.', 1)[1]))
    modules = dict(wine['modules_sha256'])
    for v in later:
        for name, digest in wine['previous_modules_sha256'][v].items():
            if digest is None: modules.pop(name, None)
            else: modules[name] = digest
    return modules

class Runtime19Lock(unittest.TestCase):
    def test_version_capabilities_and_rollback_pin(self):
        fork = json.loads(LOCK.read_text())['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         'c6076bf0290efad64a1d2496107c9b5f4bf74710e8d5089c8268090d930083e0')
        entry = next(p for p in fork['patches'] if p['file'].startswith('0054-'))
        self.assertEqual(entry['capabilities'], list(CAPS))
        for cap in CAPS:
            self.assertIn(cap, fork['capabilities'])
        manifest = (ROOT / 'docker/runtime/runtime_manifest.py').read_text()
        for cap in CAPS:
            self.assertIn(f'"{cap}"', manifest)

    def test_wine_modules(self):
        wine = json.loads(LOCK.read_text())['wine_ps5']
        series19 = wine['wine_series']['previous'].get(VERSION, wine['wine_series'])   # .20 (R2, Wine 1084) keeps .19's as previous
        self.assertEqual(series19['patches'], 193)   # 1078-1080 (A1), 1081 (A2), 1082 (A3) and 1083 (A4)
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS]['patches'], 187)
        for name in ('x86_64-windows/mmdevapi.dll', 'i386-windows/mmdevapi.dll'):
            self.assertIn(name, wine['ship'])
        before, now = wine['previous_modules_sha256'][PREVIOUS], modules_of(wine, VERSION)
        changed = sorted(n for n in now if before.get(n) != now[n])
        # A1: mmdevapi, libvulkan, win32u, wineps5; A2 (0055/1081): the sink in ntdll.prx, xinput1_3, and dinput,
        # dinput8 and windows.gaming.input, which build xinput's unixlib.h in; A3 (0056/1082): ntdll.prx (the menu
        # class and the sink), libvulkan.prx (pw_gpu_busy_ns), wow64.dll (the class passed through)
        self.assertEqual(changed, ['i386-windows/dinput.dll', 'i386-windows/dinput8.dll', 'i386-windows/mmdevapi.dll',
                                   'i386-windows/windows.gaming.input.dll', 'i386-windows/xinput1_3.dll',
                                   'x86_64-unix/libvulkan.prx', 'x86_64-unix/ntdll.prx', 'x86_64-unix/win32u.prx',
                                   'x86_64-unix/wineps5.prx', 'x86_64-unix/xinput1_3.prx', 'x86_64-windows/dinput.dll',
                                   'x86_64-windows/dinput8.dll', 'x86_64-windows/mmdevapi.dll',
                                   'x86_64-windows/windows.gaming.input.dll', 'x86_64-windows/wow64.dll',
                                   'x86_64-windows/xinput1_3.dll'])

    def test_radv_0010(self):
        radv = json.loads(LOCK.read_text())['wine_ps5']['radv']
        # .19 ends with 0010; .21 adds 0011 and 0012 (docs/RUNTIME_21.md) after it
        self.assertEqual(radv['patches'][9]['file'], 'radv/0010-wsi-videoout-120-Hz-output-the-player-asked-for-stay.patch')
        self.assertEqual(radv['previous'][PREVIOUS]['patched_revision'], 'd0675334218946fe983273914ae34e0b038058c3')
        text = (PATCHES / radv['patches'][9]['file']).read_text()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertIn('period > VIDEOOUT_HIGH_REFRESH_LIMIT_NS && wanted && !strcmp(wanted, "1")', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]


class Patch0054(unittest.TestCase):
    def test_contents(self):
        text = patch_0054()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        for wine in ('1078-mmdevapi-ps5-the-speakers-follow-the-driver.patch',
                     '1079-win32u-ps5-report-the-refresh-rate-asked-of-the-display.patch',
                     '1080-win32u-a-virtual-desktop-offers-the-display-s-rate.patch'):
            self.assertIn(f'+++ b/wine/patches/{wine}', text)
        self.assertIn('+Ported to PS5 PC Game Launcher as Wine patch 1078 from PC5', text)
        self.assertIn('+first PS5_MihawkOS 0924', text)
        self.assertIn('+PE_MODULES="$PE_MODULES mmdevapi"', text)
        # the title: the guard's sampling, the close through the Options+Create path, the surround port, 120 Hz
        for needle in ('guard_tick(now, vk_seen || !guard_any ? guard_count : guard_count + tick);',
                       'combo_ticks >= PW_WINE64_TICKS_PER_S || guard_close_pending ||',
                       'guard_state_write(PW_SESSION_ENDED, reason);',
                       'libkernel_symbol("sceKernelGetResidentFmemCount")',
                       'libkernel_symbol("sceKernelSendNotificationRequest")',
                       'pw_audio_ps5_open_port_channels(&audio_ops, audio_channels, &audio_port)',
                       'setenv("WINE_PS5_REFRESH", "120", 1);',
                       'setenv("PW_PC5_HIGH_REFRESH", game->display.refresh == 120 ? "1" : "0", 1);'):
            self.assertIn(needle, text)
        # profile keys the contract (docs/RUNTIME_19.md section 0) names
        for key in ('"resident_warn_mib"', '"direct_stop_mib"', '"flexible_warn_mib"', '"stop_after_s"', '"no_frame_s"',
                    '"state"', '"warn_text"', '"stall_text"', '"speakers"', '"audio"', '"guard"'):
            self.assertIn(key, text)
        # the build runs the new host tests
        build = (ROOT / 'docker/runtime/build-title.sh').read_text()
        for test in ('test_pw_memory_guard', 'test_pw_session_state', 'test_pw_audio_ps5'):
            self.assertEqual(build.count(test), 2, test)

    @unittest.skipUnless(shutil.which('cc'), 'no C compiler')
    def test_guard_and_state_host_tests(self):
        files = new_files(patch_0054())
        for name in ('src/pw_memory_guard.c', 'src/pw_memory_guard.h', 'native/pw_session_state.c',
                     'native/pw_session_state.h', 'tests/test_pw_memory_guard.c', 'tests/test_pw_session_state.c'):
            self.assertIn(name, files)
        with tempfile.TemporaryDirectory() as tmp:
            for name, body in files.items():
                (Path(tmp) / name).parent.mkdir(parents=True, exist_ok=True)
                (Path(tmp) / name).write_text(body)
            for test, sources, extra in (('test_pw_memory_guard', ['src/pw_memory_guard.c'], []),
                                         ('test_pw_session_state', ['native/pw_session_state.c'], ['-D_DEFAULT_SOURCE'])):
                exe = Path(tmp) / test
                cmd = ['cc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', *extra,
                       f'tests/{test}.c', *sources, '-o', str(exe)]
                subprocess.run(cmd, cwd=tmp, check=True, capture_output=True, text=True)
                out = subprocess.run([str(exe)], cwd=tmp, check=True, capture_output=True, text=True).stdout
                self.assertIn('passed', out)


# Item A2 (L1): fork 0055, four controllers (players4) and the DualShock 4 (pad_playstation, Wine 1081).
CAPS_L1 = ('players4', 'pad_playstation')


def patch_0055() -> str:
    return next(PATCHES.glob('0055-*.patch')).read_text()


def wine_patch(text: str, number: str) -> str:
    """A Wine patch the fork patch adds, as it lands in wine/patches/."""
    block = re.split(r'^diff --git ', text, flags=re.M)
    body = next(b for b in block if b.startswith(f'a/wine/patches/{number}-'))
    return '\n'.join(line[1:] for line in body.split('\n@@', 1)[1].split('\n')[1:] if line.startswith('+')) + '\n'


class Patch0055(unittest.TestCase):
    def test_lock(self):
        fork = json.loads(LOCK.read_text())['fork']
        entry = next(p for p in fork['patches'] if p['file'].startswith('0055-'))
        self.assertEqual(entry['capabilities'], list(CAPS_L1))
        self.assertIn('leolobato/prospero-win d9c00be', entry['origin'])
        self.assertIn('#713/#714', entry['origin'])
        for cap in CAPS_L1:
            self.assertIn(cap, fork['capabilities'])
            self.assertIn(f'"{cap}"', (ROOT / 'docker/runtime/runtime_manifest.py').read_text())

    def test_authorship_and_provenance(self):
        text = patch_0055()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        self.assertIn('+++ b/wine/patches/1081-xinput-ps5-the-title-s-controller-as-a-dualshock-4.patch', text)
        wine = wine_patch(text, '1081')
        self.assertTrue(wine.startswith('From 0000000000000000000000000000000000000000'))
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', wine)
        self.assertIn('leolobato/prospero-win d9c00be, Wine patch 0990', wine)
        self.assertIn("ported from playden's prospero-win", text.lower())

    def test_single_controller_unchanged(self):
        """players = 1 (or no line): nothing asks the sign-in list or opens another pad, and controller 0's
        sink calls are index 0's, counting reads as before."""
        text = patch_0055()
        for needle in ('+    input->players = 1;',                                    # the default
                       '+        if (game_input.players > 1) {',                       # sink lookups only then
                       '+                players_limit = (unsigned)game_input.players - 1u;',
                       '+        if (players_limit && !close_requested) {',            # the loop only then
                       '+    if(limit && title_pad->opened && title_pad->ops.login_users) {',
                       '+void pw_wine_set_pad(const PwWinePad *pad){pw_wine_set_pad_at(0,pad);}',
                       '+int pw_wine_pad(PwWinePad *pad){return pw_wine_pad_at(0,pad);}',
                       '+    if(!index)__atomic_add_fetch(&pad_reads,1,__ATOMIC_RELAXED);',
                       '+int pw_wine_rumble(uint32_t *left,uint32_t *right){return pw_wine_rumble_at(0,left,right);}',
                       '+void pw_wine_set_rumble(uint32_t left,uint32_t right){pw_wine_set_rumble_at(0,left,right);}',
                       # the host test: limit 0 never asks the sign-in list
                       '+    assert(pw_pad_players_scan(&players,&title,0)==0 && login_calls==0 && p_open_calls==opens);'):
            self.assertIn(needle, text)

    def test_players(self):
        text = patch_0055()
        for needle in ('+extern int sceUserServiceGetLoginUserIdList(int32_t *);',
                       '+enum { PW_PAD_PS5_USERS=4,PW_PAD_PLAYERS=PW_PAD_PS5_USERS-1 };',
                       '+int pw_pad_players_scan(PwPadPlayers *,const PwPadPs5 *title_pad,unsigned limit);',
                       '+enum { PW_WINE_PADS=4 };',
                       '"pw_wine_set_pad_at"', '"pw_wine_rumble_at"', '"pw_wine_pads_wanted"',
                       '+            if (tick % (2 * PW_WINE64_TICKS_PER_S) == 0) {',
                       '+                    set_pad_at(i + 1, connected ? &state : NULL);',
                       '+    if (is(key, key_length, "players")) {',
                       'PW_GAME_PLAYERS_MAX = 4'):
            self.assertIn(needle, text)
        # counts only in the log: no user id is printed
        logs = [line for line in text.split('\n') if line.startswith('+') and 'PW_WINE64 players' in line]
        self.assertGreaterEqual(len(logs), 4)
        for line in logs:
            fmt = line.split('"')[1]
            self.assertNotIn('user_id', fmt)
            self.assertNotIn('user=', fmt)

    def test_dualshock4(self):
        text = patch_0055()
        for needle in ('+        else if (is(v, n, "playstation")) input->mode = PW_GAME_INPUT_PLAYSTATION;',
                       '+        if (game_input.mode == PW_GAME_INPUT_PLAYSTATION) setenv("PW_DUALSENSE_PAD", "dualshock4", 1);',
                       '+static inline void pw_dualshock4_input(const PwDualSenseState *s, uint8_t counter,',
                       '+static inline int pw_dualshock4_parse_output(',
                       '+    asked=size && report[0]==0x05?pw_dualshock4_parse_output(report,size,&dualsense_out):'):
            self.assertIn(needle, text)
        wine = wine_patch(text, '1081')
        for needle in ('L"VID_054C&PID_09CC&MI_03"', 'L"Wireless Controller"', 'GetEnvironmentVariableW( L"PW_DUALSENSE_PAD"',
                       'the controller is a DualShock 4 (054c:09cc', 'the controller is a DualSense (054c:0ce6',
                       'pw_dualshock4_input( &state, params->counter, params->data );',
                       'XINPUT_DUALSENSE_IDENTITY_DUALSHOCK4 = 1,'):
            self.assertIn(needle, wine)
        build = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        self.assertIn("xinput1_3.dll lacks the DualShock 4 (1081)", build)
        self.assertIn("ntdll lacks $symbol (players4, fork 0055)", build)

    def test_host_tests_in_the_title_build(self):
        """The title build runs the fork's host tests the patch extends (test_pw_pad_ps5, test_pw_wine_sink,
        test_pw_dualsense, test_pw_game_profile); their log, when this tree's build is there, says they passed."""
        build = (ROOT / 'docker/runtime/build-title.sh').read_text()
        for test in ('test_pw_pad_ps5', 'test_pw_wine_sink', 'test_pw_dualsense', 'test_pw_game_profile'):
            self.assertEqual(build.count(test), 2, test)
        log = ROOT / '.toolchain/runtime/title-build/title/host_tests.log'
        sums = ROOT / '.toolchain/runtime/title-build/title/SHA256SUMS'
        fork = json.loads(LOCK.read_text())['fork']
        if not log.is_file() or not sums.is_file() or fork['eboot_sha256'] not in sums.read_text():
            self.skipTest('no title build of the locked eboot here')
        out = log.read_text()
        self.assertIn('the DualShock 4 (descriptor, input report 1, output report 5, feature reports)', out)
        self.assertIn('native contract passed', out)


# Item A3 (M3): fork 0056, the in-game menu on Options + Create (overlay, Wine 1082, DXVK's HUD item "menu").
def patch_0056() -> str:
    return next(PATCHES.glob('0056-*.patch')).read_text()


def overlay_keys(text: str) -> list[str]:
    """The [overlay] text_<key> names src/pw_overlay_text.h (new in 0056) declares."""
    header = new_files(text)['src/pw_overlay_text.h']
    block = header.split('pw_overlay_text_keys[PW_OVERLAY_TEXTS] = {', 1)[1].split('};', 1)[0]
    return re.findall(r'"([a-z_]+)"', block)


class Patch0056(unittest.TestCase):
    def test_lock(self):
        fork = json.loads(LOCK.read_text())['fork']
        entry = next(p for p in fork['patches'] if p['file'].startswith('0056-'))
        self.assertEqual(entry['capabilities'], ['overlay'])
        self.assertIn('#705/#707/#708', entry['origin'])
        self.assertIn('overlay', fork['capabilities'])
        self.assertIn('"overlay"', (ROOT / 'docker/runtime/runtime_manifest.py').read_text())
        # the menu is drawn by DXVK 2.6.2-prospero3's HUD item "menu": the runtime must ship prospero3
        self.assertEqual(json.loads(LOCK.read_text())['components']['dxvk']['version'], '2.6.2-prospero3')

    def test_authorship_and_provenance(self):
        text = patch_0056()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        self.assertIn('+++ b/wine/patches/1082-ntdll-ps5-hand-the-title-s-in-game-menu-to-the-renderer.patch', text)
        wine = wine_patch(text, '1082')
        self.assertTrue(wine.startswith('From 0000000000000000000000000000000000000000'))
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', wine)
        self.assertIn("upstream\nprospero-win's 0973 (#705, 47fda83, LGPL-2.1-or-later)", wine)
        for needle in ('case PW_TITLE_MENU_PROCESS_INFO:', 'pw_wine_menu( menu );', 'not a new name in winternl.h',
                       '#include "../ntdll/pw_title_menu.h"', 'return STATUS_NOT_SUPPORTED;'):
            self.assertIn(needle, wine)

    def test_abi_is_dxvks(self):
        """The snapshot's layout is the one DXVK 2.6.2-prospero3's HudTitleMenuItem reads (dxvk_hud_item.h at
        4228f2e: version 1, 16 lines of 48 columns, class 0x50574D01)."""
        header = new_files(patch_0056())['wine/ps5/menu/pw_title_menu.h']
        for needle in ('PW_TITLE_MENU_LINES=16,PW_TITLE_MENU_COLUMNS=48', '#define PW_TITLE_MENU_PROCESS_INFO 0x50574D01u',
                       '#define PW_TITLE_MENU_VERSION 1u', 'uint32_t version;', 'uint32_t sequence;', 'uint32_t open;',
                       'uint32_t lines;', 'int32_t selected;', 'char title[PW_TITLE_MENU_COLUMNS];',
                       'char line[PW_TITLE_MENU_LINES][PW_TITLE_MENU_COLUMNS];'):
            self.assertIn(needle, header)

    def test_without_the_menu_nothing_changes(self):
        """No [overlay] menu = on: the sink is not asked, the loop's overlay block never runs, the pad goes to the
        game as before and Options + Create held for a second still closes it."""
        text = patch_0056()
        for needle in ('+        if (game && game->overlay.menu && post_input) {',
                       '+        if (overlay_on && pad_read) {',
                       '+            int connected = pw_wine_dualsense_state_tuned(overlay_on ? seen : &pad, &game_input, &state);',
                       '+            (combo_ticks >= PW_WINE64_TICKS_PER_S || guard_close_pending || overlay_exit ||',
                       # the menu opens only while a renderer asks for it
                       'drawn_at && now - drawn_at < PW_WINE64_OVERLAY_DRAWN_MS * 1000000ull',
                       '+    if (o->open && !toggled && !combo) navigate(o, pressed & ~PW_OVERLAY_COMBO, view);',
                       # DXVK_HUD gains "menu" only with the menu on
                       '"DXVK_HUD", !profile->overlay.menu ? "fps" : profile->display.show_fps ? "fps,menu" : "menu"'):
            self.assertIn(needle, text)

    def test_exports(self):
        text = patch_0056()
        # ntdll's descriptor: the menu calls, and 0055's controller 1-3 calls it lacked
        self.assertIn('+        pw_wine_set_pad_at pw_wine_rumble_at pw_wine_pad_at pw_wine_set_rumble_at pw_wine_pads_wanted \\', text)
        self.assertIn('+        pw_wine_set_menu pw_wine_menu pw_wine_menu_queries \\', text)
        self.assertIn('+cp "$root/wine/ps5/menu/pw_title_menu.h" "$tree/dlls/ntdll/pw_title_menu.h" ||', text)
        # libvulkan.prx: RADV 0002's GPU time
        self.assertIn('+    pw_gpu_busy_ns \\', text)
        self.assertIn('+    if (!ns || !radv_ps5_gpu_busy_ns(&busy)) return 0;', text)
        self.assertIn('wine_dlsym(NULL, "pw_gpu_busy_ns")', text)
        build = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        self.assertIn('ntdll lacks $symbol (overlay, fork 0056)', build)
        self.assertIn('libvulkan.prx lacks pw_gpu_busy_ns (overlay, fork 0056)', build)

    def test_no_secrets_in_the_log(self):
        """Counts and codes only: nothing typed on the keyboard reaches the session log."""
        text = patch_0056()
        logs = [line for line in text.split('\n') if line.startswith('+') and 'PW_WINE64 overlay' in line]
        self.assertGreaterEqual(len(logs), 4)
        for line in logs:
            self.assertNotIn('typed', line)
            self.assertNotIn('%c', line)
            self.assertNotIn('%s", o', line)

    def test_contract_keys(self):
        keys = overlay_keys(patch_0056())
        self.assertEqual(len(keys), 26)
        self.assertEqual(len(set(keys)), 26)
        for path in ('docs/RUNTIME_19.md', 'docs/en/RUNTIME_19.md'):
            doc = (ROOT / path).read_text()
            for key in keys:
                self.assertIn(f'`text_{key}`', doc, path)

    @unittest.skipUnless(shutil.which('cc'), 'no C compiler')
    def test_overlay_host_test(self):
        files = new_files(patch_0056())
        for name in ('native/pw_overlay.c', 'native/pw_overlay.h', 'src/pw_overlay_text.h', 'wine/ps5/menu/pw_title_menu.h',
                     'tests/test_pw_overlay.c'):
            self.assertIn(name, files)
        with tempfile.TemporaryDirectory() as tmp:
            for name, body in files.items():
                (Path(tmp) / name).parent.mkdir(parents=True, exist_ok=True)
                (Path(tmp) / name).write_text(body)
            exe = Path(tmp) / 'test_pw_overlay'
            subprocess.run(['cc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                            'tests/test_pw_overlay.c', 'native/pw_overlay.c', '-o', str(exe)],
                           cwd=tmp, check=True, capture_output=True, text=True)
            out = subprocess.run([str(exe)], cwd=tmp, check=True, capture_output=True, text=True).stdout
            self.assertIn('test_pw_overlay: ok', out)

    def test_host_tests_in_the_title_build(self):
        build = (ROOT / 'docker/runtime/build-title.sh').read_text()
        self.assertEqual(build.count('test_pw_overlay'), 2)
        log = ROOT / '.toolchain/runtime/title-build/title/host_tests.log'
        sums = ROOT / '.toolchain/runtime/title-build/title/SHA256SUMS'
        fork = json.loads(LOCK.read_text())['fork']
        if not log.is_file() or not sums.is_file() or fork['eboot_sha256'] not in sums.read_text():
            self.skipTest('no title build of the locked eboot here')
        out = log.read_text()
        self.assertIn('test_pw_overlay: ok', out)
        self.assertIn('[overlay]', out)


def patch_0057() -> str:
    return next(PATCHES.glob('0057-*.patch')).read_text()


# A host harness for Wine 1083's lookup (wine/ps5/files/pw_base_dirs.h, the code ntdll's file.c runs), on a tree.
BASE_HARNESS = r"""
#include "wine/ps5/files/pw_base_dirs.h"
#include <assert.h>
#include <stdio.h>
static int holds(char *path, const char *text)
{
    char b[64] = {0}; FILE *f; size_t n = 0;
    if (path && (f = fopen(path, "rb"))) { n = fread(b, 1, sizeof(b) - 1, f); fclose(f); }
    free(path);
    return n == strlen(text) && !memcmp(b, text, n);
}
int main(int argc, char **argv)
{
    pw_base_dirs d; const char *rel; size_t n; char env[1024], dir[512];
    assert(argc == 4);   /* layer 1, layer 2, a prefix */
    snprintf(env, sizeof(env), "%s:relative:%s:/x/../y", argv[1], argv[2]);
    pw_base_dirs_parse(env, &d);
    assert(d.count == 2 && d.refused == 2);
    snprintf(dir, sizeof(dir), "%s/drive_c/windows/system32", argv[3]);
    assert(pw_base_windows_rel(argv[3], dir, strlen(dir), &rel, &n) && n == 9);
    assert(holds(pw_base_find(d.dir[0], rel, n, "D3D11.DLL"), "dxvk"));
    assert(holds(pw_base_find(d.dir[1], "/syswow64", 9, "mfc80u.dll"), "mfc"));
    assert(!pw_base_find(d.dir[0], "/syswow64", 9, "mfc80u.dll"));
    assert(!pw_base_find(d.dir[0], rel, n, ".."));
    assert(holds(pw_base_find(d.dir[0], "/Fonts", 6, "ARIAL.ttf"), "sans"));
    snprintf(dir, sizeof(dir), "%s/drive_c/users/prospero", argv[3]);
    assert(!pw_base_windows_rel(argv[3], dir, strlen(dir), &rel, &n));
    snprintf(dir, sizeof(dir), "%s/system32/d3d11.dll", d.dir[0]);
    assert(pw_base_dirs_owner(&d, dir) == 0 && pw_base_dirs_owner(&d, argv[3]) == -1);
    puts("base harness: ok");
    return 0;
}
"""


class Patch0057(unittest.TestCase):
    """A4 (M1, the runtime side): read-only Windows base layers for a thin prefix ([prefix] base -> PW_BASE_DIRS,
    Wine 1083 extending 1049/1050), the template's Visual C++ records and Liberation fonts."""

    def test_lock(self):
        lock = json.loads(LOCK.read_text())
        entry = next(p for p in lock['fork']['patches'] if p['file'].startswith('0057-'))
        self.assertEqual(entry['capabilities'], ['base_layers'])
        self.assertIn('base_layers', lock['fork']['capabilities'])
        self.assertIn('"base_layers"', (ROOT / 'docker/runtime/runtime_manifest.py').read_text())
        self.assertIn('PC5 0985/0986', entry['origin'])

    def test_authorship_and_provenance(self):
        text = patch_0057()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        wine = wine_patch(text, '1083')
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', wine)
        self.assertIn('Patches 1049/1050 (PC5 0985/0986)', wine)

    def test_wine_1083(self):
        wine = wine_patch(patch_0057(), '1083')
        for needle in ('+#include "pw_base_dirs.h"',
                       '+        pw_base_dirs_parse( getenv( "PW_BASE_DIRS" ), &ps5_base );',
                       # a missing name: the layers before Wine's own folder
                       '+    if ((path = ps5_base_file( dir, pos, exact, &layer )))',
                       # listings: the prefix, the layers, Wine's own
                       '+    if (!(status = read_directory_data_ps5( data, fd, mask ))) status = ps5_list_base_files( data, mask );',
                       '+    if (!status) status = ps5_list_wine_system_files( data, fd, mask );',
                       # a layer's file is copied before a change and never deleted (1050's ps5_is_wine_own)
                       '+    if (pw_base_dirs_owner( ps5_base_layers(), unix_name ) >= 0) return TRUE;',
                       # FILE_OPEN_IF of a served name
                       '+    if (status == STATUS_NO_SUCH_FILE && disposition == FILE_OPEN_IF && unix_name &&',
                       '+                status = ps5_copy_wine_own( served, unix_name );'):
            self.assertIn(needle, wine)
        # every hunk is PS5-only: the new code sits in 1050's #ifdef __PROSPERO__ blocks or adds its own
        self.assertIn('+#ifdef __PROSPERO__\n+        ps5_listing_handle = handle;', wine)
        text = patch_0057()
        self.assertIn('+cp "$root/wine/ps5/files/pw_base_dirs.h" "$tree/dlls/ntdll/unix/pw_base_dirs.h" ||', text)
        self.assertIn('+          "$root/wine/ps5/files/pw_base_dirs.h"; } | sha256sum | cut -c1-64)', text)
        build = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        self.assertIn('ntdll.prx does not read PW_BASE_DIRS (base_layers, Wine 1083)', build)

    def test_title_side(self):
        text = patch_0057()
        for needle in ('+           is(begin, (size_t)(end - begin), "prefix") ? SECTION_PREFIX : -1;',
                       '"GALLIUM_DRIVER", "PW_BASE_DIRS" };',
                       '+            if (base_layers > 0) setenv("PW_BASE_DIRS", base_dirs, 1);',
                       '+            else unsetenv("PW_BASE_DIRS");',
                       '+    return n >= 7 && !memcmp(stamp, "thin/1:", 7) ? PW_PREFIX_THIN : PW_PREFIX_THICK;'):
            self.assertIn(needle, text)
        # the log: counts and the layout word, never a path or a game's name
        logs = [line for line in text.split('\n') if line.startswith('+') and 'PW_WINE64 base' in line]
        self.assertEqual(len(logs), 2)
        self.assertNotIn('prefix,', ''.join(logs))

    @unittest.skipUnless(shutil.which('cc'), 'no C compiler')
    def test_lookup_host_harness(self):
        files = new_files(patch_0057())
        self.assertIn('wine/ps5/files/pw_base_dirs.h', files)
        self.assertIn('tests/test_pw_base_layers.c', files)
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            (t / 'wine/ps5/files').mkdir(parents=True)
            (t / 'wine/ps5/files/pw_base_dirs.h').write_text(files['wine/ps5/files/pw_base_dirs.h'])
            for rel, body in (('l1/system32/d3d11.dll', 'dxvk'), ('l1/Fonts/arial.ttf', 'sans'),
                              ('l2/syswow64/mfc80u.dll', 'mfc')):
                (t / rel).parent.mkdir(parents=True, exist_ok=True)
                (t / rel).write_text(body)
            (t / 'prefix/drive_c/windows/system32').mkdir(parents=True)
            (t / 'harness.c').write_text(BASE_HARNESS)
            subprocess.run(['cc', '-std=c11', '-D_DEFAULT_SOURCE', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-I', '.', 'harness.c', '-o', 'harness'],
                           cwd=tmp, check=True, capture_output=True, text=True)
            out = subprocess.run(['./harness', str(t / 'l1'), str(t / 'l2'), str(t / 'prefix')], cwd=tmp, check=True,
                                 capture_output=True, text=True).stdout
            self.assertIn('base harness: ok', out)

    def test_host_tests_in_the_title_build(self):
        build = (ROOT / 'docker/runtime/build-title.sh').read_text()
        self.assertEqual(build.count('test_pw_base_layers'), 2)
        log = ROOT / '.toolchain/runtime/title-build/title/host_tests.log'
        sums = ROOT / '.toolchain/runtime/title-build/title/SHA256SUMS'
        fork = json.loads(LOCK.read_text())['fork']
        if not log.is_file() or not sums.is_file() or fork['eboot_sha256'] not in sums.read_text():
            self.skipTest('no title build of the locked eboot here')
        out = log.read_text()
        self.assertIn('base layers passed', out)
        self.assertIn('[prefix] base', out)


class Template19(unittest.TestCase):
    """A4 (M1): the template's Visual C++ 2010-2013 records, the Liberation fonts and the thin layout."""

    def setUp(self):
        import sys
        sys.path.insert(0, str(ROOT / 'docker/runtime'))
        sys.path.insert(0, str(ROOT / 'scripts'))
        import make_template
        import runtime_build
        self.mt, self.rb = make_template, runtime_build

    def test_vcredist_fragment(self):
        data = (ROOT / 'docker/runtime/prefix-vcredist.reg').read_bytes()
        sections = dict(self.mt.registry_fragment(data))
        self.assertEqual(len(sections), 12)
        for view in ('', 'wow6432node\\\\'):
            for arch in ('x64', 'x86'):
                for key in (f'visualstudio\\\\12.0\\\\vc\\\\runtimes\\\\{arch}',
                            f'visualstudio\\\\11.0\\\\vc\\\\runtimes\\\\{arch}',
                            f'visualstudio\\\\10.0\\\\vc\\\\vcredist\\\\{arch}'):
                    name = f'software\\\\{view}microsoft\\\\{key}'.encode()
                    self.assertIn(name, sections)
                    self.assertIn(b'"Installed"=dword:00000001', sections[name])
        self.assertNotIn(b'14.0', b''.join(sections))   # 2015-2022 is Wine's own wine.inf
        self.assertIn('prefix-vcredist.reg', json.loads(LOCK.read_text())['build']['template']['registries'])

    def test_fonts_fragment_and_user_reg_merge(self):
        data = (ROOT / 'docker/runtime/prefix-fonts.reg').read_bytes()
        sections = dict(self.mt.registry_fragment(data))
        body = sections[b'software\\\\wine\\\\fonts\\\\replacements']
        for line in (b'"Arial"="Liberation Sans"', b'"Times New Roman"="Liberation Serif"', b'"Courier New"="Liberation Mono"'):
            self.assertIn(line, body)
        with tempfile.TemporaryDirectory() as tmp:
            prefix = Path(tmp)
            (prefix / 'system.reg').write_bytes(b'WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n')
            (prefix / 'user.reg').write_bytes(b'WINE REGISTRY Version 2\n;; All keys relative to \\\\User\\\\S-1-5-21\n\n'
                                              b'[Software\\\\Wine\\\\Fonts\\\\Replacements] 1\n"Old"="Gone"\n')
            self.mt.apply_overlay(prefix, None, [ROOT / 'docker/runtime/prefix-vcredist.reg'],
                                  [ROOT / 'docker/runtime/prefix-fonts.reg'])
            user = (prefix / 'user.reg').read_bytes()
            self.assertIn(b'"Arial"="Liberation Sans"', user)
            self.assertNotIn(b'"Old"="Gone"', user)
            self.assertNotIn(b'VisualStudio', user)
            system = (prefix / 'system.reg').read_bytes()
            self.assertIn(b'VisualStudio\\\\12.0', system)
            self.assertNotIn(b'Liberation', system)
        self.assertEqual(json.loads(LOCK.read_text())['build']['template']['user_registries'], ['prefix-fonts.reg'])

    def test_liberation_pin(self):
        lib = json.loads(LOCK.read_text())['components']['liberation_fonts']
        self.assertEqual(lib['sha256'], '065c2ab1abc9108b17d401016dc594b79750904390f095845c93bb06e1153acc')
        self.assertEqual(lib['license'], 'OFL-1.1')
        self.assertEqual(lib['license_file']['sha256'], '93fed46019c38bbe566b479d22148e2e8a1e85ada614accb0211c37b2c61c19b')
        self.assertEqual(sorted(lib['fonts']), sorted(f'{n}{s}.ttf' for n in ('arial', 'times', 'cour')
                                                        for s in ('', 'bd', 'i', 'bi')))
        self.assertEqual(lib['fonts']['arial.ttf']['from'], 'LiberationSans-Regular.ttf')
        self.assertEqual(lib['fonts']['timesbi.ttf']['from'], 'LiberationSerif-BoldItalic.ttf')
        self.assertEqual(lib['fonts']['cour.ttf']['from'], 'LiberationMono-Regular.ttf')
        self.assertEqual(lib['template'], 'drive_c/windows/Fonts')
        names = [entry[0] for entry in self.rb.downloads_list(*self.rb.locks())]
        self.assertIn(lib['file'], names)
        self.assertIn(lib['license_file']['file'], names)

    def test_liberation_extract_from_a_package(self):
        try:
            from compression import zstd
        except ImportError:
            self.skipTest('no compression.zstd (Python 3.14)')
        import hashlib
        import io
        import tarfile
        data = {'LiberationSans-Regular.ttf': b'sans', 'LiberationMono-Bold.ttf': b'mono bold'}
        spec = {'folder': 'usr/share/fonts/truetype/liberation',
                'fonts': {'arial.ttf': {'from': 'LiberationSans-Regular.ttf', 'sha256': hashlib.sha256(b'sans').hexdigest()},
                          'courbd.ttf': {'from': 'LiberationMono-Bold.ttf', 'sha256': hashlib.sha256(b'mono bold').hexdigest()}}}
        raw = io.BytesIO()
        with tarfile.open(fileobj=raw, mode='w') as tar:
            for name, body in data.items():
                info = tarfile.TarInfo(f'./usr/share/fonts/truetype/liberation/{name}')
                info.size = len(body)
                tar.addfile(info, io.BytesIO(body))
        members = [(b'debian-binary', b'2.0\n'), (b'control.tar.zst', zstd.compress(b'')),
                   (b'data.tar.zst', zstd.compress(raw.getvalue()))]
        deb = b'!<arch>\n'
        for name, body in members:
            deb += name.ljust(16) + b'0'.ljust(12) + b'0'.ljust(6) + b'0'.ljust(6) + b'100644'.ljust(8) + \
                str(len(body)).encode().ljust(10) + b'`\n' + body + (b'\n' if len(body) & 1 else b'')
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'fonts.deb'
            path.write_bytes(deb)
            fonts = self.rb.liberation_extract(path, spec)
            self.assertEqual(fonts, {'arial.ttf': b'sans', 'courbd.ttf': b'mono bold'})
            spec['fonts']['arial.ttf']['sha256'] = '0' * 64
            with self.assertRaises(self.rb.BuildError):
                self.rb.liberation_extract(path, spec)
            path.write_bytes(b'not a package')
            with self.assertRaises(self.rb.BuildError):
                self.rb.liberation_extract(path, spec)

    def test_thin_split(self):
        files = [{'path': p} for p in ('system.reg', 'user.reg', 'userdef.reg', '.update-timestamp', 'dosdevices/.pw-symlinks',
                                       'drive_c/users/prospero/Desktop/.ps5steam-keep', 'drive_c/windows/win.ini',
                                       'drive_c/windows/system.ini', 'drive_c/windows/Fonts/.ps5steam-keep',
                                       'drive_c/windows/system32/kernel32.dll', 'drive_c/windows/Fonts/arial.ttf',
                                       'drive_c/windows/Microsoft.NET/Framework/v4.0.30319/mscorlib.dll',
                                       'drive_c/Program Files/Common Files/x.dll')]
        own, base = self.rb.thin_split(files)
        self.assertEqual(base, ['drive_c/windows/system32/kernel32.dll', 'drive_c/windows/Fonts/arial.ttf',
                                'drive_c/windows/Microsoft.NET/Framework/v4.0.30319/mscorlib.dll'])
        self.assertIn('drive_c/windows/win.ini', own)
        self.assertIn('drive_c/windows/Fonts/.ps5steam-keep', own)
        self.assertIn('drive_c/Program Files/Common Files/x.dll', own)
        self.assertEqual(self.rb.THIN_LAYOUT['format'], 'ps5pcgl-thin/1')
        self.assertEqual(self.rb.THIN_LAYOUT['stamp'], 'thin/1:<version>')

    def test_built_template(self):
        """The template-overlay of this runtime, when built here: fonts, records, the thin descriptor."""
        lock = json.loads(LOCK.read_text())
        version = lock['fork']['runtime_version']
        zip_path = ROOT / ".toolchain/runtime/template-build" / self.rb.rm.template_zip_name(version)   # names of its family
        if not zip_path.is_file() or self.rb.rm.sha256_file(zip_path) != lock['build']['template'].get('zip_sha256'):
            self.skipTest('no template of the locked digest here')
        import zipfile
        base = self.rb.template_base(version)
        with zipfile.ZipFile(zip_path) as archive:
            names = set(archive.namelist())
            doc = json.loads(archive.read(base + 'template.json'))
            system = archive.read(base + 'system.reg')
            user = archive.read(base + 'user.reg')
        for name in lock['components']['liberation_fonts']['fonts']:
            self.assertIn(f'{base}drive_c/windows/Fonts/{name}', names)
        self.assertIn(b'[Software\\\\Wow6432Node\\\\Microsoft\\\\VisualStudio\\\\10.0\\\\VC\\\\VCRedist\\\\x86]', system)
        self.assertIn(b'"Times New Roman"="Liberation Serif"', user)
        self.assertEqual(doc['thin']['format'], 'ps5pcgl-thin/1')
        self.assertEqual(doc['thin']['own_files'] + doc['thin']['base_files'], len(doc['files']))
        self.assertIn('prefix-fonts.reg', doc['overlay']['user_registries'])


class Runtime19Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_19.md', 'docs/en/RUNTIME_19.md'):
            doc = (ROOT / path).read_text()
            for word in ('0056', '1082', '[overlay]', 'Options + Create', 'DXVK_HUD', 'pw_gpu_busy_ns', '0055', '1081', 'players4', 'pad_playstation', 'mode = playstation', 'players', '0054', '1078', '1079', '1080', 'RADV **0010**', 'ps5pcgl-session-state/1', '[guard]',
                         'speakers', 'refresh = 120', 'memory_guard', 'audio_surround', 'refresh_120', PREVIOUS,
                         'stall_text', 'no_frame_s', '0057', '1083', '[prefix]', 'base_layers', 'PW_BASE_DIRS',
                         'thin/1:', 'ps5pcgl-thin/1', '/data/prospero-win/redist/windows', 'prefix-vcredist.reg',
                         'prefix-fonts.reg', 'Liberation'):
                self.assertIn(word, doc, path)
        for path in ('docs/RUNTIME_19_VERIFICATION.md', 'docs/en/RUNTIME_19_VERIFICATION.md'):
            if not (ROOT / path).exists(): continue  # acceptance docs are local-only (docs/RELEASE.md)
            doc = (ROOT / path).read_text()
            for step in ('G1', 'G4', 'G6', 'S1', 'S5', 'H1', 'H2', 'H5', 'P1', 'P2', 'P3', 'D1', 'D4', 'O1', 'O5', 'O10',
                         'B1', 'B5', 'B10', 'B11'):
                self.assertIn(f'| {step} |', doc, path)


if __name__ == '__main__':
    unittest.main()
