# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5pcgl.39 (docs/RUNTIME_39.md): fork 0115 - Wine patch 1267: a web address a game opens through
`rundll32.exe url.dll,FileProtocolHandler` (Unity's Application.OpenURL), `explorer.exe <address>` or `cmd /c start "" <address>`
goes to the title's QR code the way Wine 1084's winebrowser.exe address does (wine/ps5/url/pw_url_cmd.h); fork 0116 - the
title's `PW_WINE64 120hz status` line (VideoOut's output and resolution status, read only, only when 120 Hz is wanted);
fork 0117 (task T) - the profile's triggers rest in the in-game menu, a pad that comes back gets them and the light bar
again, a game's own light bar is its own (PwLightOwner); fork 0118 (task H) - Wine 1280-1281: the in-game menu switches
the first player's controller (Xbox / DualSense / DualShock 4) while the game runs; fork 0119 (task D) - Wine 1290-1292:
Denuvo's direct system calls through kstuff-ng's Syscall User Dispatch (PW_SUD=1, port of PC5), the eight NT calls off
the kernel's empty table slots (1291, for every game), a game's CPU cores (PW_CPU_CORES). The title and Wine's ntdll
(Unix and PE), wow64, xinput1_3 change; RADV, DXVK, VKD3D-Proton and the prefix content do not (the template is .38's
content under the new version). The package and release classes run once they are built."""
import hashlib
import json
import re
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
OUT = ROOT / '.toolchain/runtime'
FORK = ROOT / '.local/fork'
VERSION, PREVIOUS = '0.2.0-ps5pcgl.39', '0.2.0-ps5pcgl.38'
# .38's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('a0c88f9c43b473391dcab1b3f4559459a413d21ba7cb6ead1e33b27f1d30ddec', 'fcc041be66f707cba6abbbc4875e1eceb068789e')
CHILD = 'd9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5'   # pw_child.elf, unchanged since .36
PREVIOUS_TEMPLATE = '00d148e19228797b4bc39efb6eb0bc9bf4b174d6879673ddb01a2a9711cfb28a'
SAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined']
P0115 = '0115-ps5pcgl-a-web-address-a-game-opens-through-rundll32-.patch'
P0116 = '0116-ps5pcgl-the-120hz-line-shows-the-output-s-resolution.patch'
P0117 = '0117-ps5pcgl-the-profile-s-triggers-rest-while-the-in-gam.patch'
P0118 = '0118-ps5pcgl-keep-crash-helpers-from-taking-over-the-game.patch'
P0119 = '0119-ps5pcgl-show-game-preparation-and-stalls-on-the-Vide.patch'
P0120 = '0120-ps5pcgl-index-Windows-directory-listings-across-the-.patch'
P0121 = '0121-ps5pcgl-keep-the-CJK-system-font-fallback-when-the-g.patch'
P0122 = '0122-ps5pcgl-Denuvo-s-direct-system-calls-through-kstuff-.patch'
NEW = [P0115, P0116, P0117, P0118, P0119, P0120, P0121, P0122]
W1268 = 'wine/patches/1268-ntdll-ps5-index-visible-names-when-merging-directory-layers.patch'
W1269 = 'wine/patches/1269-win32u-ps5-retain-the-template-font-link-across-codepage-changes.patch'
W1270 = 'wine/patches/1270-ntdll-ps5-complete-crash-helpers-before-launcher-hand-off.patch'
W1290 = 'wine/patches/1290-ntdll-ps5-kstuff-ng-syscall-user-dispatch-for-a-game-that-asks-for-it.patch'
W1291 = 'wine/patches/1291-ntdll-ps5-nt-system-calls-off-the-table-slots-kstuff-ng-does-not-dispatch.patch'
W1292 = 'wine/patches/1292-ntdll-ps5-a-game-s-cpu-cores-option-pw-cpu-cores.patch'
W1267 = 'wine/patches/1267-ntdll-ps5-a-web-address-opened-through-rundll32-explorer-or-cmd-goes-to-the-title-too.patch'
FILES = {P0115: ['Makefile', 'tests/test_build_wine_ps5.py', 'tests/test_pw_url_cmd.c', 'tools/build_host_wine.sh', 'tools/build_wine_ps5.sh', W1267, 'wine/ps5/url/pw_url_cmd.h'],
         P0116: ['Makefile', 'native/pw_videoout_ps5.c', 'native/pw_videoout_ps5.h', 'native/pw_videoout_status.h',
                 'native/wine64_main.c', 'tests/test_pw_videoout_status.c'],
         P0117: ['native/pw_wine_display.c', 'native/pw_wine_display.h', 'native/wine64_main.c', 'tests/test_pw_wine_display.c'],
         P0118: ['Makefile', 'tests/test_build_wine_ps5.py', 'tests/test_pw_handoff_helper.c', 'tools/build_host_wine.sh',
                 'tools/build_wine_ps5.sh', W1270, 'wine/ps5/ntdll/pw_handoff_helper.h'],
         P0119: ['native/pw_stall.c', 'native/pw_stall.h', 'native/wine64_main.c', 'tests/test_pw_stall.c'],
         P0120: ['Makefile', 'tests/test_build_wine_ps5.py', 'tests/test_pw_dir_name_index.c', 'tools/build_host_wine.sh',
                 'tools/build_wine_ps5.sh', W1268, 'wine/ps5/files/pw_dir_name_index.h'],
         P0121: [W1269],
         P0122: ['Makefile', 'tests/test_build_wine_ps5.py', 'tests/test_pw_sud.c', 'tools/build_host_wine.sh', 'tools/build_wine_ps5.sh',
                 W1290, W1291, W1292, 'wine/ps5/sud/pw_sud.h']}
# Final round-six integration pins (2026-12-15/16): title eboot.bin + build id, in-title host pw.bin, template zip, in-title package zip.
# Wine was built once in round six. Earlier rounds built Wine twice per round with identical output.
TITLE_EBOOT, TITLE_BUILD_ID = '7b94ff02f378bb9d717f41678974f78b98076a3350e87df48f9d078093cf6a7a', '2674570f299a228ea31a86db59fb2c20e05fc822'
PW_BIN = '3b6f18e4b20f0a6590464ea20711e9ae7f31599d10da3362053e0f3beccc2c50'
TEMPLATE_ZIP = '61054e2735771d800c64f549012422f76ac08ea3b1bd5a0b97c6ec3ae4e93de9'
PACKAGE_ZIP = 'f2a48e05fd3201d94af6dc2edc255e108597b89903be3face84728f017f1eed5'


def lock() -> dict:
    return json.loads(LOCK.read_text())


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def parts(text: str) -> dict:
    return {part.split()[2][2:]: part for part in re.split(r'(?m)^(?=diff --git )', text)[1:]}


def added(text: str, path: str) -> str:
    return '\n'.join(line[1:] for line in parts(text)[path].split('\n') if line.startswith('+') and not line.startswith('+++'))


def patch(name: str) -> str:
    return (PATCHES / name).read_text()


class Runtime39Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], CHILD)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_patches_pinned(self):
        fork = lock()['fork']
        for name, files in FILES.items():
            entry = next(p for p in fork['patches'] if p['file'] == name)
            self.assertEqual((entry['sha256'], entry['capabilities']), (sha256(PATCHES / name), []), name)
            self.assertIn('PS5 PC Game Launcher (sysophelper)', entry['origin'])
            text = patch(name)
            self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
            self.assertEqual(sorted(parts(text)), sorted(files), name)

    def test_series_order(self):
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        self.assertEqual([p['file'] for p in lock()['fork']['patches']], names)
        self.assertEqual(names[113:121], NEW)   # 0001..0114 less the gap 0009, then this release's eight
        self.assertTrue(all(n > P0122 for n in names[121:]))

    def test_wine_series_and_modules(self):
        """Wine 1267-1270, 1290-1292: seven more Wine patches; ntdll (Unix and PE: 1267, 1268, 1270, 1290-1292), wow64 (1291)
        and win32u.prx (1269) change, .38's in previous; xinput, dinput and RADV's libvulkan.prx stay (no H in .39)."""
        wine = lock()['wine_ps5']
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS],
                         {'patches': 281, 'sha256': '401d003b9f38d498385f5253b294de108837205aae3967d4dffa308bd59c999e'})
        if lock()['fork']['runtime_version'] != VERSION:
            return
        self.assertEqual((wine['wine_series']['patches'], wine['wine_series']['sha256']),
                         (288, '1c7cd8103bcdc1aa0eb66f17eab661f0bb89d9de9d7b116a63eada9381ded557'))
        for number in ('1267 ', '1268-1270 ', '1290-1292 '):
            self.assertTrue(any(a.startswith(number) for a in wine['wine_series']['added']), number)
        self.assertFalse(any(a.startswith('1280') for a in wine['wine_series']['added']))
        previous = wine['previous_modules_sha256'][PREVIOUS]
        self.assertEqual(sorted(previous), sorted(['x86_64-unix/ntdll.prx', 'x86_64-unix/ntdll.prx.elf', 'x86_64-unix/win32u.prx',
                                                   'x86_64-windows/ntdll.dll', 'i386-windows/ntdll.dll', 'x86_64-windows/wow64.dll']))
        for module in previous:
            self.assertRegex(previous[module], '^[0-9a-f]{64}$')
            self.assertNotEqual(wine['modules_sha256'][module], previous[module], module)
        self.assertEqual(previous['x86_64-unix/win32u.prx'], '4033ea1dfbdf581c5096806cfeb78c457034077e9662eaf24db870a1c503969d')
        self.assertNotIn('x86_64-windows/sechost.dll', wine['ship'])

class Patch0115(unittest.TestCase):
    """Unity's Application.OpenURL (Art of Rally, 112 Operator): rundll32 url.dll,FileProtocolHandler - process creation was
    refused and url summary counted taken=0."""
    def test_wine_1267(self):
        text = patch(P0115)
        wine = added(text, W1267)
        for needle in ('From: sysophelper <sysophelper@gmail.com>', 'Subject: [PATCH] ntdll: PS5:', 'a/dlls/ntdll/unix/process.c',
                       '+#include "pw_url_cmd.h"', '+    if (!(program = pw_url_cmd_program( image ))) return 0;',
                       '+        rc = pw_url_cmd_address( program, command, url, sizeof(url) );',
                       '+    if (params->CommandLine.Length / sizeof(WCHAR) >= sizeof(command) / 3) rc = -1;',
                       'a web address went to the title, as a program that started', 'Nothing changes off the console.'):
            self.assertIn(needle, wine, needle)
        # the address goes the 1084 way (the sink's rule and counters), never into a log for the new programs
        self.assertIn('if ((rc = pw_wine_open_url( url )))', wine)
        self.assertNotRegex(wine, r'fprintf\( stderr, "wine-ps5: %s: [^"]*%s[^"]*", word, (url|command)')
        # every refused start: one constant line, the program's word and a reason number (review of .39)
        self.assertIn('+        fprintf( stderr, "wine-ps5: %s: a start refused, reason %d\\n", ps5_word, ps5_why );', wine)

    def test_rules_and_staging(self):
        text = patch(P0115)
        rules = added(text, 'wine/ps5/url/pw_url_cmd.h')
        for needle in ('#include "pw_url.h"', 'enum { PW_URL_CMD_LINE_BYTES = 4096 };', '"fileprotocolhandler"', '"openurlw"',
                       '"shellexec_rundll"', 'static inline int pw_url_cmd_web(', 'pw_url_cmd_schemed('):
            self.assertIn(needle, rules, needle)
        build = added(text, 'tools/build_wine_ps5.sh')
        self.assertIn('cp "$root/wine/ps5/url/pw_url_cmd.h" "$tree/dlls/ntdll/unix/pw_url_cmd.h"', build)
        self.assertIn('cp "$root/wine/ps5/url/pw_url.h" "$tree/dlls/ntdll/unix/pw_url.h"', build)
        self.assertIn('"$root/wine/ps5/url/pw_url.h" "$root/wine/ps5/url/pw_url_cmd.h"; } |', build)   # the reconfigure stamp
        # the host Wine build stages the same headers (fork tests/test_build_host_wine_staging.py, run by test_runtime23)
        self.assertIn('url/pw_url.h:dlls/ntdll/unix url/pw_url_cmd.h:dlls/ntdll/unix', added(text, 'tools/build_host_wine.sh'))
        test = added(text, 'tests/test_pw_url_cmd.c')
        for needle in ('"javascript:alert(1)"', '"file:///C:/windows/win.ini"', 'url.dll,FileProtocolHandler', 'ShellExec_RunDLL',
                       'cmd /c start \\"\\" ', '/affinity 0x3 /node 1 /machine amd64 '):
            self.assertIn(needle, test, needle)
        self.assertIn('test_pw_url_cmd', added(text, 'Makefile'))
        script = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        self.assertIn('test_pw_children_log test_pw_url_cmd test_pw_handoff_helper test_pw_dir_name_index test_pw_sud; do', script)
        self.assertIn("^fileprotocolhandler$", script)


class Patch0116(unittest.TestCase):
    """Review of .39: GetResolutionStatus reports 3840x2160 at every console resolution, so the 120hz status line logs
    both calls' return codes and refresh rates - read only, only when 120 Hz is wanted."""
    def test_status_only_when_wanted(self):
        text = patch(P0116)
        code = added(text, 'native/pw_videoout_ps5.c')
        for needle in ('extern int sceVideoOutGetOutputStatus(int32_t,void *);',
                       'extern int sceVideoOutGetResolutionStatus(int32_t,void *);',
                       'uint64_t out[PW_VIDEOOUT_STATUS_BYTES/8],res[PW_VIDEOOUT_STATUS_BYTES/8];',
                       'memset(out,0,sizeof(out));memset(res,0,sizeof(res));'):
            self.assertIn(needle, code, needle)
        status = added(text, 'native/pw_videoout_status.h')
        for needle in ('PW_VIDEOOUT_STATUS_BYTES = 64', 's->res_refresh=pw_videoout_status_u64(res,16);',
                       's->out_refresh=pw_videoout_status_u64(out,8);', '"out_rc=0x%08x out_resolution=%u out_refresh=%llu'):
            self.assertIn(needle, status, needle)
        main = added(text, 'native/wine64_main.c')
        self.assertIn('if (asked && video_status == PW_OK) {', main)
        self.assertIn('PS5LOG_LOG("PW_WINE64 120hz status %s", line);', main)
        self.assertNotIn('display=', main)
        self.assertIn('test_pw_videoout_status', added(text, 'Makefile'))
        self.assertIn('test_pw_url test_pw_videoout_status test_pw_perf_hud', (ROOT / 'docker/runtime/build-title.sh').read_text())


class Patch0117(unittest.TestCase):
    """Task T: the profile's trigger effect rests in the in-game menu and comes back after it and with a pad that comes back;
    a DualSense/PlayStation-mode game that writes a light bar owns it (user decision 2026-12-15) - title only."""
    def test_title(self):
        text = patch(P0117)
        self.assertNotIn('wine/patches/', text)
        header = added(text, 'native/pw_wine_display.h')
        for needle in ('int pw_trigger_extras_pause(PwTriggerExtras *extras, int paused, PwPadPs5Trigger out[2]);',
                       'int pw_trigger_extras_again(PwTriggerExtras *extras, PwPadPs5Trigger out[2]);',
                       'int pw_pad_extras_back(int *last, int state);',
                       'enum { PW_LIGHT_KEEP = 0, PW_LIGHT_PROFILE = 1, PW_LIGHT_GAME = 2 };',
                       'int pw_light_owner_back(const PwLightOwner *owner, uint8_t rgb[3]);'):
            self.assertIn(needle, header, needle)
        main = added(text, 'native/wine64_main.c')
        self.assertIn('PS5LOG_LOG("PW_WINE64 light_bar=set status=%s rc=%d", pw_result_name(light), pad.light_rc);', main)
        self.assertIn('"PW_WINE64 pad extras backs=%u menu_pauses=%u game_light=%u"', main)
        self.assertIn('pw_trigger_extras_pause(&trigger_extras, overlay.open, triggers)', main)
        self.assertNotRegex(main, r'PW_WINE64 light_bar=%02x')   # the colour is never logged since .39
        tests = added(text, 'tests/test_pw_wine_display.c')
        self.assertIn('test_trigger_extras_menu_and_back', tests)
        self.assertIn('test_light_owner', tests)
        # project side: the .5 contract test looks for the prefix only (.38's colour and .39's "set")
        self.assertIn("b'PW_WINE64 light_bar='", (ROOT / 'tests/test_runtime05_pad.py').read_text())


class Patch0118(unittest.TestCase):
    """Task HP (Detroit: Become Human): a crash reporter or diagnostic helper the game starts is completed with pseudo handles
    (Wine 1270, numbered after CJK's 1268/1269) instead of being taken as a launcher hand-off that replaces the game."""
    def test_wine_1270(self):
        text = patch(P0118)
        self.assertIn('(Wine patch 1270)', text.split('\n---\n')[0].replace('\n ', ' '))
        wine = added(text, W1270)
        for needle in ('From: sysophelper <sysophelper@gmail.com>', 'Subject: [PATCH] ntdll: PS5: complete crash helpers before launcher hand-off',
                       '+#include "pw_handoff_helper.h"',
                       '+    ps5_helper = pw_handoff_helper( params->ImagePathName.Buffer, params->ImagePathName.Length / sizeof(WCHAR) );',
                       '"wine-ps5: helper: count=%u\\n"'):
            self.assertIn(needle, wine, needle)
        self.assertIn('static inline int pw_handoff_helper( const uint16_t *path, size_t len )', added(text, 'wine/ps5/ntdll/pw_handoff_helper.h'))
        self.assertIn('cp "$root/wine/ps5/ntdll/pw_handoff_helper.h" "$tree/dlls/ntdll/unix/pw_handoff_helper.h"', added(text, 'tools/build_wine_ps5.sh'))
        self.assertIn('ntdll/pw_handoff_helper.h:dlls/ntdll/unix', added(text, 'tools/build_host_wine.sh'))
        self.assertIn('test_pw_handoff_helper', added(text, 'Makefile'))
        script = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        self.assertIn("grep -x 'wine-ps5: helper: count=%u'", script)
        self.assertIn('test_pw_handoff_helper', script)


class Patch0119(unittest.TestCase):
    """Task OV: the VideoOut cursor shows "Przygotowywanie gry {time}" until the game presents, and "Gra nie odpowiada" with
    an Options hold to close it when a started game stops presenting - title only (PW_STALL_OVERLAY=0 turns it off)."""
    def test_title(self):
        text = patch(P0119)
        self.assertNotIn('wine/patches/', text)
        header = added(text, 'native/pw_stall.h')
        for needle in ('static inline unsigned pw_stall_present_tick(PwStall *stall, uint64_t now_ns, int gdi_frame, int swapchain_frame,',
                       'static inline int pw_stall_close_tick(PwStallClose *close, uint64_t now_ns, int frozen, int down, int pressed)',
                       'int pw_stall_polish(const char *menu_title, const PwStallCursorText *text, const char *locale);'):
            self.assertIn(needle, header, needle)
        main = added(text, 'native/wine64_main.c')
        self.assertIn('startup_env(&config, "PW_STALL_OVERLAY")', main)
        self.assertIn('PS5LOG_LOG("PW_WINE64 stall cursor on=%s rc=%d", vk ? "vulkan" : "title", rc);', main)
        self.assertIn('"Przygotowywanie gry', added(text, 'native/pw_stall.c'))


class Patch0120And0121(unittest.TestCase):
    """Task CJK: Wine 1268 indexes the names already seen when a listing merges the prefix with its base layers (was a
    quadratic scan); Wine 1269 keeps the template's PS5Fallback font link when a game's locale rewrites the system links;
    the template ships Noto Sans CJK SC with prefix-cjk.reg."""
    def test_wine_1268_1269(self):
        a, b = patch(P0120), patch(P0121)
        w1268, w1269 = added(a, W1268), added(b, W1269)
        self.assertIn('Subject: [PATCH] ntdll: PS5: index visible names when merging directory layers', w1268)
        self.assertIn('+#include "pw_dir_name_index.h"', w1268)
        self.assertIn('Subject: [PATCH] win32u: PS5: retain the template font link across codepage', w1269)
        self.assertIn('PS5Fallback', w1269)
        self.assertIn('files/pw_dir_name_index.h:dlls/ntdll/unix', added(a, 'tools/build_host_wine.sh'))
        self.assertIn('test_pw_dir_name_index', added(a, 'Makefile'))
        self.assertNotIn('PUBLICATION_ALLOWLIST.txt', a + b)   # upstream's list; its hunks did not apply in the Wine order

    def test_template_font(self):
        comp = lock()['components']['cjk_fonts']
        self.assertEqual(comp['font']['sha256'], '2c76254f6fc379fddfce0a7e84fb5385bb135d3e399294f6eeb6680d0365b74b')
        self.assertEqual(comp['license_file']['sha256'], '6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2')
        reg = ROOT / 'docker/runtime/prefix-cjk.reg'
        self.assertEqual(sha256(reg), comp['files_in_repo'][0]['sha256'])
        self.assertIn('prefix-cjk.reg', lock()['build']['template']['registries'])


class Patch0122(unittest.TestCase):
    """Task D (EXPERIMENTAL, behind PW_SUD=1): Denuvo's direct system calls through kstuff-ng's Syscall User Dispatch (Wine 1290, PW_SUD=1, port of PC5
    1058 + 1069), the eight NT calls off the kernel's empty slots (Wine 1291, PC5 1064/1072/1075/1083 - for every game, kept
    by the user's decision 2026-12-15), a game's CPU cores (Wine 1292, PW_CPU_CORES)."""
    def test_wine_1290_1292(self):
        text = patch(P0122)
        w1290, w1291, w1292 = added(text, W1290), added(text, W1291), added(text, W1292)
        self.assertIn('From: youss17x', w1290)          # ported: the original author kept
        self.assertIn('From: youss17x', w1291)
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', w1292)
        for wine, number in ((w1290, 1290), (w1291, 1291)):
            self.assertIn(f'Ported to PS5 PC Game Launcher as Wine patch {number} from PC5 (bornaradusin/PC5', wine)
            self.assertIn('LGPL-2.1-or-later', wine)
        self.assertIn('if (!pw_sud_wanted( getenv( "PW_SUD" ) )) return;', w1290)
        self.assertIn('wine-ps5: sud: asked, kstuff-ng with SUD answered the probe; libkernel code %#lx bytes', w1290)
        self.assertIn('ntsyscalls.h', w1291)
        self.assertIn('long cores = pw_cpu_cores_value( getenv( "PW_CPU_CORES" ) );', w1292)

    def test_rules_and_staging(self):
        text = patch(P0122)
        rules = added(text, 'wine/ps5/sud/pw_sud.h')
        for needle in ('static inline int pw_sud_wanted(', 'static inline int pw_sud_present(', 'static inline int pw_sud_route(',
                       'static inline int pw_sud_null_slot(', 'static inline long pw_cpu_cores_value('):
            self.assertIn(needle, rules, needle)
        build = added(text, 'tools/build_wine_ps5.sh')
        self.assertIn('cp "$root/wine/ps5/sud/pw_sud.h" "$tree/dlls/ntdll/unix/pw_sud.h"', build)
        self.assertIn('"$root/wine/ps5/sud/pw_sud.h"; } |', build)   # the reconfigure stamp
        self.assertIn('sud/pw_sud.h:dlls/ntdll/unix', added(text, 'tools/build_host_wine.sh'))
        self.assertIn('test_pw_sud', added(text, 'Makefile'))
        script = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        self.assertIn("^PW_SUD$|^PW_CPU_CORES$", script)
        self.assertIn('test_pw_dir_name_index test_pw_sud; do', script)


@unittest.skipUnless((FORK / '.git').exists() and (FORK / 'Makefile').is_file(), 'no fork tree (.local/fork)')
class ForkHostTests(unittest.TestCase):
    """The fork's host tests of 0115-0122, from the fork tree at the pinned build's commit, with ASan/UBSan."""
    def test_host(self):
        head = subprocess.run(['git', '-C', str(FORK), 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
        build_id = lock()['fork']['eboot_build_id']
        if lock()['fork']['runtime_version'] != VERSION or not build_id or head != build_id:
            self.skipTest('the fork tree is not at the pinned build of .39')
        with tempfile.TemporaryDirectory() as tmp:
            for test in ('test_pw_url_cmd', 'test_pw_url', 'test_pw_wine_sink', 'test_pw_videoout_status', 'test_pw_wine_display',
                         'test_pw_handoff_helper', 'test_pw_stall', 'test_pw_dir_name_index', 'test_pw_sud'):
                subprocess.run(['make', '-s', '-C', str(FORK), f'BUILD={tmp}', 'CC=/usr/bin/clang',
                                'CFLAGS=-O1 -g -std=c11 -Wall -Wextra -Werror -fno-omit-frame-pointer ' + ' '.join(SAN),
                                f'{tmp}/{test}'], check=True, timeout=600, capture_output=True)
                out = subprocess.run([f'{tmp}/{test}'], capture_output=True, text=True, timeout=120)
                self.assertEqual(out.returncode, 0, (test, out.stdout, out.stderr[-2000:]))


class Runtime39Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_39.md', 'docs/en/RUNTIME_39.md'):
            text = (ROOT / path).read_text()
            for needle in ('0115', '0116', '1267', 'FileProtocolHandler', 'explorer.exe', 'pw_url_cmd.h', '120hz status', 'attribute3', 'a start refused, reason',
                           '0x80290016', f'UPSTREAM-{PREVIOUS}.json', PREVIOUS_EBOOT[0], 'RUNTIME_38.md'):
                self.assertIn(needle, text, (path, needle))
            self.assertNotIn('_VERIFICATION.md](', text, path)   # the verification notes are private
            for needle in (TITLE_EBOOT, TITLE_BUILD_ID, PW_BIN, TEMPLATE_ZIP, PACKAGE_ZIP):
                if needle:
                    self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_39.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_39.md').read_text())


def app_pins_this() -> bool:
    return f'#define RUNTIME_PIN_VERSION "{VERSION}"' in (ROOT / 'src/runtime_pin_data.h').read_text()


class Runtime39Pins(unittest.TestCase):
    """Source only: the app pins .39 with the template asset (or a later release, .39 in the lock's previous ones)."""
    def test_app_pins_the_release(self):
        if not app_pins_this():
            self.assertIn(VERSION, lock()['fork']['previous_runtime_versions'])
            return
        pin = (ROOT / 'src/runtime_pin_data.h').read_text()
        self.assertIn(f'#define RUNTIME_PIN_TEMPLATE_ZIP "ps5pcgl-template-{VERSION}.zip"', pin)
        self.assertIn('#define RUNTIME_PIN_MANIFEST "ps5pcgl-runtime.json"', pin)
        self.assertRegex(pin, r'#define RUNTIME_PIN_TEMPLATE_ZIP_SHA256 "[0-9a-f]{64}"')
        self.assertRegex(pin, r'#define RUNTIME_PIN_ZIP_SHA256 "[0-9a-f]{64}"')
        self.assertIn(f'#define PS5PCGL_PRIVATE_RUNTIME_VERSION "{VERSION}"', (ROOT / 'src/runtime_prospero.h').read_text())


PACKAGE = OUT / f'package/{VERSION}-in-title'
RELEASE = ROOT / f'dist/release/runtime-{VERSION}'
TEMPLATE_BUILD = OUT / f'template-build/ps5pcgl-template-{VERSION}.zip'
PACKAGED = (PACKAGE / 'package.json').is_file() and bool(PACKAGE_ZIP)
RELEASED = (RELEASE / 'release.json').is_file() and bool(PW_BIN)


class Runtime39Package(unittest.TestCase):
    """The in-title package and its release (publish, local): the runtime zip without pw.bin and the prefix template as its
    own asset, both in SHA256SUMS, release.json and the app's pin. Each check runs once its artifacts are there."""
    @unittest.skipUnless(PACKAGED, f'package {VERSION} (in-title) not built')
    def test_lock_copy(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())   # the rollback handle
        fork = copy['fork']
        self.assertEqual(fork['runtime_version'], VERSION)
        self.assertEqual((fork['eboot_sha256'], fork['eboot_build_id'], fork['child_loader_sha256']),
                         (TITLE_EBOOT, TITLE_BUILD_ID, CHILD))
        self.assertEqual(copy['build']['template']['zip_sha256'], TEMPLATE_ZIP)
        self.assertEqual([p['file'] for p in fork['patches']][-8:], NEW)

    @unittest.skipUnless(PACKAGED, f'package {VERSION} (in-title) not built')
    def test_in_title_package(self):
        package = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual((package['version'], package['layout'], package['host_dir']), (VERSION, 'in-title', f'pw-{VERSION}'))
        self.assertEqual(sha256(PACKAGE / package['zip']), package['zip_sha256'])
        self.assertEqual((package['eboot_sha256'], package['zip_sha256']), (PW_BIN, PACKAGE_ZIP))
        self.assertEqual(package['template_version'], VERSION)

    @unittest.skipUnless(RELEASED and TEMPLATE_BUILD.is_file(), f'release {VERSION} not published locally')
    def test_release_with_the_template_asset(self):
        info = json.loads((RELEASE / 'release.json').read_text())
        self.assertEqual((info['version'], info['tag']), (VERSION, f'runtime-{VERSION}'))
        self.assertEqual((info['pw_bin_sha256'], sha256(RELEASE / 'pw.bin')), (PW_BIN, PW_BIN))
        self.assertEqual(sha256(TEMPLATE_BUILD), TEMPLATE_ZIP)
        self.assertEqual((info['zip'], info['template_zip']), (f'ps5pcgl-runtime-{VERSION}.zip', f'ps5pcgl-template-{VERSION}.zip'))
        self.assertEqual(info['manifest'], 'ps5pcgl-runtime.json')
        self.assertEqual(sha256(RELEASE / 'ps5pcgl-runtime.json'), info['manifest_sha256'])
        self.assertEqual(json.loads((RELEASE / 'ps5pcgl-runtime.json').read_text())['version'], VERSION)
        with zipfile.ZipFile(RELEASE / info['zip']) as z:
            names = z.namelist()
            self.assertIn(f'pw-{VERSION}/ps5pcgl-runtime.json', names)
            self.assertFalse([n for n in names if n.endswith('/pw.bin')])
        sums = dict(reversed(line.split('  ', 1)) for line in (RELEASE / 'SHA256SUMS').read_text().splitlines() if line)
        for name, key in ((info['zip'], 'zip_sha256'), (info['template_zip'], 'template_zip_sha256')):
            self.assertEqual(sha256(RELEASE / name), info[key], name)
            self.assertEqual(sums[name], info[key], name)
        self.assertEqual((RELEASE / info['template_zip']).stat().st_size, info['template_zip_size'])
        self.assertEqual(info['template_entries'], info['template_files'] + 1)
        with zipfile.ZipFile(RELEASE / info['template_zip']) as z:
            self.assertTrue(all(n.startswith(f'runtime/template/{VERSION}/') for n in z.namelist()))
        if not app_pins_this():
            return
        pin = (ROOT / 'src/runtime_pin_data.h').read_text()
        for line in (f'#define RUNTIME_PIN_VERSION "{VERSION}"', f'#define RUNTIME_PIN_ZIP_SHA256 "{info["zip_sha256"]}"',
                     f'#define RUNTIME_PIN_TEMPLATE_ZIP "{info["template_zip"]}"',
                     f'#define RUNTIME_PIN_TEMPLATE_ZIP_SIZE {info["template_zip_size"]}ull',
                     f'#define RUNTIME_PIN_TEMPLATE_ZIP_SHA256 "{info["template_zip_sha256"]}"',
                     f'#define RUNTIME_PIN_TEMPLATE_MANIFEST_SHA256 "{info["template_manifest_sha256"]}"',
                     f'#define RUNTIME_PIN_TEMPLATE_ENTRIES {info["template_entries"]}u',
                     f'#define RUNTIME_PIN_TEMPLATE_FILES {info["template_files"]}u'):
            self.assertIn(line, pin)


    @unittest.skipUnless(RELEASED, f'release {VERSION} not published locally (runtime_build.py publish)')
    def test_from_scratch_on_the_host(self):
        """An empty data folder -> the app's runtime_fetch downloads this release's runtime AND template assets (a local fake
        GitHub serving the real zips) -> the runtime check passes (full digests) -> a game's prefix is prepared from the
        installed template (game_launch stage 7)."""
        import tests.test_runtime_fetch as t
        info = json.loads((RELEASE / 'release.json').read_text())
        base = f'/sysophelper-droid/ps5pcgl/releases/download/runtime-{VERSION}/'
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            source, archive = t.network_deps.build(host=True)
            exe = work / 'h'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *SAN,
                            '-DRELEASE_FETCH_TEST=1', '-DRUNTIME_FETCH_TEST=1', '-DAPP_PATHS_TEST=1',
                            f'-DPS5PCGL_PRIVATE_RUNTIME_VERSION="{VERSION}"', '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                            '-DMBEDTLS_CONFIG_FILE="tls_config.h"', str(ROOT / 'tests/runtime_fetch_harness.c'),
                            *[str(ROOT / 'src' / f) for f in t.SOURCES], str(archive), '-o', str(exe)], check=True, timeout=600)
            pin = work / 'pin.txt'
            pin.write_text(''.join(f'{k}={info[k]}\n' for k in (
                'version', 'zip', 'zip_sha256', 'manifest_sha256', 'gbe', 'gbe_sha256', 'zip_size', 'unpacked', 'entries', 'files',
                'template_zip', 'template_zip_sha256', 'template_manifest_sha256', 'template_zip_size', 'template_unpacked',
                'template_entries', 'template_files')))
            s = t.FakeGitHub()
            try:
                s.routes[base + info['zip']] = dict(kind='redirect', to=f'https://release-assets.githubusercontent.com{t.CDN}')
                s.routes[t.CDN] = dict(kind='data', body=(RELEASE / info['zip']).read_bytes())
                s.routes[base + info['template_zip']] = dict(kind='redirect',
                                                             to=f'https://release-assets.githubusercontent.com{t.TEMPLATE_CDN}')
                s.routes[t.TEMPLATE_CDN] = dict(kind='data', body=(RELEASE / info['template_zip']).read_bytes())
                data = work / 'ps5pcgamelauncher'

                def h(*a):
                    r = subprocess.run([str(exe), *map(str, a)], capture_output=True, text=True, env=t.ENV, timeout=3600)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-4000:])
                    lines = [json.loads(x) for x in r.stdout.splitlines()]
                    self.assertEqual(lines[-1], {'memory_current': 0})
                    return lines[0]
                st = h('status', data, pin, 0)
                self.assertEqual((st['state'], st['runtime_state'], st['template_state']), (1, 1, 1), st)
                r = h('fetch', '127.0.0.1', s.port, data, pin, 0)
                self.assertEqual((r['rc'], r['stage'], r['parts']), (0, 8, 3), r)
                self.assertEqual(r['extracted'], info['entries'] + info['template_entries'], r)
                st = h('status', data, pin, 1)
                self.assertEqual((st['state'], st['template_bad'], st['gbe_ok']), (0, 0, 1), st)
                p = h('prefix', data, pin, work / 'prefixes/steam-1')
                self.assertEqual((p['found'], p['rc'], p['files']), (1, 0, info['template_files']), p)
                self.assertTrue(p['template'].endswith(f'/runtime/template/{VERSION}'), p)
                self.assertEqual(sorted({q[0] for q in s.requests if q[0].startswith(base)}),
                                 sorted([base + info['zip'], base + info['template_zip']]))
            finally:
                s.close()


if __name__ == '__main__':
    unittest.main()
