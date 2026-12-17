# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime .40: cursor overlays, live controller selection and rollback to .39."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / '.toolchain/runtime'
PATCHES = ROOT / 'third_party/prospero-win/patches'
VERSION, PREVIOUS = '0.2.0-ps5pcgl.40', '0.2.0-ps5pcgl.39'
CAPS = {123: 'hud_xl', 124: 'stall_hint', 125: 'pad_switch'}
FORK = ROOT / '.local/fork'
TITLE_BUILD = 'aa924869e60839c522a166a3ab5c602ef62c85fa'
PACKAGE = OUT / f'package/{VERSION}-in-title'
RELEASE = ROOT / f'dist/release/runtime-{VERSION}'


def sha256(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


class Runtime40(unittest.TestCase):
    def setUp(self):
        self.lock = json.loads((PATCHES.parent / 'UPSTREAM.json').read_text())
        self.fork = self.lock['fork']

    def test_patch_order_and_capabilities(self):
        for number, cap in CAPS.items():
            entry = self.fork['patches'][number - 2]  # 0009 omitted
            path = PATCHES / entry['file']
            self.assertTrue(path.name.startswith(f'{number:04d}-'))
            self.assertEqual(entry['sha256'], sha256(path))
            self.assertEqual(entry['capabilities'], [cap])
            self.assertIn(cap, self.fork['capabilities'])
            self.assertIn('From: sysophelper <sysophelper@gmail.com>', path.read_text())

    def test_controller_lifetime_fixes(self):
        entry = self.fork['patches'][124]
        path = PATCHES / entry['file']
        self.assertTrue(path.name.startswith('0126-'))
        self.assertEqual(entry['sha256'], sha256(path))
        self.assertEqual(entry['capabilities'], [])
        for name in ('pw_pad_switch_owns_hid', 'pw_trigger_extras_switch', 'refresh_raw_cache',
                     'pw_pad_route_update', 'pw_wine_set_rumble'):
            self.assertIn(name, path.read_text())

    def test_mapping_shortcut_and_identity_have_separate_controls(self):
        entry = self.fork['patches'][125]
        path = PATCHES / entry['file']
        self.assertTrue(path.name.startswith('0127-'))
        self.assertEqual(entry['sha256'], sha256(path))
        self.assertEqual(entry['capabilities'], [])
        additions = '\n'.join(line[1:] for line in path.read_text().splitlines() if line.startswith('+'))
        self.assertIn('pad_switch_on = pw_game_pad_switch(game, &game_input)', additions)
        self.assertIn('menu_mapping = switch_on && !pad_switch_on', additions)
        self.assertIn('pw_wine_dualsense_mapped(seen, &game_input, pad_idle, &state)', additions)
        self.assertRegex(additions, r'if \(!pad_switch_on\) \{\s+if .*pw_input_switch_select')

    def test_controller_output_and_startup(self):
        for number, tokens in (
            (128, ('1282-xinput-', 'pw_pad_start(', 'STATUS_ACCESS_DENIED', 'pad_pending', 'pw_wine_dualsense_output_for')),
            (129, ('pw_wine_pad_poll(&pad_route', 'output_for(pad_routed, &out)', 'pw_wine_game_motors(',
                   'pw_input_switch_pulsing(&input_switch)', 'game_frame || swapchain_frame || legacy_content')),
        ):
            entry = self.fork['patches'][number - 2]
            path = PATCHES / entry['file']
            self.assertTrue(path.name.startswith(f'{number:04d}-'))
            self.assertEqual(entry['sha256'], sha256(path))
            self.assertEqual(entry['capabilities'], [])
            added = '\n'.join(line for line in path.read_text().splitlines() if line.startswith('+'))
            for token in tokens:
                self.assertIn(token, added)
        self.assertLess(added.index('if (!gen)'), added.index('"PW_PAD_SWITCH"'))
        self.assertTrue(any(row.startswith('1282 ') for row in self.lock['wine_ps5']['wine_series']['added']))

    def test_pins_and_rollback(self):
        old = self.fork['previous'][PREVIOUS]
        self.assertEqual(old['eboot_sha256'], '7b94ff02f378bb9d717f41678974f78b98076a3350e87df48f9d078093cf6a7a')
        current = self.fork['runtime_version'] == VERSION
        build = self.fork if current else self.fork['previous'][VERSION]
        self.assertEqual(build['eboot_build_id'], TITLE_BUILD)
        wine = self.lock['wine_ps5']
        series = wine['wine_series']
        self.assertEqual(series['previous'][PREVIOUS]['patches'], 288)
        here = series if current else series['previous'].get(VERSION, series)
        self.assertEqual(here['patches'], 291)
        self.assertEqual(here['sha256'], 'ff07be2c442d12c7755e36cf70cf8b212cb98c5850ab0f8387da5e0ede8645b3')
        for arch in ('x86_64-windows', 'i386-windows'):
            for dll in ('ntdll.dll', 'xinput1_3.dll'):
                self.assertIn(f'{arch}/{dll}', wine['previous_modules_sha256'][PREVIOUS])
        for doc in ('docs/RUNTIME_40.md', 'docs/en/RUNTIME_40.md'):
            text = (ROOT / doc).read_text()
            for word in (*CAPS.values(), TITLE_BUILD, build['eboot_sha256'], f'UPSTREAM-{PREVIOUS}.json'):
                self.assertIn(word, text, doc)

    @unittest.skipUnless((FORK / '.git').exists(), 'no local fork checkout')
    def test_host(self):
        head = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=FORK, text=True).strip()
        if head != TITLE_BUILD:
            self.skipTest('the host checkout has another release')
        with tempfile.TemporaryDirectory() as temp:
            for name in ('perf_hud', 'stall', 'game_profile', 'pad_switch', 'wine_sink', 'overlay', 'wine_display'):
                exe = Path(temp) / f'test_pw_{name}'
                subprocess.run(['make', '-s', f'BUILD={temp}',
                                'CFLAGS=-O1 -g -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined',
                                str(exe)], cwd=FORK, check=True, timeout=300)
                subprocess.run([str(exe)], check=True, timeout=90, stdout=subprocess.PIPE)

    @unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no local .40 in-title package')
    def test_package(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        self.assertEqual(copy['fork']['eboot_build_id'], TITLE_BUILD)
        package = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual(package['version'], VERSION)
        self.assertEqual(package['template_version'], VERSION)
        self.assertEqual(package['zip_sha256'], sha256(PACKAGE / package['zip']))
        self.assertTrue(set(CAPS.values()) <= set(package['capabilities']))

    @unittest.skipUnless((RELEASE / 'release.json').is_file(), 'no local .40 assets')
    def test_release(self):
        info = json.loads((RELEASE / 'release.json').read_text())
        pin = (ROOT / 'src/runtime_pin_data.h').read_text()
        self.assertEqual(info['version'], VERSION)
        for label in ('zip', 'template_zip', 'manifest'):
            digest = sha256(RELEASE / info[label])
            self.assertEqual(digest, info[label + '_sha256'])
            if self.fork['runtime_version'] == VERSION:
                self.assertIn(f'#define RUNTIME_PIN_{label.upper()}_SHA256 "{digest}"', pin)
        self.assertEqual(info['pw_bin_sha256'], sha256(RELEASE / 'pw.bin'))
        if (PACKAGE / 'package.json').is_file():
            package = json.loads((PACKAGE / 'package.json').read_text())
            self.assertEqual(info['pw_bin_sha256'], package['eboot_sha256'])
            self.assertEqual(info['source_package_sha256'], package['zip_sha256'])
