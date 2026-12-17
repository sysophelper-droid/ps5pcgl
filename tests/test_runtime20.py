# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.20 (docs/RUNTIME_20.md), item R1: fork 0058 - the stall overlay of 0033 in the app language
([stall] text_<key> with an explicit "{time}" placeholder, capability stall_text) - and the app side that writes the texts
from the i18n catalogue (src/runtime_prospero.c, src/game_launch.c). The overlay's sources are rebuilt from the patch
series (git apply of the stall files only) and their host test compiled and run here with ASan/UBSan."""
import hashlib
import json
import os
import re
import sys
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from tests.leak_terms import leak_terms

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
VERSION, PREVIOUS = '0.2.0-ps5steam.20', '0.2.0-ps5steam.19'
KEYS = ('first', 'first_note', 'frozen', 'close', 'close_menu')
EN = {'first': 'Preparing the game… {time}', 'first_note': '(the first start can take a few minutes)',
      'frozen': 'The game has not responded for {time}', 'close': 'Options + Create (hold 1 s) — quit the game',
      'close_menu': 'Options + Create: hold 1 s — quit the game, short press — game menu (while the game draws)'}
PL = {'first': 'Przygotowywanie gry… {time}', 'first_note': '(pierwsze uruchomienie może potrwać kilka minut)',
      'frozen': 'Gra nie odpowiada od {time}', 'close': 'Options + Create (przytrzymaj 1 s) — zamknij grę',
      'close_menu': 'Options + Create: przytrzymaj 1 s — zamknij grę, krótko — menu gry (gdy gra rysuje)'}
STALL_FILES = ('native/pw_stall.c', 'native/pw_stall.h', 'tests/test_pw_stall.c', 'src/pw_stall_text.h')


def patch_0058() -> str:
    return next(PATCHES.glob('0058-*.patch')).read_text()


def fork_files(directory: Path, includes, last=None) -> Path:
    """The files named in includes as the fork's patch series (up to patch number last) leaves them."""
    for patch in sorted(PATCHES.glob('*.patch')):
        if last is not None and int(patch.name[:4]) > last:
            continue
        subprocess.run(['git', 'apply', *[f'--include={name}' for name in includes], str(patch)], cwd=directory,
                       check=True, capture_output=True)
    return directory


def lang(path: Path) -> dict:
    out = {}
    for line in path.read_text().splitlines():
        m = re.match(r'^(stall\.[a-z_]+) = (.*)$', line)
        if m:
            out[m.group(1)[6:]] = m.group(2)
    return out


class Runtime20Lock(unittest.TestCase):
    def test_version_capability_and_rollback_pin(self):
        fork = json.loads(LOCK.read_text())['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'],
                         '31aef331b29e1534d5cfdf88fb30ee3b3e40f64d043a2c95dddcc76663bd561e')     # .19 (fork 0042-0057)
        entry = next(p for p in fork['patches'] if p['file'].startswith('0058-'))
        self.assertEqual(entry['capabilities'], ['stall_text'])
        self.assertIn('stall_text', fork['capabilities'])
        self.assertIn('"stall_text"', (ROOT / 'docker/runtime/runtime_manifest.py').read_text())
        self.assertIn('{"stall_text",RUNTIME_CAP_STALL_TEXT}', (ROOT / 'src/runtime_prospero.c').read_text())

    def test_wine_is_untouched(self):
        """0058 changes the title only: no Wine patch, the Wine series and modules stay .19's."""
        text = patch_0058()
        touched = {line.split()[2][2:] for line in text.splitlines() if line.startswith('diff --git ')}
        self.assertEqual(touched, {'native/pw_stall.c', 'native/pw_stall.h', 'native/wine64_main.c', 'src/pw_game_profile.c',
                                   'src/pw_game_profile.h', 'src/pw_stall_text.h', 'tests/test_pw_game_profile.c',
                                   'tests/test_pw_stall.c'})
        # .19's series of 193 patches; R2 (fork 0059) adds Wine 1084 (test Runtime20UrlLock)
        self.assertEqual(json.loads(LOCK.read_text())['wine_ps5']['wine_series']['previous'][PREVIOUS]['patches'], 193)


class Patch0058(unittest.TestCase):
    def test_authorship(self):
        text = patch_0058()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]

    def test_no_printf_on_profile_text_and_no_texts_in_the_log(self):
        text = patch_0058()
        added = [line[1:] for line in text.split('\n') if line.startswith('+') and not line.startswith('+++')]
        # the old Polish format strings are gone; the time goes in by copying
        self.assertIn('-    snprintf(line0, 64, kind == PW_STALL_FIRST ? "Przygotowywanie gry\\xe2\\x80\\xa6 %llu:%02llu" :', text)
        self.assertTrue(any('snprintf(clock, sizeof(clock), "%llu:%02llu", seconds / 60u, seconds % 60u);' in a for a in added))
        for line in added:
            if 'printf' in line:
                self.assertNotIn('template', line.split('printf', 1)[1].split(',', 1)[0])
        logs = [a for a in added if 'PS5LOG_LOG' in a]
        self.assertEqual(logs, ['    PS5LOG_LOG("PW_WINE64 stall texts=%u menu=%d", texts, stall_texts.menu);'])

    def test_english_defaults_and_keys_in_the_title(self):
        header = fork_files(Path(tempfile.mkdtemp()), ['src/pw_stall_text.h']) / 'src/pw_stall_text.h'
        self.addCleanup(shutil.rmtree, header.parent.parent)
        body = header.read_text()
        keys = re.search(r'pw_stall_text_keys\[PW_STALL_TEXTS\] = \{\s*(.*?)\s*\};', body, re.S).group(1)
        self.assertEqual(tuple(re.findall(r'"([a-z_]+)"', keys)), KEYS + ('hint',))
        defaults = re.search(r'pw_stall_text_defaults\[PW_STALL_TEXTS\] = \{\s*(.*?)\s*\};', body, re.S).group(1)
        strings = [bytes(s, 'ascii').decode('unicode_escape').encode('latin-1').decode('utf-8')
                   for s in re.findall(r'"((?:[^"\\]|\\.)*)"', defaults)]
        self.assertEqual(strings, [EN[k] for k in KEYS] + ['Hold Options to close'])
        self.assertIn('PW_STALL_TEXT_BYTES = 128', body)

    @unittest.skipUnless(shutil.which('cc') and shutil.which('git'), 'no C compiler or git')
    def test_stall_host_test(self):
        """test_pw_stall of the series: the English built in, the launcher's words, {time} put in place without printf,
        the profile's rule, wrapping, every glyph of the texts, folding and '?'."""
        with tempfile.TemporaryDirectory() as tmp:
            fork_files(Path(tmp), STALL_FILES)
            exe = Path(tmp) / 'test_pw_stall'
            subprocess.run(['cc', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=undefined', 'tests/test_pw_stall.c', 'native/pw_stall.c', '-o', str(exe)],
                           cwd=tmp, check=True, capture_output=True, text=True)
            out = subprocess.run([str(exe)], cwd=tmp, check=True, capture_output=True, text=True,
                                 env={'ASAN_OPTIONS': 'detect_leaks=0'}).stdout
            self.assertIn('test_pw_stall: ok', out)

    @unittest.skipUnless(shutil.which('cc') and shutil.which('git'), 'no C compiler or git')
    def test_app_texts_draw_without_a_question_mark(self):
        """Every Polish and English catalogue text, with its time put in, is drawn with the font's own glyphs (no '?')."""
        harness = r'''
#include "native/pw_stall.h"
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        char line[PW_STALL_LINE_BYTES]; const char *p = line;
        pw_stall_format(argv[i], 754000, line, sizeof(line));
        while (*p) {
            const unsigned char c = (unsigned char)*p; unsigned cp; int n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            cp = n == 1 ? c : n == 2 ? c & 0x1f : n == 3 ? c & 0x0f : c & 0x07;
            for (int k = 1; k < n; k++) cp = cp << 6 | ((unsigned char)p[k] & 0x3f);
            if (pw_stall_glyph_code(cp) != cp) { printf("missing U+%04X in %d\n", cp, i); return 1; }
            p += n;
        }
        if (!strstr(line, "12:34") && strstr(argv[i], "{time}")) { printf("no time in %d\n", i); return 1; }
    }
    puts("glyphs: ok");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            fork_files(Path(tmp), STALL_FILES)
            (Path(tmp) / 'h.c').write_text(harness)
            exe = Path(tmp) / 'h'
            subprocess.run(['cc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', 'h.c',
                            'native/pw_stall.c', '-o', str(exe)], cwd=tmp, check=True, capture_output=True, text=True)
            texts = [*lang(ROOT / 'lang/pl.lang').values(), *lang(ROOT / 'lang/en.lang').values()]
            self.assertEqual(len(texts), 12)
            out = subprocess.run([str(exe), *texts], cwd=tmp, capture_output=True, text=True,
                                 env={'ASAN_OPTIONS': 'detect_leaks=0'})
            self.assertEqual(out.returncode, 0, out.stdout)

    def test_host_tests_in_the_title_build(self):
        log = ROOT / '.toolchain/runtime/title-build/title/host_tests.log'
        sums = ROOT / '.toolchain/runtime/title-build/title/SHA256SUMS'
        fork = json.loads(LOCK.read_text())['fork']
        if not log.is_file() or not sums.is_file() or fork['eboot_sha256'] not in sums.read_text():
            self.skipTest('no title build of the locked eboot here')
        out = log.read_text()
        self.assertIn('test_pw_stall: ok', out)
        self.assertIn('[prefix] base, [stall]', out)


class Catalogue(unittest.TestCase):
    def test_both_languages_carry_every_key_by_the_titles_rule(self):
        pl, en = lang(ROOT / 'lang/pl.lang'), lang(ROOT / 'lang/en.lang')
        self.assertEqual(pl, {**PL, 'hint': 'Trzymaj Options, by zamknąć'})
        self.assertEqual(en, {**EN, 'hint': 'Hold Options to close'})
        for texts in (pl, en):
            for key, text in texts.items():
                self.assertLess(len(text.encode()), 128)
                self.assertEqual(text.count('{time}'), 1 if key in ('first', 'frozen') else 0, key)
        # the hint matches the .19 overlay: hold 1 s quits; with the menu, a short press opens it
        self.assertIn('1 s', en['close']); self.assertIn('short press', en['close_menu']); self.assertIn('krótko', pl['close_menu'])


def _borrow(cls, source):
    """cls gets source's fixtures and helpers (no test_* methods: those run in their own module)."""
    for name, value in vars(source).items():
        if name in vars(cls):
            continue
        if not name.startswith('test') and name not in ('__dict__', '__weakref__', '__module__', '__doc__', '__qualname__'):
            setattr(cls, name, value)
    return cls


import tests.test_runtime_prospero as rp  # noqa: E402  (module, not its classes: they are not collected here)
import tests.test_game_launch as gl  # noqa: E402


class Runtime20Profile(unittest.TestCase):
    """src/runtime_prospero.c writes [stall] only with stall_text, checks the texts like the title, and the fork parser
    (patches up to 0058) takes what it writes while the .19 parser (up to 0057) refuses it."""

    @classmethod
    def setUpClass(cls):
        rp.RuntimeProsperoTests.setUpClass.__func__(cls)
        cls.fork19_contract = Path(cls.tmp.name) / 'fork19-contract'
        rp.build_contract(cls.fork19_contract, rp.fork_parsers(Path(cls.tmp.name), last=57, name='fork-19'))

    def stall_bit(self):
        (bit,) = self.h('capbits', 'stall_text')['bits']
        self.assertEqual(bit, 1 << 25)
        return bit

    def test_stall_section_follows_its_capability_and_parses_in_the_fork(self):
        bit = self.stall_bit()
        self.assertEqual(self.h('stallkeys')['keys'], [*KEYS, 'hint'])
        for texts in (PL, EN):
            fields = {f'stall_text.{k}': v for k, v in texts.items()}
            rc, text, path = self.render(rp.CAP_RETURN, **fields)
            self.assertEqual(rc, 0)
            self.assertNotIn(b'[stall]', text)                                         # a .19 runtime: no section
            rc, text, path = self.render(rp.CAP_RETURN | bit, **fields)
            self.assertEqual(rc, 0)
            body = '\n[stall]\n' + ''.join(f'text_{k} = {texts[k]}\n' for k in KEYS)
            self.assertIn(body.encode(), text)
            self.assertEqual(self.fork_parse(path)['status'], rp.PW_OK, text)
            out = subprocess.run([str(self.fork19_contract), 'profile', str(path)], capture_output=True, env=rp.ENV, timeout=60)
            self.assertNotEqual(json.loads(out.stdout)['status'], rp.PW_OK)          # the .19 title refuses [stall]
        rc, text, path = self.render(rp.CAP_RETURN | bit, **{'stall_text.frozen': 'Zawieszona {time}'})
        self.assertIn(b'\n[stall]\ntext_frozen = Zawieszona {time}\n', text)
        self.assertEqual(self.fork_parse(path)['status'], rp.PW_OK)
        rc, text, _ = self.render(rp.CAP_RETURN | bit)
        self.assertNotIn(b'[stall]', text)                                             # no text: no section (the English)

    def test_texts_are_checked_like_the_title(self):
        bit = self.stall_bit()
        ok = self.h('stalltextok', 0, 'a {time}', 'no time', '{time} {time}', 'a\tb', '\u0085x', '', 'x' * 127, 'x' * 128,
                    '😀 {time}')
        self.assertEqual(ok, [1, 1, 0, 0, 0, 0, 1, 0, 1])
        self.assertEqual(self.h('stalltextok', 3, 'hold', 'hold {time}', '{tim}'), [1, 0, 1])
        self.assertEqual(self.h('stalltextok', 5, 'hold', 'hold {time}'), [1, 0])
        self.assertEqual(self.h('stalltextok', 6, 'x'), [0])
        for key, value in (('close', 'x {time}'), ('first', '{time}{time}'), ('frozen', 'a\x7fb'), ('hint', 'hold {time}')):
            with self.subTest(key=key):
                rc, _, _ = self.render(rp.CAP_RETURN | bit, **{f'stall_text.{key}': value})
                self.assertEqual(rc, rp.E['ARGUMENT'])


_borrow(Runtime20Profile, rp.RuntimeProsperoTests)


class Runtime20Launch(unittest.TestCase):
    """game_launch writes the stall texts from the catalogue in the app language (Polish and English), only for a runtime
    declaring stall_text, and the fork's parser takes the profile."""
    CAPS20 = ('return', 'exit', 'vkd3d', 'memory_guard', 'overlay', 'stall_text')

    def test_profile_carries_the_texts_in_the_app_language(self):
        self.runtime(caps=self.CAPS20, version=VERSION)
        self.install()
        for ui, texts in (('pl', PL), ('en', EN)):
            with self.subTest(ui=ui):
                r = self.run_launch(ui_lang=ui)
                self.assertEqual(r['prepare']['rc'], 0, r)
                text = self.profile_text()
                self.assertIn('\n[stall]\n' + ''.join(f'text_{k} = {texts[k]}\n' for k in KEYS), text)
                self.assertNotIn('text_hint = ', text)
                self.assertIn('[overlay]\nmenu = on\n', text)   # DXVK game: the title shows close_menu's line
                self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile',
                                               self.work / 'prospero/input', fork=True)['status'], gl.PW_OK)

    def test_profile_carries_the_hint_when_the_runtime_declares_it(self):
        self.runtime(caps=(*self.CAPS20, 'stall_hint'), version=VERSION)
        self.install()
        for ui, hint in (('pl', 'Trzymaj Options, by zamknąć'), ('en', 'Hold Options to close')):
            with self.subTest(ui=ui):
                result = self.run_launch(ui_lang=ui)
                self.assertEqual(result['prepare']['rc'], 0, result)
                section = self.profile_text().split('\n[stall]\n', 1)[1].split('\n[', 1)[0]
                self.assertIn(f'text_hint = {hint}', section.splitlines())

    def test_no_section_without_the_capability(self):
        self.runtime(caps=('return', 'exit', 'vkd3d', 'memory_guard', 'overlay'), version=PREVIOUS)
        self.install()
        r = self.run_launch(ui_lang='en')
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('[stall]', self.profile_text())


_borrow(Runtime20Launch, gl.GameLaunchTests)


class Runtime20Docs(unittest.TestCase):
    def test_contract_and_trials_in_both_languages(self):
        for path in ('docs/RUNTIME_20.md', 'docs/en/RUNTIME_20.md'):
            doc = (ROOT / path).read_text()
            self.assertIn('stall_text', doc, path)
            self.assertIn('{time}', doc, path)
            for key in KEYS:
                self.assertIn(f'`text_{key}`', doc, path)
        for path in ('docs/RUNTIME_20_VERIFICATION.md', 'docs/en/RUNTIME_20_VERIFICATION.md'):
            if not (ROOT / path).exists(): continue  # acceptance docs are local-only (docs/RELEASE.md)
            self.assertIn('[stall]', (ROOT / path).read_text(), path)


# ---------------------------------------------------------------------------------------------------------------------
# R2: a game's web address as a QR code (fork 0059, Wine 1084, capability url_open) and the Epic deployment id
URL = 'https://www.epicgames.com/activate?userCode=LPZLVWLF'
URL_KEYS = ('title', 'scan', 'code', 'close')
URL_EN = {'title': 'Continue on your phone', 'scan': 'Scan the QR code with your phone, or open:', 'code': 'Code: {code}',
          'close': 'Circle — close (the game keeps waiting)'}
URL_PL = {'title': 'Dokończ na telefonie', 'scan': 'Zeskanuj kod QR telefonem albo otwórz:', 'code': 'Kod: {code}',
          'close': 'Kółko — zamknij (gra dalej czeka)'}
URL_FILES = ('wine/ps5/url/pw_url.h', 'src/pw_url_text.h', 'src/pw_stall_text.h', 'src/pw_overlay_text.h',
             'wine/ps5/menu/pw_title_menu.h', 'native/pw_url_overlay.c', 'native/pw_url_overlay.h', 'native/pw_url_qr.c',
             'native/qrcodegen.c', 'native/qrcodegen.h', 'native/pw_overlay.c', 'native/pw_overlay.h', 'native/pw_stall.c',
             'native/pw_stall.h', 'tests/test_pw_url.c',
             'wine/ps5/input/pw_wine_char.h')   # all made by the series (pw_wine_char.h: .38, fork 0114) (the sink's test runs in the title build)
SAN_CC = ['cc', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
          '-fno-sanitize-recover=undefined']


def patch_0059() -> str:
    return next(PATCHES.glob('0059-*.patch')).read_text()


def wine_1084() -> str:
    """Wine patch 1084 as fork 0059 adds it (the + lines of the new file)."""
    text = patch_0059()
    part = text.split('diff --git a/wine/patches/1084-', 1)[1].split('\ndiff --git ', 1)[0]
    return '\n'.join(line[1:] for line in part.splitlines() if line.startswith('+') and not line.startswith('+++'))


def lang_url(path: Path) -> dict:
    out = {}
    for line in path.read_text().splitlines():
        m = re.match(r'^url\.([a-z_]+) = (.*)$', line)
        if m:
            out[m.group(1)] = m.group(2)
    return out


class Runtime20UrlLock(unittest.TestCase):
    def test_patch_capability_and_wine_series(self):
        lock = json.loads(LOCK.read_text())
        fork = lock['fork']
        entry = next(p for p in fork['patches'] if p['file'].startswith('0059-'))
        self.assertEqual(entry['capabilities'], ['url_open'])
        self.assertIn('url_open', fork['capabilities'])
        self.assertIn('3c6d0b3cefb4e049dc337e82237c9644399716a8', entry['origin'])     # the app's pinned qrcodegen
        self.assertIn('"url_open"', (ROOT / 'docker/runtime/runtime_manifest.py').read_text())
        self.assertIn('{"url_open",RUNTIME_CAP_URL_OPEN}', (ROOT / 'src/runtime_prospero.c').read_text())
        series = lock['wine_ps5']['wine_series']
        series = series['previous'].get(VERSION, series)                                    # .21 keeps .20's as previous
        self.assertEqual(series['patches'], 194)                                            # .19's 193 + 1084
        self.assertIn('1084 (the fork\'s 0059', ' '.join(lock['wine_ps5']['wine_series']['added']))

    def test_authorship_and_vendored_encoder(self):
        text = patch_0059()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]
        pin = json.loads((ROOT / 'third_party/qrcodegen/UPSTREAM.json').read_text())
        with tempfile.TemporaryDirectory() as tmp:
            fork_files(Path(tmp), ['native/qrcodegen.c', 'native/qrcodegen.h'])
            for name, digest in pin['files_sha256'].items():
                data = (Path(tmp) / 'native' / name).read_bytes()
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest, name)          # unchanged, the app's copy
                self.assertEqual(data, (ROOT / 'third_party/qrcodegen' / name).read_bytes())
        notice = text.split('diff --git a/THIRD_PARTY.md ', 1)[1].split('\ndiff --git ', 1)[0]   # the fork's licence list
        self.assertIn('+[QR Code generator library](https://github.com/nayuki/QR-Code-generator)', notice)
        self.assertIn('3c6d0b3cefb4e049dc337e82237c9644399716a8', notice)

    def test_wine_1084_hands_only_winebrowser_and_logs_only_the_host(self):
        body = wine_1084()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', body)
        self.assertIn('strcasecmp( name, "winebrowser.exe" )', body)
        self.assertIn('extern int pw_wine_open_url( const char *url );', body)
        self.assertIn('NtCreateEvent( &events[0], EVENT_ALL_ACCESS, NULL, NotificationEvent, TRUE )', body)
        self.assertIn('if (ps5_open_url( params, &pe_info, ps_attr, attr_count, process_handle_ptr, thread_handle_ptr ))', body)
        added = [l[1:] for l in body.splitlines() if l.startswith('+') and not l.startswith('++')]   # 1084's own lines
        logs = [l for l in added if 'fprintf( stderr' in l or l.strip().startswith('"wine-ps5') or l.strip().startswith(': "')]
        self.assertTrue(logs)
        for line in logs:                                  # never the address, the command line or the image path
            self.assertNotIn('url )', line)
            self.assertNotIn('command', line)
            self.assertNotIn('image', line)
        self.assertIn('the web address on %s went to the title, as a browser that started\\n", host );', body)
        # the patch sits before the hand-off: a launcher's game is still handed over as before
        self.assertLess(body.index('if (ps5_open_url('), body.index('    ps5_hand_off( params, &pe_info );\n     TRACE'))

    def test_sink_and_descriptors(self):
        text = patch_0059()
        for name in ('pw_wine_set_url_open', 'pw_wine_open_url', 'pw_wine_take_url', 'pw_wine_url_stats'):
            self.assertIn(name, text)
        self.assertIn('+        pw_wine_set_url_open pw_wine_open_url pw_wine_take_url pw_wine_url_stats \\', text)   # ntdll descriptor
        self.assertIn('+    pw_gpu_busy_ns pw_videoout_overlay \\', text)                                       # libvulkan descriptor
        checks = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        self.assertIn("libvulkan.prx lacks pw_videoout_overlay (url_open, fork 0059)", checks)
        self.assertIn("ntdll.prx lacks Wine 1084's message", checks)
        self.assertIn('test_pw_url', (ROOT / 'docker/runtime/build-title.sh').read_text())

    def test_no_address_in_the_title_log(self):
        text = patch_0059()
        added = [l[1:] for l in text.split('\n') if l.startswith('+') and not l.startswith('+++')]
        logs = [l for l in added if 'PS5LOG_LOG("PW_WINE64 url' in l]
        self.assertEqual(len(logs), 6, logs)
        joined = '\n'.join(added)
        self.assertIn('PS5LOG_LOG("PW_WINE64 url show host=%s code=%d qr=%d shown=%d at_ms=%llu", shown ? url_overlay.host : "-",', joined)
        for line in logs:
            self.assertNotIn('url,', line.split('",', 1)[-1])
            self.assertNotIn('short_url', line)
            self.assertNotIn('.code)', line)


class Runtime20UrlHost(unittest.TestCase):
    """The fork's host tests of R2 from the patch series under ASan/UBSan, and the QR code read back by macOS Vision."""

    @unittest.skipUnless(shutil.which('cc') and shutil.which('git'), 'no C compiler or git')
    def test_fork_url_host_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            fork_files(Path(tmp), URL_FILES)
            subprocess.run([*SAN_CC, 'tests/test_pw_url.c', 'native/pw_url_overlay.c', 'native/pw_url_qr.c', 'native/pw_overlay.c',
                            'native/pw_stall.c', '-o', 'test_pw_url'], cwd=tmp, check=True, capture_output=True, text=True)
            out = subprocess.run([str(Path(tmp) / 'test_pw_url')], cwd=tmp, capture_output=True, text=True,
                                 env={'ASAN_OPTIONS': 'detect_leaks=0'})
            self.assertEqual(out.returncode, 0, out.stderr)
            self.assertIn('test_pw_url: ok', out.stdout)

    def test_host_tests_in_the_title_build(self):
        """The title build runs the fork's tests (docker/runtime/build-title.sh): test_pw_url, test_pw_wine_sink (the
        address slot) and test_pw_game_profile ([url]) of the locked eboot."""
        log = ROOT / '.toolchain/runtime/title-build/title/host_tests.log'
        sums = ROOT / '.toolchain/runtime/title-build/title/SHA256SUMS'
        fork = json.loads(LOCK.read_text())['fork']
        if not log.is_file() or not sums.is_file() or fork['eboot_sha256'] not in sums.read_text():
            self.skipTest('no title build of the locked eboot here')
        out = log.read_text()
        self.assertIn('test_pw_url: ok', out)
        self.assertIn('[prefix] base, [stall], [url]', out)

    @unittest.skipUnless(shutil.which('cc') and shutil.which('git') and shutil.which('swift'), 'no C compiler, git or swift')
    def test_qr_code_reads_back_as_the_address(self):
        """Round trip: the cursor image (64x64, upscaled) and the full picture (960x540) decode, by macOS Vision (an
        independent decoder, tests/qr_decode.swift), to exactly the address."""
        harness = r'''
#include "native/pw_url_overlay.h"
#include <stdio.h>
#include <stdlib.h>
static void dump(const char *path, const uint32_t *px, unsigned w, unsigned h, unsigned up)
{
    FILE *f = fopen(path, "wb"); if (!f) exit(2);
    fprintf(f, "%u %u\n", w * up, h * up);
    for (unsigned y = 0; y < h * up; y++) for (unsigned x = 0; x < w * up; x++) {
        uint32_t p = px[(y / up) * w + x / up]; unsigned char rgb[3];
        if (!(p >> 24) && w == 64) p = 0xffffffu;              /* the cursor's clear border: as a light game picture */
        rgb[0] = (unsigned char)(p >> 16); rgb[1] = (unsigned char)(p >> 8); rgb[2] = (unsigned char)p; fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
int main(int argc, char **argv)
{
    static uint32_t cursor[64 * 64], screen[960 * 540];
    PwUrlOverlay o; pw_url_overlay_init(&o, 60);
    if (argc < 4 || pw_url_overlay_show(&o, argv[1], 0)) return 1;
    if (!pw_url_overlay_cursor(&o, cursor)) return 3;
    dump(argv[2], cursor, 64, 64, 8);
    pw_url_overlay_draw(&o, NULL, screen, 960, 540, 960);
    dump(argv[3], screen, 960, 540, 1);
    return 0;
}
'''
        import zlib, struct
        def png(raw: Path, out: Path):
            head, data = raw.read_bytes().split(b'\n', 1)
            w, h = map(int, head.split())
            rows = b''.join(b'\x00' + data[y * w * 3:(y + 1) * w * 3] for y in range(h))
            chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
            out.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                            chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            fork_files(t, URL_FILES)
            (t / 'h.c').write_text(harness)
            subprocess.run([*SAN_CC, 'h.c', 'native/pw_url_overlay.c', 'native/pw_url_qr.c', 'native/pw_overlay.c',
                            'native/pw_stall.c', '-o', 'h'], cwd=tmp, check=True, capture_output=True, text=True)
            for url in (URL, 'https://example.org/help/sign-in?x=1&y=2#top'):
                with self.subTest(url=url):
                    r = subprocess.run([str(t / 'h'), url, str(t / 'c.raw'), str(t / 's.raw')], cwd=tmp, capture_output=True,
                                       env={'ASAN_OPTIONS': 'detect_leaks=0'})
                    self.assertEqual(r.returncode, 0, r.stderr)
                    for raw in ('c', 's'):
                        png(t / f'{raw}.raw', t / f'{raw}.png')
                        decoded = json.loads(subprocess.run(['swift', str(ROOT / 'tests/qr_decode.swift'), str(t / f'{raw}.png')],
                                                            capture_output=True, text=True, check=True, timeout=120).stdout)
                        self.assertEqual(decoded, [url], raw)


class Runtime20UrlCatalogue(unittest.TestCase):
    def test_both_languages_by_the_titles_rule(self):
        pl, en = lang_url(ROOT / 'lang/pl.lang'), lang_url(ROOT / 'lang/en.lang')
        self.assertEqual(pl, URL_PL)
        self.assertEqual(en, URL_EN)
        for texts in (pl, en):
            for key, text in texts.items():
                self.assertLess(len(text.encode()), 128)
                self.assertEqual(text.count('{code}'), 1 if key == 'code' else 0, key)
                self.assertNotIn('{time}', text)


class Runtime20UrlProfile(unittest.TestCase):
    """src/runtime_prospero.c writes [url] only with url_open (and the spec's url_open), checks the texts like the title,
    and the fork parser (patches up to 0059) takes what it writes while the 0058 parser refuses it."""

    @classmethod
    def setUpClass(cls):
        rp.RuntimeProsperoTests.setUpClass.__func__(cls)
        cls.fork58_contract = Path(cls.tmp.name) / 'fork58-contract'
        rp.build_contract(cls.fork58_contract, rp.fork_parsers(Path(cls.tmp.name), last=58, name='fork-58'))

    def url_bit(self):
        (bit,) = self.h('capbits', 'url_open')['bits']
        self.assertEqual(bit, 1 << 26)
        return bit

    def test_url_section_follows_its_capability_and_parses_in_the_fork(self):
        bit = self.url_bit()
        self.assertEqual(self.h('urlkeys')['keys'], list(URL_KEYS))
        for texts in (URL_PL, URL_EN):
            fields = {'url_open': 1, **{f'url_text.{k}': v for k, v in texts.items()}}
            rc, text, path = self.render(rp.CAP_RETURN, **fields)
            self.assertEqual(rc, 0)
            self.assertNotIn(b'[url]', text)                                           # no capability: no section
            rc, text, path = self.render(rp.CAP_RETURN | bit, **fields)
            self.assertEqual(rc, 0)
            body = '\n[url]\nopen = on\n' + ''.join(f'text_{k} = {texts[k]}\n' for k in URL_KEYS)
            self.assertIn(body.encode(), text)
            self.assertEqual(self.fork_parse(path)['status'], rp.PW_OK, text)
            out = subprocess.run([str(self.fork58_contract), 'profile', str(path)], capture_output=True, env=rp.ENV, timeout=60)
            self.assertNotEqual(json.loads(out.stdout)['status'], rp.PW_OK)          # the 0058 title refuses [url]
        rc, text, path = self.render(rp.CAP_RETURN | bit, url_open=1)
        self.assertIn(b'\n[url]\nopen = on\n', text)
        self.assertNotIn(b'text_', text.split(b'[url]')[1])                           # the title's English
        self.assertEqual(self.fork_parse(path)['status'], rp.PW_OK)
        rc, text, _ = self.render(rp.CAP_RETURN | bit, **{'url_text.title': 'x'})
        self.assertNotIn(b'[url]', text)                                               # url_open 0: nothing

    def test_texts_are_checked_like_the_title(self):
        bit = self.url_bit()
        self.assertEqual(self.h('urltextok', 2, 'Kod: {code}', 'Kod', '{code}{code}', '{time}', 'a\tb', '\u0085x', '',
                                'x' * 127, 'x' * 128), [1, 1, 0, 0, 0, 0, 0, 1, 0])
        self.assertEqual(self.h('urltextok', 0, 'Dokończ', 'a {code}'), [1, 0])
        self.assertEqual(self.h('urltextok', 4, 'x'), [0])
        for key, value in (('title', 'x {code}'), ('code', '{code} {code}'), ('close', 'a\x7fb'), ('scan', '{time}')):
            with self.subTest(key=key):
                rc, _, _ = self.render(rp.CAP_RETURN | bit, url_open=1, **{f'url_text.{key}': value})
                self.assertEqual(rc, rp.E['ARGUMENT'])
        rc, _, _ = self.render(rp.CAP_RETURN | bit, url_open=2)
        self.assertEqual(rc, rp.E['ARGUMENT'])


_borrow(Runtime20UrlProfile, rp.RuntimeProsperoTests)


class Runtime20UrlLaunch(unittest.TestCase):
    """game_launch: [url] open = on with the app language's words for every game of a runtime declaring url_open; and an
    Epic start passes the sidecar's deployment id (-epicdeploymentid) as Legendary does."""
    CAPS20 = ('return', 'exit', 'vkd3d', 'memory_guard', 'overlay', 'stall_text', 'url_open')

    def test_profile_carries_url_open_in_the_app_language(self):
        self.runtime(caps=self.CAPS20, version=VERSION)
        self.install()
        for ui, texts in (('pl', URL_PL), ('en', URL_EN)):
            with self.subTest(ui=ui):
                r = self.run_launch(ui_lang=ui)
                self.assertEqual(r['prepare']['rc'], 0, r)
                text = self.profile_text()
                self.assertIn('\n[url]\nopen = on\n' + ''.join(f'text_{k} = {texts[k]}\n' for k in URL_KEYS), text)
                self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile',
                                               self.work / 'prospero/input', fork=True)['status'], gl.PW_OK)

    def test_no_url_section_without_the_capability(self):
        self.runtime(caps=('return', 'exit', 'vkd3d', 'memory_guard', 'overlay', 'stall_text'), version=VERSION)
        self.install()
        r = self.run_launch(ui_lang='en')
        self.assertEqual(r['prepare']['rc'], 0, r)
        self.assertNotIn('[url]', self.profile_text())

    def test_epic_start_passes_the_deployment_id(self):
        self.runtime()
        self.epic_game(command='-nosplash', extra='-dx11')
        r = self.epic_launch('start', now=1700000000, deployment='98614687b212444c9ff0d42095f56cb3')
        self.assertEqual((r['start']['rc'], r['deployment_calls'], r['deploy_stage'], r['deploy_failed']), (0, 1, 0, 0), r)
        args = self.epic_args()
        self.assertIn('-epicsandboxid=' + 'a' * 32 + ' -epicdeploymentid=98614687b212444c9ff0d42095f56cb3', args)
        self.assertEqual(args.count('-epicdeploymentid='), 1)

    def test_epic_start_without_a_deployment_id(self):
        for mode, stage, failed in (('absent', 1, 0), ('fail', -1, -7), ('none', -1, 0)):
            with self.subTest(mode=mode):
                self.runtime()
                self.epic_game(command='-nosplash', extra='-dx11')
                r = self.epic_launch('start', now=1700000000, deployment=mode)
                self.assertEqual((r['start']['rc'], r['deploy_stage'], r['deploy_failed'], r['exchange_calls']),
                                 (0, stage, failed, 1), r)
                self.assertEqual(r['deployment_calls'], 0 if mode == 'none' else 1)
                self.assertNotIn('-epicdeploymentid', self.epic_args())
                self.assertIn('-AUTH_TYPE=exchangecode', self.epic_args())

    def test_epic_ownership_token_with_the_deployment_id(self):
        self.runtime()
        self.epic_game(epicflags=64 | 16)
        r = self.epic_launch('start', now=1700000000, deployment='dep-1')
        self.assertEqual((r['start']['rc'], r['deploy_stage'], r['ownership_calls']), (0, 10, 1), r)
        args = self.epic_args()
        self.assertIn('-epicovt=', args)
        self.assertIn('-epicdeploymentid=dep-1', args)


_borrow(Runtime20UrlLaunch, gl.GameLaunchTests)


class Runtime20Sidecar(unittest.TestCase):
    """epic_install_parse_assets reads elements[0].sidecar.config's deploymentId (a JSON object in a string), as Legendary's
    core.py fetch_game_meta does; anything not [A-Za-z0-9._-]{1,128} is left out."""

    @classmethod
    def setUpClass(cls):
        import tests.test_epic_overlay as eo
        import network_deps
        from tests.test_download_manager import config_text
        cls.tmp = tempfile.TemporaryDirectory()
        build = Path(cls.tmp.name)
        source, archive = network_deps.build(host=True)
        config_text(build)
        (build / 'h.c').write_text(r'''
#include "epic_install.h"
#include <stdio.h>
#include <stdlib.h>
void diag_emit(int event, int result, int error) { (void)event; (void)result; (void)error; }
int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    FILE *f = fopen(argv[1], "rb"); static char buf[1 << 16]; size_t n = f ? fread(buf, 1, sizeof(buf), f) : 0; if (f) fclose(f);
    EpicAssets *a = calloc(1, sizeof(*a)); int rc = epic_install_parse_assets(buf, n, a);
    printf("{\"rc\":%d,\"deployment\":\"%s\",\"build\":\"%s\"}\n", rc, a->deployment_id, a->build_version);
    epic_assets_wipe(a); free(a); return 0;
}
''')
        trust = build / 'trust.c'
        trust.write_text('#include <stddef.h>\nconst unsigned char *steam_test_roots(size_t *n){*n=0;return NULL;}\n')
        cls.exe = build / 'sidecar'
        sources = [f for f in eo.SOURCES if f != 'epic_overlay.c']
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-pthread', '-I', str(build), '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-DSTEAM_TRANSPORT_TEST=1', '-DSTEAM_CDN_TEST=1', '-DEPIC_INSTALL_TEST=1',
                        str(trust), str(build / 'h.c'), *[str(ROOT / 'src' / f) for f in sources], str(archive), '-o', str(cls.exe)],
                       check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def parse(self, element):
        doc = {'elements': [{'appName': 'App', 'labelName': 'Live', 'buildVersion': '1.0.0.7', 'hash': 'ab' * 20,
                             'manifests': [{'uri': 'https://download.epicgames.com/Builds/x/1.manifest'}], **element}]}
        path = Path(self.tmp.name) / 'assets.json'
        path.write_text(json.dumps(doc))
        out = subprocess.run([str(self.exe), str(path)], capture_output=True, text=True, check=True,
                             env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
        return json.loads(out.stdout)

    def test_deployment_id_from_the_sidecar(self):
        config = json.dumps({'deploymentId': '98614687b212444c9ff0d42095f56cb3', 'other': {'x': [1, 2]}})
        r = self.parse({'sidecar': {'config': config, 'rvn': 3}})
        self.assertEqual((r['rc'], r['deployment'], r['build']), (0, '98614687b212444c9ff0d42095f56cb3', '1.0.0.7'))
        for sidecar in (None, {'rvn': 1}, {'config': 'not json'}, {'config': json.dumps({'deploymentId': 'a b'})},
                        {'config': json.dumps({'deploymentId': 'x' * 129})}, {'config': json.dumps({'deploymentId': 7})},
                        {'config': {'deploymentId': 'obj'}}, {'config': json.dumps({'deploymentId': ''})}):
            with self.subTest(sidecar=sidecar):
                r = self.parse({} if sidecar is None else {'sidecar': sidecar})
                self.assertEqual((r['rc'], r['deployment']), (0, ''))
        r = self.parse({'sidecar': {'config': json.dumps({'deploymentId': 'x' * 128})}})
        self.assertEqual(r['deployment'], 'x' * 128)


class Runtime20UrlDocs(unittest.TestCase):
    def test_contract_and_trials_in_both_languages(self):
        for path in ('docs/RUNTIME_20.md', 'docs/en/RUNTIME_20.md'):
            doc = (ROOT / path).read_text()
            for word in ('url_open', '[url]', '{code}', '1084', 'pw_videoout_overlay', 'winebrowser'):
                self.assertIn(word, doc, path)
            for key in URL_KEYS:
                self.assertIn(f'`text_{key}`', doc, path)
        for path in ('docs/RUNTIME_20_VERIFICATION.md', 'docs/en/RUNTIME_20_VERIFICATION.md'):
            if not (ROOT / path).exists(): continue  # acceptance docs are local-only (docs/RELEASE.md)
            text = (ROOT / path).read_text()
            self.assertIn('url_open', text, path)
            self.assertIn('-epicdeploymentid', text, path)
        for path in ('docs/EPIC_LAUNCH.md', 'docs/en/EPIC_LAUNCH.md'):
            self.assertIn('-epicdeploymentid', (ROOT / path).read_text(), path)


if __name__ == '__main__':
    unittest.main()
