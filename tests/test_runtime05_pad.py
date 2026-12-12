# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.5 (docs/RUNTIME_05.md): the fork patches 0015-0020 against the app <-> runtime contract (§0).

Host only, no console. Checks:
- the lock (third_party/prospero-win/UPSTREAM.json) and the patch files: numbering, SHA-256, authors and provenance,
  the capabilities ds_extras, ds_summary, input_switch (and docker/runtime/runtime_manifest.py knows them);
- the [input] keys of §0 through the pinned v0.2.0 parsers (third_party/prospero-win-parsers) plus the series'
  src/pw_game_profile.{c,h} hunks: the .5 parser takes exactly the documented ranges and formats, the .4 parser
  (series up to 0014) refuses every new key, which is why the app writes them only behind the capabilities;
- the log lines of §0 are the title's (the patch text has the format strings);
- the trigger effects of 0015 (wine/ps5/input/pw_dualsense.h as the series leaves it, compiled with ASan/UBSan)
  against an independent model of Nielk1's TriggerEffectGenerator Rev 6 layouts (MIT) for 0x11, 0x12 and 0x27,
  and byte for byte the .4 header's translation for every other mode;
- the built artifacts, when .toolchain/runtime has them (skipped otherwise)."""
import hashlib
import json
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
PATCHES = ROOT / 'third_party/prospero-win/patches'
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PACKAGE = ROOT / '.toolchain/runtime/package/0.2.0-ps5steam.5'
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined']
CLANG = shutil.which('clang') or '/usr/bin/clang'
PW_OK, PW_ERR_MALFORMED, PW_ERR_UNSUPPORTED = 0, -4, -5
NEW = ['0015', '0016', '0017', '0018', '0019', '0020']

sys.path.insert(0, str(ROOT / 'docker/runtime'))
import runtime_manifest as rm  # noqa: E402
from tests.leak_terms import leak_terms

CONTRACT_C = r'''
#include "pw_game_profile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv)
{
    static uint8_t buffer[PW_APP_PROFILE_MAX_BYTES * 2];
    if (argc < 2) return 2;
    FILE *f = fopen(argv[1], "rb"); if (!f) return 3;
    size_t n = fread(buffer, 1, sizeof(buffer), f); fclose(f);
    PwGameProfile p; int status = pw_game_profile_parse(buffer, n, &p);
    printf("{\"status\":%d", status);
#ifdef FIVE
    if (status == PW_OK)
        printf(",\"trigger_rumble\":%u,\"trigger_resistance\":%u,\"light_bar_set\":%u,\"light_bar\":\"%02x%02x%02x\","
               "\"switch\":%u,\"switch_preset\":\"%s\",\"rumble\":%u,\"mode\":%d", p.input.trigger_rumble,
               p.input.trigger_resistance, p.input.light_bar_set, p.input.light_bar[0], p.input.light_bar[1],
               p.input.light_bar[2], p.input.input_switch, p.input.switch_preset, p.input.rumble, (int)p.input.mode);
#endif
    printf("}\n");
    return 0;
}
'''

TRIGGER_C = r'''
#include "pw_dualsense.h"
#include <stdio.h>
int main(void)
{
    uint8_t e[11]; PwDualSenseTrigger t; int c;
    while (1) {
        for (int i = 0; i < 11; i++) { if (scanf("%d", &c) != 1) return 0; e[i] = (uint8_t)c; }
        pw_dualsense_trigger(e, &t);
        printf("%u", (unsigned)t.mode);
        for (int i = 0; i < 11; i++) printf(" %u", t.data[i]);
        printf("\n");
    }
}
'''

APP = ('[application]\nid = g\nname = G\nexecutable = C:\\g.exe\nworking_directory = C:\\\nprefix = default\n'
       'runtime = wine-wow64\narchitecture = pe64\ngraphics = dxvk\n')


def series(upto):
    return [p for p in sorted(PATCHES.glob('*.patch')) if p.name[:4] <= upto]


def hunks(patch_paths, wanted):
    """The parts of the patches that touch the files whose paths match wanted (a regex), in order."""
    out = []
    for patch in patch_paths:
        parts = re.split(r'(?m)^(?=diff --git )', patch.read_text())
        out.append(''.join(p for p in parts if re.match(r'diff --git a/(%s) ' % wanted, p)))
    return [h for h in out if h]


def apply(directory, texts):
    for text in texts:
        subprocess.run(['/usr/bin/patch', '-p1', '-s', '--no-backup-if-mismatch', '-d', str(directory)],
                       input=text.encode(), check=True)


def model(effect):
    """Nielk1 Rev 6 layouts of the three effects 0015 changes, as libScePad's commands (docs/RUNTIME_05.md §1)."""
    scale9 = lambda v: (v * 9 + 127) // 255
    s10 = lambda v: max(1, min(8, (v * 8 + 5) // 10))
    code, p = effect[0], effect[1:]
    data = [0] * 11
    if code == 0x11:
        if not p[1] or p[1] > 10: return (0, data)
        data[0], data[1] = scale9(p[0]), s10(p[1])
        return (1, data)
    if code == 0x12:
        if not p[2] or p[2] > 10 or p[0] < 0x10 or p[1] < p[0]: return (0, data)
        start = min(7, max(2, scale9(p[0])))
        end = scale9(p[1])
        if end <= start: end = start + 1
        data[0], data[1], data[2] = start, min(end, 8), s10(p[2])
        return (2, data)
    if code == 0x27:
        bits = p[0] | p[1] << 8
        zones = [i for i in range(10) if bits & (1 << i)]
        if not zones: return (0, data)
        amplitude = max(p[2] & 7, (p[2] >> 3) & 7)
        data[0], data[1], data[2] = zones[0], amplitude, p[3]
        return ((3 if amplitude and p[3] else 0), data)
    raise ValueError(code)


class Runtime05Lock(unittest.TestCase):
    def setUp(self):
        self.pw = json.loads(LOCK.read_text())

    def test_version_capabilities_and_numbering(self):
        fork = self.pw['fork']
        # .5 is current or (since 0.2.0-ps5steam.6, docs/RUNTIME_06.md) the rollback pin.
        self.assertTrue(fork['runtime_version'] == '0.2.0-ps5steam.5' or '0.2.0-ps5steam.5' in fork['previous_runtime_versions'])
        self.assertIn('0.2.0-ps5steam.4', fork['previous_runtime_versions'])
        self.assertTrue({'ds_extras', 'ds_summary', 'input_switch'} <= set(fork['capabilities']))
        self.assertTrue({'ds_extras', 'ds_summary', 'input_switch'} <= set(rm.CAPABILITIES))
        # The .4 capabilities stay (the app gates the dead zones, media, .NET and VKD3D on them).
        self.assertTrue({'return', 'exit', 'stick_keys', 'dualsense', 'library128', 'vkd3d', 'deadzone', 'media',
                         'dotnet'} <= set(fork['capabilities']))
        listed = [p['file'] for p in fork['patches']]
        self.assertEqual(listed, sorted(p.name for p in PATCHES.glob('*.patch')))
        self.assertEqual([n[:4] for n in listed if '0015' <= n[:4] <= '0020'], NEW)
        caps = {p['file'][:4]: set(p['capabilities']) for p in fork['patches']}
        self.assertEqual((caps['0015'], caps['0016'], caps['0017'], caps['0018'], caps['0019'], caps['0020']),
                         (set(), {'ds_summary'}, set(), {'ds_extras'}, {'ds_extras'}, {'input_switch'}))
        for entry in fork['patches']:
            with self.subTest(patch=entry['file']):
                self.assertEqual(hashlib.sha256((PATCHES / entry['file']).read_bytes()).hexdigest(), entry['sha256'])

    def test_authors_and_provenance(self):
        for path in series('0020')[-6:]:
            text = path.read_text()
            with self.subTest(patch=path.name):
                [self.assertNotIn(term, text.lower()) for term in leak_terms()]
                if path.name.startswith('0017'):
                    self.assertIn('From: mpereiraesaa <manuelpereiralds@gmail.com>', text)
                    self.assertIn('(cherry picked from commit 83708cd6e74bf9b43788e67143d4124cf131aa64)', text)
                    self.assertNotIn('Claude-Session', text)
                else:
                    self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertIn('26bf664a1309ef48c972b9f76c6c1160152bdcb2', next(e['origin'] for e in self.pw['fork']['patches']
                                                                         if e['file'].startswith('0018')))
        self.assertIn('Barbaros G.', series('0018')[-1].read_text())
        self.assertIn('pw_game_menu_tick', series('0020')[-1].read_text())
        # 0016 brings Wine patch 0920 into the series, and its exports into ntdll.prx's.
        wine = self.pw['wine_ps5']
        five = wine['wine_series']['previous'].get('0.2.0-ps5steam.5', wine['wine_series'])
        self.assertEqual(five['patches'], 98)   # 96 + 0604/0982 (upstream #727, GOW_MEMORY.md)
        self.assertEqual(wine['wine_series']['previous']['0.2.0-ps5steam.5 before the memory patches']['patches'], 96)
        self.assertIn('0.2.0-ps5steam.4', wine['wine_series']['previous'])
        self.assertTrue({'pw_wine_dualsense_reads', 'pw_wine_dualsense_read_count'} <= set(wine['checks']['ntdll_new_exports']))
        text = series('0016')[-1].read_text()
        self.assertIn('wine/patches/0920-xinput-ps5-count-the-dualsense-reports-games-take.patch', text)
        self.assertIn('pw_wine_dualsense_reads pw_wine_dualsense_read_count', text)

    def test_contract_log_lines_are_the_titles(self):
        text = ''.join(p.read_text() for p in series('0020')[-6:])
        for line in ('"dualsense summary reads=%llu writes=%llu touch=%llu motion=%llu effects=0x%x "',
                     '"light=%u motors=%u unknown=%llu"', 'PW_WINE64 %s', 'PW_WINE64 input switch mode=%s',
                     'PW_WINE64 input switch count=%u', 'PW_WINE64 input switch unavailable=dualsense',
                     'PW_WINE64 input switch=unavailable', 'PW_WINE64 pad state=%s'):
            with self.subTest(line=line):
                self.assertIn(line, text)
        doc = (ROOT / 'docs/RUNTIME_05.md').read_text()
        for key in ('trigger_rumble', 'trigger_resistance', 'light_bar', 'switch_preset', 'ds_extras', 'ds_summary',
                    'input_switch', 'PW_WINE64 dualsense summary reads=<u> writes=<u> touch=<u> motion=<u> effects=0x<hex> '
                    'light=<0/1> motors=<0/1> unknown=<u>', 'PW_WINE64 input switch mode=<xinput|mixed|keyboard>',
                    'PW_WINE64 input switch count=<u>', 'PW_WINE64 input switch unavailable=dualsense'):
            self.assertIn(key, doc)


class Runtime05Parsers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        t = Path(cls.tmp.name)
        cls.bins = {}
        for name, upto, five in (('5', '0020', True), ('4', '0014', False)):
            d = t / ('p' + name)
            shutil.copytree(ROOT / 'third_party/prospero-win-parsers', d)
            apply(d, hunks(series(upto), r'src/pw_game_profile\.[ch]'))
            (t / 'contract.c').write_text(CONTRACT_C)
            out = t / ('contract' + name)
            subprocess.run([CLANG, '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *SAN,
                            *(['-DFIVE'] if five else []), '-I', str(d / 'src'), str(t / 'contract.c'),
                            *map(str, sorted((d / 'src').glob('*.c'))), '-o', str(out)], check=True)
            cls.bins[name] = out

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def parse(self, version, lines):
        path = Path(self.tmp.name) / ('g%r.profile' % random.random())
        path.write_text(APP + '[input]\n' + lines)
        out = subprocess.run([str(self.bins[version]), str(path)], capture_output=True, env=ENV, timeout=60)
        self.assertEqual(out.returncode, 0, out.stderr.decode(errors='replace'))
        return json.loads(out.stdout)

    def test_the_keys_of_the_contract(self):
        r = self.parse('5', 'mode = xinput\ntrigger_rumble = 100\ntrigger_resistance = 0\nlight_bar = A0b0C0\n'
                            'switch = 1\nswitch_preset = arrows\n')
        self.assertEqual((r['status'], r['trigger_rumble'], r['trigger_resistance'], r['light_bar_set'], r['light_bar'],
                          r['switch'], r['switch_preset'], r['rumble']), (PW_OK, 100, 0, 1, 'a0b0c0', 1, 'arrows', 100))
        for n in (0, 1, 37, 99, 100):
            self.assertEqual(self.parse('5', 'trigger_rumble = %d\n' % n)['trigger_rumble'], n)
            self.assertEqual(self.parse('5', 'trigger_resistance = %d\n' % n)['trigger_resistance'], n)
        self.assertEqual(self.parse('5', 'switch = 0\n')['switch'], 0)
        r = self.parse('5', 'mode = keyboard\n')
        self.assertEqual((r['trigger_rumble'], r['trigger_resistance'], r['light_bar_set'], r['switch']), (0, 0, 0, 0))
        for bad in ('trigger_rumble = 101', 'trigger_resistance = -1', 'trigger_rumble = 5%', 'light_bar = fff',
                    'light_bar = #a0b0c0', 'light_bar = a0b0c0d', 'switch = 2', 'switch = true', 'switch_preset = Big',
                    'switch = 1\nswitch = 1'):
            with self.subTest(bad=bad):
                self.assertEqual(self.parse('5', bad + '\n')['status'], PW_ERR_MALFORMED)

    def test_the_four_parser_refuses_them_so_the_gate_matters(self):
        for line in ('trigger_rumble = 50', 'trigger_resistance = 50', 'light_bar = ff8000', 'switch = 1',
                     'switch_preset = arrows'):
            with self.subTest(line=line):
                self.assertIn(self.parse('4', line + '\n')['status'], (PW_ERR_UNSUPPORTED, PW_ERR_MALFORMED))
                self.assertEqual(self.parse('5', line + '\n')['status'], PW_OK)
        # Without them, both take the profile (the .4 keys unchanged).
        for version in ('4', '5'):
            self.assertEqual(self.parse(version, 'mode = xinput\nstick_deadzone = 10\nrumble = 70\n')['status'], PW_OK)


class Runtime05Triggers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        t = Path(cls.tmp.name)
        cls.bins = {}
        for name, upto in (('5', '0020'), ('4', '0014')):
            d = t / ('h' + name)
            d.mkdir()
            apply(d, hunks(series(upto), r'wine/ps5/input/pw_dualsense\.h'))
            (t / 'trigger.c').write_text(TRIGGER_C)
            out = t / ('trigger' + name)
            subprocess.run([CLANG, '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *SAN, '-I',
                            str(d / 'wine/ps5/input'), str(t / 'trigger.c'), '-o', str(out)], check=True)
            cls.bins[name] = out

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_effects(self, version, effects):
        text = '\n'.join(' '.join(map(str, e)) for e in effects) + '\n'
        out = subprocess.run([str(self.bins[version])], input=text.encode(), capture_output=True, env=ENV, timeout=120)
        self.assertEqual(out.returncode, 0, out.stderr.decode(errors='replace'))
        rows = [list(map(int, line.split())) for line in out.stdout.decode().splitlines()]
        self.assertEqual(len(rows), len(effects))
        return [(r[0], r[1:]) for r in rows]

    def test_new_effects_match_the_model_and_the_rest_is_unchanged(self):
        rng = random.Random(5)
        effects = []
        for _ in range(10000):
            code = rng.choice([0x11, 0x12, 0x27] + list(range(0x00, 0x30)) + [0xfc, 0xfd, 0xfe, 0xff])
            body = [rng.randrange(256) for _ in range(10)]
            if rng.random() < 0.5:   # plausible values more often
                body[1] = rng.randrange(12)
                body[2] = rng.randrange(12)
            effects.append([code] + body)
        # Nielk1 Rev 6 examples as games send them.
        effects += [[0x11, 0x80, 10] + [0] * 8, [0x11, 0, 1] + [0] * 8, [0x12, 0x20, 0xa0, 10] + [0] * 7,
                    [0x12, 0x10, 0x10, 3] + [0] * 7, [0x27, 0x02, 0x01, 2 | 5 << 3, 25] + [0] * 6]
        five, four = self.run_effects('5', effects), self.run_effects('4', effects)
        changed = 0
        for effect, got5, got4 in zip(effects, five, four):
            if effect[0] in (0x11, 0x12, 0x27):
                self.assertEqual(got5, model(effect), effect)
                changed += got5 != got4
            else:
                self.assertEqual(got5, got4, effect)
        self.assertGreater(changed, 100)
        self.assertEqual(five[-5:], [(1, [5, 8] + [0] * 9), (1, [0, 1] + [0] * 9), (2, [2, 6, 8] + [0] * 8),
                                     (2, [2, 3, 2] + [0] * 8), (3, [1, 5, 25] + [0] * 8)])


SWITCH_C = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
enum { PW_GAME_INPUT_KEYBOARD = 0, PW_GAME_INPUT_XINPUT, PW_GAME_INPUT_DUALSENSE };
#include "switch.h"
#include "switch.c"
int main(void)
{
    enum { C = 0x1u, T = 0x1000u };
    PwInputSwitch s; PwInputSwitchView v; int light; uint32_t shown = 0; int colours[4], sent = 0, restored = 0;
    /* What wine64_main.c starts with: the profile's mode and whether it binds keys of its own. */
    printf("start %s %s %s %s\n", pw_input_switch_name(pw_input_switch_start(PW_GAME_INPUT_XINPUT, 1)),
           pw_input_switch_name(pw_input_switch_start(PW_GAME_INPUT_XINPUT, 0)),
           pw_input_switch_name(pw_input_switch_start(PW_GAME_INPUT_KEYBOARD, 1)),
           pw_input_switch_name(pw_input_switch_start(PW_GAME_INPUT_KEYBOARD, 0)));
    /* Two switches 3 ticks apart (inside the first one's light), as the main loop sends the light bar. */
    pw_input_switch_init(&s, pw_input_switch_start(PW_GAME_INPUT_XINPUT, 0), 2);
    for (int tick = 0; tick < 300; tick++) {
        pw_input_switch_tick(&s, (tick < 2 || (tick >= 3 && tick < 5)) ? (C | T) : 0, 0, 0, &v);
        if (pw_input_switch_light(&s, &light, &shown)) {
            if (light && sent < 4) colours[sent++] = s.mode; else if (!light) restored++;
        }
    }
    printf("light %d %s %s %d %u\n", sent, pw_input_switch_name(colours[0]), pw_input_switch_name(colours[1]),
           restored, (unsigned)s.count);
    return 0;
}
'''


class Runtime05Switch(unittest.TestCase):
    """0020's switch machine compiled from the patch (its added lines in native/pw_wine_display.{h,c}), and its use
    in wine64_main.c: a mixed profile (xinput with keys of its own, the app's "pad + keys") starts mixed, and a
    switch within the last one's light shows its own colour."""

    @staticmethod
    def added(text, path):
        part = next(p for p in re.split(r'(?m)^(?=diff --git )', text) if p.startswith('diff --git a/%s ' % path))
        return [line[1:] for line in part.splitlines() if line.startswith('+') and not line.startswith('+++')]

    def test_start_mode_and_light_from_the_patch(self):
        text = series('0020')[-1].read_text()
        h, c = self.added(text, 'native/pw_wine_display.h'), self.added(text, 'native/pw_wine_display.c')
        h = h[next(i for i, l in enumerate(h) if 'PS5 PC Game Launcher (input_switch)' in l):]
        h = h[:next(i for i, l in enumerate(h) if l.startswith('void pw_input_switch_colour')) + 1]
        c = c[next(i for i, l in enumerate(c) if l.startswith('void pw_input_switch_init')):]
        c = c[:next(i for i, l in enumerate(c) if l.startswith('void pw_input_switch_colour')) + 8]
        self.assertEqual(c[-1], '}')
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            (t / 'switch.h').write_text('\n'.join(h) + '\n')
            (t / 'switch.c').write_text('\n'.join(c) + '\n')
            (t / 'main.c').write_text(SWITCH_C)
            subprocess.run([CLANG, '-std=c11', '-Wall', '-Werror', '-g', *SAN, '-o', str(t / 'switch'), str(t / 'main.c')],
                           check=True)
            out = subprocess.run([str(t / 'switch')], env=ENV, capture_output=True, text=True, check=True).stdout
        self.assertEqual(out.splitlines(), ['start mixed xinput keyboard keyboard', 'light 2 mixed keyboard 1 2'])

    def test_wine64_main_uses_them(self):
        main = '\n'.join(self.added(series('0020')[-1].read_text(), 'native/wine64_main.c'))
        self.assertRegex(main, r'pw_input_switch_init\(&input_switch, pw_input_switch_start\(\(int\)game_input\.mode,\s*'
                               r'pw_game_input_binds\(&game_input\)\)')
        self.assertIn('pw_input_switch_light(&input_switch, &light, &switch_shown)', main)
        self.assertNotIn('light != switch_light', main)
        self.assertIn('PW_WINE64 input switch start=%s', main)
        doc = (ROOT / 'docs/RUNTIME_05.md').read_text()
        self.assertIn('start w trybie z profilu: `xinput`, mieszany', doc)
        self.assertIn('start=mixed', doc)


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no 0.2.0-ps5steam.5 package in .toolchain/runtime')
class Runtime05Artifacts(unittest.TestCase):
    def test_package_manifest_and_modules(self):
        # The package's own lock (the tree's moves on: 0.2.0-ps5steam.6, docs/RUNTIME_06.md).
        own = PACKAGE / 'UPSTREAM-0.2.0-ps5steam.5.json'
        pw = json.loads((own if own.is_file() else LOCK).read_text())
        package = json.loads((PACKAGE / 'package.json').read_text())
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        self.assertEqual((package['version'], manifest['version']), ('0.2.0-ps5steam.5',) * 2)
        self.assertEqual(manifest['capabilities'], [c for c in rm.CAPABILITIES if c in pw['fork']['capabilities']])
        self.assertEqual(package['eboot_sha256'], pw['fork']['eboot_sha256'])
        self.assertEqual(rm.check_document(manifest), [])
        self.assertEqual(manifest['template'], '0.2.0-ps5steam.5')
        modules = package['wine_modules']
        for name, digest in pw['wine_ps5']['modules_sha256'].items():
            self.assertEqual(modules['win/wine/lib/wine/' + name], digest, name)
        sums = (PACKAGE / 'SHA256SUMS').read_text().split()
        self.assertEqual(sums[0], package['zip_sha256'])
        files = {f['path']: f for f in manifest['files']}
        for patch in pw['fork']['patches']:
            self.assertEqual(files['ps5steam-source/' + patch['file']]['sha256'], patch['sha256'])

    def test_eboot_and_wine_modules_carry_the_contract(self):
        eboot = ROOT / '.toolchain/runtime/title-build/title/eboot.bin'
        if not eboot.is_file():
            self.skipTest('no title build')
        data = eboot.read_bytes()
        for line in (b'PW_WINE64 input switch mode=%s', b'PW_WINE64 input switch count=%u',
                     b'PW_WINE64 input switch unavailable=dualsense', b'dualsense summary reads=%llu writes=%llu',
                     b'PW_WINE64 light_bar=%02x%02x%02x', b'PW_WINE64 trigger extras=%s', b'pw_wine_dualsense_read_count'):
            self.assertIn(line, data)
        built = ROOT / '.toolchain/runtime/wine-ps5/patched'
        ntdll = next(built.glob('**/prx/ntdll.prx'), None) or next(built.glob('**/ntdll.prx'), None)
        xinput = next(built.glob('**/prx/xinput1_3.prx'), None) or next(built.glob('**/xinput1_3.prx'), None)
        if not (ntdll and xinput):
            self.skipTest('no wine-ps5 build')
        self.assertIn(b'pw_wine_dualsense_read_count', ntdll.read_bytes())
        self.assertIn(b'pw_wine_dualsense_reads', xinput.read_bytes())


if __name__ == '__main__':
    unittest.main()
