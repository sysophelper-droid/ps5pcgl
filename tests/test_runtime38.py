# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5pcgl.38 (docs/RUNTIME_38.md): fork 0111 - a web address closed before its QR code reached the cursor no
longer leaves the older address's QR code up (the .37 verification's edge case, pw_url_cursor_*); fork 0112 - the on-screen
keyboard's Polish layer (ą ć ę ł ń ó ś ź ż as characters: PW_WINE_INPUT_CHAR in ntdll's sink, Wine patch 1261 sends it as
KEYEVENTF_UNICODE; the keyboard page on VideoOut's cursor for every renderer, the 5x7 font's Polish letters); fork 0113 - Wine
patch 1266 (task N4): with PW_PS5_HIGH_RESERVE_SHIFT=1 fixed reservations beyond the title's address space are moved by one
offset (Death Stranding). The title, ntdll.prx and win32u.prx change; RADV, DXVK, VKD3D-Proton and the prefix content do not
(the template is .37's content under the new version). The package and release classes run once they are built."""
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
VERSION, PREVIOUS = '0.2.0-ps5pcgl.38', '0.2.0-ps5pcgl.37'
# .37's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('54c606a8defa111ac006259ecef12dfeae6af5bca3a8e9df8b234f004c81c818', '218102cfc339afbc62f5dfb80031c619e660f3f7')
CHILD = 'd9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5'   # pw_child.elf, unchanged since .36
PREVIOUS_TEMPLATE = 'c819845ac1fcc016c90bb394e7c694072bb5facf84ab5e7d0dcab01303a23386'
SAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined']
P0111 = '0111-ps5pcgl-a-web-address-closed-before-its-QR-code-reac.patch'
P0112 = '0112-ps5pcgl-the-on-screen-keyboard-s-Polish-layer-types-.patch'
P0113 = '0113-ps5pcgl-on-request-fixed-reservations-beyond-the-tit.patch'
P0114 = '0114-ps5pcgl-the-keyboard-page-keeps-the-pad-through-its-.patch'
W1262 = 'wine/patches/1262-win32u-ps5-a-character-from-the-on-screen-keyboard-is-one-input-record.patch'
W1261 = 'wine/patches/1261-win32u-ps5-a-character-from-the-on-screen-keyboard-reaches-the-game.patch'
W1266 = ('wine/patches/1266-ntdll-ps5-on-request-fixed-reservations-beyond-the-title-s-address-space-are-moved-by-one-'
         'offset.patch')
FILES = {P0111: ['native/pw_url_overlay.c', 'native/pw_url_overlay.h', 'native/wine64_main.c', 'tests/test_pw_url.c'],
         P0112: ['native/pw_overlay.c', 'native/pw_overlay.h', 'native/pw_perf_hud.c', 'native/pw_perf_hud.h', 'native/wine64_main.c',
                 'tests/test_pw_overlay.c', 'tests/test_pw_perf_hud.c', 'tests/test_pw_wine_sink.c', W1261,
                 'wine/ps5/pw_wine_sink.c', 'wine/ps5/pw_wine_sink.h'],
         P0113: ['tests/test_pw_wine_vm.c', W1266, 'wine/ps5/memory/pw_wine_vm.h'],
         P0114: ['native/pw_overlay.c', 'native/pw_overlay.h', 'native/pw_url_overlay.c', 'native/pw_url_overlay.h',
                 'native/wine64_main.c', 'tests/test_build_wine_ps5.py', 'tests/test_pw_overlay.c', 'tests/test_pw_url.c',
                 'tests/test_pw_wine_sink.c',
                 'tools/build_host_wine.sh', 'tools/build_wine_ps5.sh', W1262, 'wine/ps5/input/pw_wine_char.h', 'wine/ps5/pw_wine_sink.c',
                 'wine/ps5/pw_wine_sink.h']}
# The pins of the single run (2026-12-15): title eboot.bin + build id, in-title host pw.bin, template zip, in-title package zip.
TITLE_EBOOT, TITLE_BUILD_ID = 'a0c88f9c43b473391dcab1b3f4559459a413d21ba7cb6ead1e33b27f1d30ddec', 'fcc041be66f707cba6abbbc4875e1eceb068789e'
PW_BIN = 'b45e44b99854b8ae5d83b3f5734f6b3ebd74e4d140b67c2264ae6f3e7e5abe79'
TEMPLATE_ZIP = '00d148e19228797b4bc39efb6eb0bc9bf4b174d6879673ddb01a2a9711cfb28a'
PACKAGE_ZIP = '9bd5bdda616f4222be5766bcb05c5a4344051924489117d844ad1c0487ddd04e'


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


def wine_patch(fork_patch: str, path: str) -> str:
    """A Wine patch the fork patch adds (as a new file): its text."""
    return added(patch(fork_patch), path)


class Runtime38Lock(unittest.TestCase):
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
            self.assertNotIn('=?UTF-8?', entry['origin'])   # the subject decoded (0112's has Polish letters)
            text = patch(name)
            self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
            self.assertEqual(sorted(parts(text)), sorted(files), name)

    def test_series_order(self):
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        self.assertEqual([p['file'] for p in lock()['fork']['patches']], names)
        self.assertEqual(names[109:113], [P0111, P0112, P0113, P0114])   # 0001..0110 less the gap 0009, then this release's
        self.assertTrue(all(n > P0114 for n in names[113:]))

    def test_wine_series_and_modules(self):
        """Wine 1261-1262 (win32u) and 1266 (ntdll): three more Wine patches; ntdll.prx(.elf) and win32u.prx change, .37's in previous."""
        wine = lock()['wine_ps5']
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS],
                         {'patches': 278, 'sha256': 'cf39b5a3ad611b36c917abdb02fccd1df934c054acff900c60bb178f6678d285'})
        if lock()['fork']['runtime_version'] != VERSION:
            return
        self.assertEqual(wine['wine_series']['patches'], 281)
        self.assertTrue(any(a.startswith('1261, 1262, 1266 ') for a in wine['wine_series']['added']))
        previous = wine['previous_modules_sha256'][PREVIOUS]
        for module in ('x86_64-unix/ntdll.prx', 'x86_64-unix/ntdll.prx.elf', 'x86_64-unix/win32u.prx'):
            self.assertRegex(previous[module], '^[0-9a-f]{64}$')
            self.assertNotEqual(wine['modules_sha256'][module], previous[module], module)


class Patch0111(unittest.TestCase):
    """The .37 verification (round 2): a second address whose QR update was refused (-3) and that closed before the retry
    left the first QR code on the cursor - the new address cleared the flag that asked for the hide."""
    def test_cursor_state(self):
        text = patch(P0111)
        header = added(text, 'native/pw_url_overlay.h')
        for needle in ('typedef struct PwUrlCursorState {', 'void pw_url_cursor_new(PwUrlCursorState *state);',
                       'int pw_url_cursor_step(PwUrlCursorState *state, int visible, int have, int fits, uint64_t now_ns);',
                       'int pw_url_overlay_cursor_fits(const PwUrlOverlay *overlay);'):
            self.assertIn(needle, header, needle)
        code = added(text, 'native/pw_url_overlay.c')
        for needle in ('s->done = 0;   /* up stays', 'if (!visible && s->up) return now >= s->hide_at ? PW_URL_CURSOR_HIDE',
                       'if (!s->up) { s->done = 1; return PW_URL_CURSOR_WAIT; }'):
            self.assertIn(needle, code, needle)
        main = added(text, 'native/wine64_main.c')
        for needle in ('pw_url_cursor_new(&qr_cursor);', 'pw_url_cursor_result(&qr_cursor, step, rc, now,',
                       '"PW_WINE64 url cursor hide rc=%d for=%s"', 'pw_url_cursor_lost(&qr_cursor);'):
            self.assertIn(needle, main, needle)
        part = parts(text)['native/wine64_main.c']
        self.assertIn('-                cursor_shown = screen_shown = 0, cursor_retry = hide_retry = 0;', part)
        test = added(text, 'tests/test_pw_url.c')
        self.assertIn("a second address whose update is refused\n * (-3) and that is closed at once", test)


class Patch0112(unittest.TestCase):
    def test_sink_and_wine_1261(self):
        text = patch(P0112)
        sink = added(text, 'wine/ps5/pw_wine_sink.c')
        self.assertIn('case PW_WINE_INPUT_CHAR:return e->code>0 && e->code<=0xffff && e->down<=1;', sink)
        self.assertIn('PW_WINE_INPUT_CHAR,                 /* PS5 PC Game Launcher 0.2.0-ps5pcgl.38 (Wine patch 1261): 6',
                      added(text, 'wine/ps5/pw_wine_sink.h'))
        wine = wine_patch(P0112, W1261)
        for needle in ('From: sysophelper <sysophelper@gmail.com>', 'Subject: [PATCH] win32u: PS5:', '+        case 6:',
                       '+            if (!event.code || event.code > 0xffff) break;',
                       '+            input.ki.dwFlags = KEYEVENTF_UNICODE | (event.down ? 0 : KEYEVENTF_KEYUP);',
                       'Nothing changes off the console.', 'a/dlls/win32u/ps5drv.c'):
            self.assertIn(needle, wine, needle)
        self.assertIn('assert(PW_WINE_INPUT_CHAR==6);', added(text, 'tests/test_pw_wine_sink.c'))

    def test_keyboard_layer(self):
        text = patch(P0112)
        overlay = added(text, 'native/pw_overlay.c')
        for needle in ('static const char pl_keys[PW_OVERLAY_PL_LETTERS + 1] = "ACELNOSXZ";',
                       '{ 0x105, 0x107, 0x119, 0x142, 0x144, 0xf3, 0x15b, 0x17a, 0x17c },',
                       '{ 0x104, 0x106, 0x118, 0x141, 0x143, 0xd3, 0x15a, 0x179, 0x17b },',
                       'size_t pw_overlay_char_units(uint32_t cp, uint16_t unit[2])',
                       "if (!o || !o->open || o->cursor_path) return;", '(uint32_t)(o->polish & 1u) << 8'):
            self.assertIn(needle, overlay, needle)
        main = added(text, 'native/wine64_main.c')
        for needle in ('case PW_OVERLAY_ACTION_CHAR: {', 'PW_WINE_INPUT_CHAR, unit[i / 2], 0, 0, i % 2 == 0',
                       'int keyboard = overlay.open && overlay.page == PW_OVERLAY_PAGE_KEYBOARD && can_cursor;',
                       'pw_overlay_cursor_path(&overlay, !drawable || keyboard);', 'chars=%u layers=%u'):
            self.assertIn(needle, main, needle)
        hud = added(text, 'native/pw_perf_hud.c')
        self.assertIn('static const uint8_t polish[PW_PERF_HUD_PL_LETTERS][7] = {', hud)
        self.assertIn('static void test_polish(void)', added(text, 'tests/test_pw_overlay.c'))
        self.assertIn('static void test_polish_glyphs(void)', added(text, 'tests/test_pw_perf_hud.c'))


class Patch0114(unittest.TestCase):
    """The cross-review of .38: the keyboard page keeps the pad through its moves to and from the cursor; a show whose
    image went in (-2) is a picture to hide; an older full-frame QR picture is erased; triggers held from the menu stay
    hidden as analog too, touch and motion still; a character is one sink record (Wine 1262)."""
    def test_review_fixes(self):
        text = patch(P0114)
        overlay = added(text, 'native/pw_overlay.c')
        for needle in ('void pw_overlay_cursor_move(PwOverlay *o, int on, int elsewhere)', 'if (elsewhere) o->handoff = 1;',
                       'if (!on && o->cursor_path && o->open && o->pictured && elsewhere) o->handback = 1;',
                       '!o->unseen && !o->handoff && !o->handback', 'go_main(o, PW_OVERLAY_ENTRY_KEYBOARD);',
                       'view->zero_l2 = view->neutral || ((held & PW_OVERLAY_L2) && !(visible & PW_OVERLAY_L2));',
                       'return rc == 0 || (vk ? rc == -2 : title_enabled != 0);'):
            self.assertIn(needle, overlay, needle)
        main = added(text, 'native/wine64_main.c')
        for needle in ('pw_overlay_cursor_move(&overlay, !drawable || keyboard, drawable);',
                       'pw_overlay_cursor_installed(menu_vk, rc, video.cursor_enabled)', 'if (ov.zero_l2) overlay_pad.l2 = 0;',
                       'memset(&overlay_pad.touch, 0, sizeof(overlay_pad.touch));', 'screen_counted = 0;',
                       'const PwWineInput ch = { PW_WINE_INPUT_CHAR, ov.value, 0, 0, 0 };',
                       'hud_where = rc == 0 || rc == -2 || (rc == -3 && hud_where == 2) ? 2 : 0;'):
            self.assertIn(needle, main, needle)
        self.assertIn('if (rc == -2) s->up = 1;', added(text, 'native/pw_url_overlay.c'))
        self.assertIn('static void test_handoff(void)', added(text, 'tests/test_pw_overlay.c'))
        self.assertIn('pw_wine_char_units(e->code,unit)', added(text, 'wine/ps5/pw_wine_sink.c'))
        self.assertIn('pw_wine_char_events(0x1f600,unit,up)==4', added(text, 'tests/test_pw_wine_sink.c'))
        wine = added(text, W1262)
        for needle in ('+#include "pw_wine_char.h"', '+            unsigned int i, count = pw_wine_char_events( event.code, unit, up );',
                       'Nothing changes off the console.'):
            self.assertIn(needle, wine, needle)
        self.assertIn('cp "$root/wine/ps5/input/pw_wine_char.h" "$tree/dlls/win32u/pw_wine_char.h"',
                      added(text, 'tools/build_wine_ps5.sh'))


class Patch0113(unittest.TestCase):
    def test_wine_1266_opt_in(self):
        wine = wine_patch(P0113, W1266)
        for needle in ('From: sysophelper <sysophelper@gmail.com>', 'getenv( "PW_PS5_HIGH_RESERVE_SHIFT" )',
                       'are moved by one offset', 'a/dlls/ntdll/unix/virtual.c', '"could not be placed"'):
            self.assertIn(needle, wine, needle)
        self.assertIn('pw_wine_vm_shift_place', added(patch(P0113), 'wine/ps5/memory/pw_wine_vm.h'))
        self.assertIn('high_shift', added(patch(P0113), 'tests/test_pw_wine_vm.c'))
        self.assertIn("grep -E '^PW_PS5_HIGH_RESERVE_SHIFT$'", (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text())


@unittest.skipUnless((FORK / '.git').exists() and (FORK / 'Makefile').is_file(), 'no fork tree (.local/fork)')
class ForkHostTests(unittest.TestCase):
    """The fork's host tests of the three patches, from the fork tree at the pinned build's commit, with ASan/UBSan."""
    def test_host(self):
        head = subprocess.run(['git', '-C', str(FORK), 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
        build_id = lock()['fork']['eboot_build_id']
        if lock()['fork']['runtime_version'] != VERSION or not build_id or head != build_id:
            self.skipTest('the fork tree is not at the pinned build of .38')
        with tempfile.TemporaryDirectory() as tmp:
            for test in ('test_pw_url', 'test_pw_overlay', 'test_pw_perf_hud', 'test_pw_wine_sink', 'test_pw_wine_vm'):   # + 0114
                subprocess.run(['make', '-s', '-C', str(FORK), f'BUILD={tmp}', 'CC=/usr/bin/clang',
                                'CFLAGS=-O1 -g -std=c11 -Wall -Wextra -Werror -fno-omit-frame-pointer ' + ' '.join(SAN),
                                f'{tmp}/{test}'], check=True, timeout=600, capture_output=True)
                out = subprocess.run([f'{tmp}/{test}'], capture_output=True, text=True, timeout=120)
                self.assertEqual(out.returncode, 0, (test, out.stdout, out.stderr[-2000:]))


class Runtime38Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_38.md', 'docs/en/RUNTIME_38.md'):
            text = (ROOT / path).read_text()
            for needle in ('0111', '0112', '0113', '0114', '1261', '1262', '1266', 'RIDEV_NOLEGACY', 'PW_WINE_INPUT_CHAR', 'KEYEVENTF_UNICODE',
                           'PW_PS5_HIGH_RESERVE_SHIFT', 'pw_url_cursor', f'UPSTREAM-{PREVIOUS}.json', PREVIOUS_EBOOT[0],
                           'RUNTIME_37.md'):
                self.assertIn(needle, text, (path, needle))
            self.assertNotIn('_VERIFICATION.md](', text, path)   # the verification notes are private
            for needle in (TITLE_EBOOT, TITLE_BUILD_ID, PW_BIN, TEMPLATE_ZIP, PACKAGE_ZIP):
                if needle:
                    self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_38.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_38.md').read_text())


def app_pins_this() -> bool:
    return f'#define RUNTIME_PIN_VERSION "{VERSION}"' in (ROOT / 'src/runtime_pin_data.h').read_text()


class Runtime38Pins(unittest.TestCase):
    """Source only: the app pins .38 with the template asset (or a later release, .38 in the lock's previous ones)."""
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


class Runtime38Package(unittest.TestCase):
    """The in-title package and its GitHub release (publish): the runtime zip without pw.bin and the prefix template as its
    own asset, both in SHA256SUMS, release.json and the app's pin. Each check runs once its artifacts are there."""
    @unittest.skipUnless(PACKAGED, f'package {VERSION} (in-title) not built')
    def test_lock_copy(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())   # the rollback handle
        fork = copy['fork']
        self.assertEqual(fork['runtime_version'], VERSION)
        self.assertEqual((fork['eboot_sha256'], fork['eboot_build_id'], fork['child_loader_sha256']),
                         (TITLE_EBOOT, TITLE_BUILD_ID, CHILD))
        self.assertEqual(copy['build']['template']['zip_sha256'], TEMPLATE_ZIP)
        self.assertEqual([p['file'] for p in fork['patches']][-4:], [P0111, P0112, P0113, P0114])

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
