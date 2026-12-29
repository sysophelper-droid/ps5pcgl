# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.23 (night 2026-11-16/17, docs/NIGHT_PLAN_2026-11-16_BC.md; docs/research/PEERS_2026-11-16.md
sections B and C): fork patches 0074-0087 - Wine's own Direct3D per game (WINE_D3D_CONFIG, Wine 1122-1123, capability
wine_d3d_config = app bit 30), the x86 translator (Playden's decimal adjust, start over, push/pop m16, PW_WOW_RETIRED_FLUSH),
descriptor loans and directory watches (Wine 1126-1128), the suspend guard, return rewind and priority ceiling (1132-1134),
input (PC5's keyboards and taps, Wine 1137-1140), the console's network tables (1142-1144), the pointer and window order
(1147-1148), small sections in direct memory (1150) and GE-Proton's video fixes (1175-1186), and fork 0088-0089: helper
processes on the title's server and programs a game starts as processes of their own (PEERS C39 P1-P3, Wine 1155-1162,
capability child_processes = app bit 29, the loader pw_child.elf beside eboot.bin; off unless PW_CHILDREN=1) - with the
lock (UPSTREAM.json) that pins them, the build script's checks, the template's registry fragments and, once built, the
package.

The fork's created files are rebuilt from the patch series (git apply of every file the series creates, in order) and the
groups' pure host tests compiled and run here with ASan/UBSan, as test_runtime21 does; files of the v0.2.0 tree the series
only changes (Makefile, build scripts, native/*, src/*, the translator) are checked in the patch text, and their host tests
run in the title and Wine builds' containers (their logs are checked when the locked build is present). Children (C39,
fork 0088-0089) were integrated after the other groups (Runtime23Children; FIRST..LAST stay the groups' 0074-0087)."""
import hashlib
import json
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'docker/runtime'))
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
OUT = ROOT / '.toolchain/runtime'
VERSION, PREVIOUS = '0.2.0-ps5steam.23', '0.2.0-ps5steam.22'
SAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
SAN_CC = ['cc', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *SAN]
RUN_ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
HAVE_CC_GIT = bool(shutil.which('cc') and shutil.which('git'))
NO_CC_GIT = 'no C compiler or git'
FIRST, LAST = 74, 87
# Fork patches of .23 by group (table order of the night plan); x86 and input delivered separate parts.
FORK23 = {74: 'wined3d', 75: 'x86', 76: 'x86', 77: 'x86', 78: 'x86', 79: 'x86', 80: 'fd', 81: 'threads', 82: 'input',
          83: 'input', 84: 'net', 85: 'cursor', 86: 'sections', 87: 'media-ge'}
# Wine patches of .23 by group, inside the reservations (1124-1125, 1129-1131, 1135-1136, 1141, 1145-1146, 1149,
# 1151-1154, 1188-1190 and 1194 stay unused; 1155-1174 are children's; 1187 and 1191-1193 came with the fold of 2026-11-17).
WINE23 = {'wined3d': (1122, 1123), 'fd': (1126, 1127, 1128), 'threads': (1132, 1133, 1134), 'input': (1137, 1138, 1139, 1140),
          'net': (1142, 1143, 1144), 'cursor': (1147, 1148), 'sections': (1150,), 'media-ge': tuple(range(1175, 1187)),
          'p-net': (1187,), 'p-media': (1191, 1192, 1193)}
UNUSED = [*range(1124, 1126), *range(1129, 1132), *range(1135, 1137), 1141, 1145, 1146, 1149, *range(1151, 1155),
          *range(1188, 1191), 1194]
# Children (PEERS C39): fork 0088 = P1 (Wine 1155-1159), 0089 = P2/P3 (Wine 1160-1162); 1163-1174 stay unused.
CHILDREN_FORK = (88, 89)
CHILDREN_WINE = {88: tuple(range(1155, 1160)), 89: (1160, 1161, 1162)}
SERIES_PATCHES = 229 + 30 + 8 + 4   # .22's Wine series + the groups' 30 + children's 8 + the fold's 4 (1187, 1191-1193)
# The fold of 2026-11-17 (phase 2, before .23 shipped): fork 0090 p-wtests (B30), 0091 p-net (B34, Wine 1187),
# 0092 p-media (C40, Wine 1191-1193), 0093 p-steam (C39 P4).
FOLD = {90: 'p-wtests', 91: 'p-net', 92: 'p-media', 93: 'p-steam'}
FORK_WINE = {74: 'wined3d', 80: 'fd', 81: 'threads', 83: 'input', 84: 'net', 85: 'cursor', 86: 'sections', 87: 'media-ge',
             91: 'p-net', 92: 'p-media'}
SYSOPHELPER = 'From: sysophelper <sysophelper@gmail.com>'
LOBATO = 'From: Leonardo Lobato <leo@lobato.org>'
BORNARADUSIN = 'From: bornaradusin <bornaradusin@users.noreply.github.com>'
PROSPERO = 'From: prospero-win <prospero-win@invalid>'
MIHAWK = 'From: Mihawk <163614687+mihawk-99@users.noreply.github.com>'
# Switches of .23: name -> (default, owner). "off": only the exact value turns it on; "on": a bug fix on by default with
# this way back (value 0); the profile's [debug] env takes every one of them (PW_ family) on any title.
SWITCHES = {'PW_WOW_RETIRED_FLUSH': ('16', 'fork 0076/0079 wowprospero.prx'), 'PW_FD_LOANS': ('on', 'Wine 1126'),
            'PW_PARK_LOCKED': ('on', 'Wine 1126'), 'PW_DIR_WATCH': ('off', 'Wine 1127-1128'),
            'PW_POLL_BUDGET_US': ('1000', 'Wine 1127'), 'PW_SAFE_SUSPEND': ('guard off, rewind on', 'Wine 1132-1133'),
            'PW_THREAD_PRIORITY_CEILING': ('off', 'Wine 1134'), 'PW_XINPUT_HID': ('off', 'Wine 1139-1140'),
            'PW_REAL_NETTABLES': ('1143 on, 1142/1144/1187 off', 'Wine 1142-1144, 1187 + title'), 'PW_WINDOW_ORDER': ('on', 'Wine 1148'),
            'PW_SMALL_SECTIONS': ('off', 'Wine 1150'), 'PW_MEDIA_GE': ('off', 'Wine 1192-1193'),
            'PW_HELPER': ('off', 'fork 0093 title, with PW_CHILDREN=1'), 'PW_HELPER_READY': ('off', 'fork 0093 title')}


def lock() -> dict:
    return json.loads(LOCK.read_text())


def is_current() -> bool:
    return lock()['fork']['runtime_version'] == VERSION


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def modules_of(wine: dict, version: str) -> dict:
    """The shipped modules' pins as runtime `version` had them: the current pins with previous_modules_sha256 of
    `version` and of every later runtime laid over them, newest first (null: not shipped then); test_runtime19's rule."""
    number = lambda v: int(v.rsplit('.', 1)[1])
    modules = dict(wine['modules_sha256'])
    for v in sorted((v for v in wine['previous_modules_sha256'] if number(v) >= number(version)), key=lambda v: -number(v)):
        for name, digest in wine['previous_modules_sha256'][v].items():
            if digest is None: modules.pop(name, None)
            else: modules[name] = digest
    return modules


# ---- the patch series ------------------------------------------------------------------------------------------------
def fork_patch(n: int) -> Path:
    return next(PATCHES.glob(f'{n:04d}-*.patch'))


def fork_text(n: int) -> str:
    return fork_patch(n).read_text()


def parts(text: str) -> dict:
    """The diff of each file in a (format-patch) patch, by path."""
    out = {}
    for part in re.split(r'(?m)^(?=diff --git )', text)[1:]:
        out[part.split()[2][2:]] = part
    return out


def added(text: str) -> list:
    """The + lines of a diff (without the +), not the +++ headers."""
    return [line[1:] for line in text.split('\n') if line.startswith('+') and not line.startswith('+++')]


def removed(text: str) -> list:
    """The - lines of a diff (without the -), not the --- headers nor format-patch's '-- ' signature line."""
    return [line[1:] for line in text.split('\n') if line.startswith('-') and not line.startswith('---') and line != '-- ']


def fork_added(path: str, numbers=range(FIRST, LAST + 1)) -> str:
    """Every line patches 0074-0087 add to a file of the fork tree (a file of the v0.2.0 tree: Makefile, build scripts)."""
    return '\n'.join(line for n in numbers for name, part in parts(fork_text(n)).items() if name == path for line in added(part))


def created_files() -> list:
    """Every file the fork's series creates (new files), in path order."""
    out = set()
    for patch in sorted(PATCHES.glob('*.patch')):
        for name, part in parts(patch.read_text(errors='replace')).items():
            if '\n--- /dev/null\n' in part.split('\n@@', 1)[0]:
                out.add(name)
    return sorted(out)


_TREE = {}


def series_tree() -> Path:
    """The files the series creates, as the patches leave them: each patch applied in order with git apply --include of
    those files, every one from 0074 on checked (--check) on the tree the one before it left."""
    if 'path' not in _TREE:
        tree = Path(tempfile.mkdtemp(prefix='runtime23-'))
        includes = [f'--include={name}' for name in created_files()]
        failures, checked = [], []
        for patch in sorted(PATCHES.glob('*.patch')):
            if int(patch.name[:4]) >= FIRST:
                r = subprocess.run(['git', 'apply', '--check', *includes, str(patch)], cwd=tree, capture_output=True, text=True)
                if r.returncode:
                    failures.append((patch.name, r.stderr[-400:]))
                checked.append(int(patch.name[:4]))
            r = subprocess.run(['git', 'apply', *includes, str(patch)], cwd=tree, capture_output=True, text=True)
            if r.returncode:
                failures.append((patch.name, r.stderr[-400:]))
        _TREE.update(path=tree, failures=failures, checked=checked)
    return _TREE['path']


def tearDownModule():
    if 'path' in _TREE:
        shutil.rmtree(_TREE['path'], ignore_errors=True)


def wine_patch(n: int) -> str:
    """Wine patch n as the series adds it to wine/patches/."""
    (path,) = (series_tree() / 'wine/patches').glob(f'{n}-*.patch')
    return path.read_text()


def wine_files(text: str) -> list:
    return list(parts(text))


def wine_added(n: int, path: str = None) -> str:
    text = wine_patch(n)
    return '\n'.join(line for name, part in parts(text).items() if path in (None, name) for line in added(part))


def run_host(test, cmd, cwd, expect, env=None):
    """Compile (cmd, without -o) and run a host test in cwd; its stdout must hold expect."""
    exe = Path(cwd) / ('bin-' + Path([c for c in cmd if c.endswith('.c')][0]).stem)
    build = subprocess.run([*cmd, '-o', str(exe)], cwd=cwd, capture_output=True, text=True)
    test.assertEqual(build.returncode, 0, build.stderr[-3000:])
    out = subprocess.run([str(exe)], cwd=cwd, capture_output=True, text=True, env=env or RUN_ENV, timeout=600)
    test.assertEqual(out.returncode, 0, (out.stdout + out.stderr)[-3000:])
    test.assertIn(expect, out.stdout + out.stderr)
    return out.stdout


# ---- the lock --------------------------------------------------------------------------------------------------------
class Runtime23Lock(unittest.TestCase):
    def test_version_previous_pins_and_capability(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS], {'eboot_sha256': '1ef231826749855823c04e62ed75f20ce0d7c37ea0977a5f62c09edfc8861839',
                                                     'eboot_build_id': 'e6e31c38c0fb53e19b91f4b1fc3b01f2d7340074'})   # .22
        template = lock()['build']['template']
        self.assertEqual(template['previous_zip_sha256'][PREVIOUS], 'd55bd8f6f11be7e2acc444c4eabe210949e740a964a08ff7a6f6e4c0b4d49701')
        caps = fork['capabilities']
        self.assertIn('wine_d3d_config', caps)
        self.assertEqual(len(caps), len(set(caps)))
        import runtime_manifest
        self.assertTrue(set(caps) <= set(runtime_manifest.CAPABILITIES))
        names = list(runtime_manifest.CAPABILITIES)
        self.assertEqual(names[names.index('game_locale') + 1], 'wine_d3d_config')
        # The app's name and bit (src/runtime_prospero.[ch], app-core): bit 30; bit 29 stays children's (child_processes).
        app = (ROOT / 'src/runtime_prospero.c').read_text()
        self.assertIn('{"wine_d3d_config",RUNTIME_CAP_WINE_D3D_CONFIG}', app)
        self.assertRegex((ROOT / 'src/runtime_prospero.h').read_text(), r'RUNTIME_CAP_WINE_D3D_CONFIG=1u<<30\b')
        ours = {c for p in fork['patches'] if FIRST <= int(p['file'][:4]) <= LAST for c in p['capabilities']}
        self.assertEqual(ours, {'wine_d3d_config'})

    def test_title_pins(self):
        fork = lock()['fork']
        title = fork if is_current() else fork['previous'][VERSION]
        if not title['eboot_sha256']:
            self.skipTest('the title of .23 is not pinned yet (runtime_build.py pin)')
        self.assertEqual((title['eboot_sha256'], title['eboot_build_id']), (EBOOT_SHA256, EBOOT_BUILD_ID))

    def test_every_fork_patch_is_pinned_in_order(self):
        fork = lock()['fork']
        files = sorted(p.name for p in PATCHES.glob('*.patch'))
        numbers = [int(f[:4]) for f in files]
        self.assertEqual([n for n in numbers if PREVIOUS_LAST < n <= LAST], list(range(FIRST, LAST + 1)))
        self.assertTrue(all(n > LAST for n in numbers[numbers.index(LAST) + 1:]))   # later releases (children: 0088+)
        self.assertEqual([p['file'] for p in fork['patches']], files)
        for entry in fork['patches']:
            self.assertEqual(sha256(PATCHES / entry['file']), entry['sha256'], entry['file'])
        caps = {int(p['file'][:4]): p['capabilities'] for p in fork['patches'] if FIRST <= int(p['file'][:4]) <= LAST}
        self.assertEqual(caps, {n: (['wine_d3d_config'] if n == 74 else []) for n in range(FIRST, LAST + 1)})
        origin = {int(p['file'][:4]): p['origin'] for p in fork['patches']}
        for n, needle in ((74, 'bornaradusin/PC5 3a2decc'), (75, 'ab6fc6ec93b252e2f6ebd15b2cc95f4a5c370754'),
                          (76, '74fa4b049bb4b68abff34d92e74da8ed9761755a'), (77, '993297ad6a5a20d04098ab3aeca202b70fdca3b8'),
                          (79, 'PW_WOW_RETIRED_FLUSH'), (80, '1922abe'), (80, 'PW_FD_LOANS'), (81, 'MihawkOS ee6f530'),
                          (81, '1132 rebased on 1126'), (82, 'bornaradusin/PC5 3a2decc'), (83, '#746'), (84, '7tg/sahin'),
                          (84, 'partial'), (85, 'd9c00be'), (86, '5234b4b'), (87, 'GE-Proton'), (87, 'PW_MEDIA_GE not implemented')):
            self.assertIn(needle, origin[n], n)
        for n in range(FIRST, LAST + 1):
            self.assertIn('LGPL-2.1-or-later', origin[n], n)
            self.assertIn('PEERS', origin[n], n)

    def test_wine_series_and_modules(self):
        wine = lock()['wine_ps5']
        series = wine['wine_series']['previous'].get(VERSION, wine['wine_series'])   # .23's: current, or kept by a later one
        self.assertEqual(series['patches'], 229 + sum(len(v) for v in WINE23.values()) + sum(len(v) for v in CHILDREN_WINE.values()))
        self.assertEqual(series['patches'], SERIES_PATCHES)   # 271
        if series['sha256']:
            self.assertEqual(series['sha256'], WINE_SERIES_SHA256)
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS],
                         {'patches': 229, 'sha256': 'e44cdcfbdd92cc1e35e494eabaf8355192e444665ced6a4903048a239180c88d'})
        pins = modules_of(wine, VERSION)
        ship, sizes = sorted(pins), wine['modules_size']
        self.assertLessEqual(set(ship), set(sizes))
        if is_current():
            self.assertEqual(set(ship), set(wine['ship'])); self.assertEqual(set(ship), set(wine['modules_sha256']))
        old = wine['previous_modules_sha256'][PREVIOUS]
        # New in ship: the translator (item 29 lives in wowprospero.prx, not in the title) and the media modules of 1175-1184
        # (the release has them: they replace its copies, so they are not "added").
        new = ['x86_64-unix/wowprospero.prx', *[f'{a}-windows/{m}.dll' for a in ('i386', 'x86_64')
                                                 for m in ('amstream', 'qasf', 'mfmediaengine')]]
        for path in new:
            self.assertIn(path, ship)
            self.assertIsNone(old[path], path)
            self.assertNotIn(path, wine['added'])
        for path, digest in CHANGED.items():
            self.assertIn(path, old, path)
            self.assertNotEqual(pins[path], old[path], path)                         # changed by .23
            self.assertEqual(pins[path], digest, path)
        self.assertEqual(set(old), set(CHANGED) | set(new))
        for path, digest in old.items():
            if digest is not None:
                self.assertEqual(modules_of(wine, PREVIOUS)[path], digest, path)     # .22's module kept for the way back
        if lock()['fork']['eboot_sha256'] or not is_current():                  # written by runtime_build.py pin
            self.assertIn(f'runtime_{VERSION}', wine['checks'])

    def test_registry_fragments(self):
        pw = lock()
        registries = pw['build']['template']['registries']
        # .23's fragment last, or followed only by later releases' (0.2.0-ps5pcgl.39: prefix-cjk.reg)
        self.assertTrue(set(registries[registries.index('prefix-wgi.reg') + 1:]) <= {'prefix-cjk.reg'}, registries)
        wgi = (ROOT / 'docker/runtime/prefix-wgi.reg').read_bytes()
        (entry,) = pw['components']['wgi_registry']['files_in_repo']
        self.assertEqual((entry['path'], entry['to'], entry['sha256']), ('docker/runtime/prefix-wgi.reg', 'prefix-wgi.reg',
                                                                         hashlib.sha256(wgi).hexdigest()))
        for view in ('Software\\\\Microsoft', 'Software\\\\Wow6432Node\\\\Microsoft'):
            for cls in ('ArcadeStick', 'FlightStick'):
                key = f'[{view}\\\\WindowsRuntime\\\\ActivatableClassId\\\\Windows.Gaming.Input.{cls}]'.encode()
                self.assertIn(key, wgi)
        self.assertEqual(wgi.count(b'"DllPath"="C:\\\\windows\\\\system32\\\\windows.gaming.input.dll"'), 4)
        media = (ROOT / 'docker/runtime/prefix-media.reg').read_bytes()
        (entry,) = [e for e in pw['components']['media']['files_in_repo'] if e['path'] == 'docker/runtime/prefix-media.reg']
        self.assertEqual(entry['sha256'], hashlib.sha256(media).hexdigest())
        self.assertEqual(pw['components']['media']['registry']['sections'], 68)
        for view in ('CLSID', 'Wow6432Node\\\\CLSID'):
            self.assertIn(f'[Software\\\\Classes\\\\{view}\\\\{{1643E180-90F5-11CE-97D5-00AA0055595A}}\\\\InprocServer32]'.encode(), media)
        self.assertNotIn(b'Instance\\\\{1643E180', media)                         # no FilterData: never auto-inserted
        self.assertEqual(media.count(b'@="C:\\\\windows\\\\system32\\\\quartz.dll"'), 2)

    def test_built_modules_match_the_pins(self):
        """The patched Wine build of this checkout (.toolchain/runtime/wine-ps5/patched), when it is .23's: every shipped
        module's digest, the strings build-wine-ps5.sh checks for the new patches and its host tests."""
        out = OUT / 'wine-ps5/patched'
        wine = lock()['wine_ps5']
        pins = modules_of(wine, VERSION)
        sums = out / 'SHA256SUMS'
        if not sums.is_file() or pins['x86_64-unix/ntdll.prx'] not in sums.read_text():
            self.skipTest('no Wine build of .23 here')
        built = {line.split()[1]: line.split()[0] for line in sums.read_text().splitlines() if line.strip()}
        for path, digest in pins.items():
            arch, name = path.split('/', 1)
            key = f'prx/{name}' if arch == 'x86_64-unix' else f'pe/{path}'
            if key in built:
                self.assertEqual(built[key], digest, path)
            else:
                self.assertEqual(arch, 'x86_64-unix', path)
        checks = (out / 'checks.txt').read_text()
        self.assertIn(f'series: {SERIES_PATCHES} patches, sha256 {WINE_SERIES_SHA256}', checks)
        for line in ('server: PW_FD_LOANS', 'server: PW_PARK_LOCKED', 'server: PW_DIR_WATCH', 'server: PW_POLL_BUDGET_US',
                     'server: release_fd_loan', 'PW_SAFE_SUSPEND', 'server: PW_THREAD_PRIORITY_CEILING', 'PW_SMALL_SECTIONS',
                     'server: pw_wineserver_section_callbacks', 'win32u: PW_WINDOW_ORDER', 'wow: PW_WOW_RETIRED_FLUSH',
                     'wow: retired_flushes=', 'wined3d: Failed to present the front buffer', 'nsi: PW_REAL_NETTABLES',
                     'nsi: WINE_PS5_NETCTL', 'iphlpapi: PW_REAL_NETTABLES', 'quartz: Color Space Converter',
                     'qasf: Failed to set compressed delivery', 'qasf: the reader delivers all streams alike',
                     'winegstreamer: transform.transform_cs', 'mfmediaengine: Live stream selection', 'xinput-hid: PW_XINPUT_HID',
                     'xinput-hid: \\Device\\PwXusbHid', 'ntdll-xinput-hid: PW_XINPUT_HID', 'wgi: Windows.Gaming.Input.ArcadeStick',
                     'wgi: Windows.Gaming.Input.FlightStick', 'nsi: 1187', 'mfreadwrite: 1192'):
            self.assertIn('\n' + line + '\n', checks)
        log = (out / 'host_tests.log').read_text()
        for line in (f'wine ps5 patch series passed: {SERIES_PATCHES} patch(es)', 'wine d3d config passed', 'pw_fd_loans: park rule, loans',
                     'suspend guard passed', 'thread priority passed', 'test_pw_mapvk: ok', 'test_pw_xinput_hid: ok',
                     'ps5 usb keyboard and mouse passed', 'test_pw_netctl: ok', 'test_pw_netctl_ps5: ok', 'test_pw_screen_layout: ok',
                     'pw_small_sections tests passed', 'pw_wine_sections tests passed', 'wine dmem sections passed',
                     'test_pw_media_ge: ok', 'test_pw_nettables: ok'):
            self.assertIn(line, log)

    def test_build_scripts_check_the_new_patches(self):
        script = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        loop = re.search(r'for test in (test_pw_net .*?); do', script, re.S).group(1).split()
        for test in ('test_pw_wine_d3d_config', 'test_pw_fd_loans', 'test_pw_suspend_guard', 'test_pw_thread_priority',
                     'test_pw_wine_heap', 'test_pw_mapvk', 'test_pw_xinput_hid', 'test_pw_hid_ps5', 'test_pw_netctl',
                     'test_pw_netctl_ps5', 'test_pw_screen_layout', 'test_pw_small_sections', 'test_pw_wine_sections',
                     'test_pw_wine_dmem_sections', 'test_pw_media_ge', 'test_pw_nettables'):
            self.assertIn(test, loop)
        for needle in ('wineserver.prx lacks $name (Wine 1126-1128)', "wineserver.prx lacks Wine 1128's message",
                       'ntdll.prx does not read PW_SAFE_SUSPEND (Wine 1132-1133)', 'PW_THREAD_PRIORITY_CEILING (Wine 1134)',
                       'ntdll.prx does not read PW_SMALL_SECTIONS (Wine 1150)', 'pw_wineserver_section_callbacks (Wine 1150)',
                       'win32u.prx does not read PW_WINDOW_ORDER (Wine 1148)', 'PW_WOW_RETIRED_FLUSH (fork 0079)',
                       "xinput1_3.dll lacks the Xbox HID gamepad (Wine 1139)", 'ArcadeStick/FlightStick (Wine 1138)',
                       'wined3d.dll lacks Wine 1123', 'nsi.dll does not read PW_REAL_NETTABLES (Wine 1142)',
                       'quartz.dll lacks the Color Space Converter (Wine 1177)', 'qasf.dll lacks compressed ASF streams (Wine 1180)',
                       'winegstreamer.dll lacks Wine 1176', 'mfmediaengine.dll lacks Wine 1184',
                       'for module in amstream qasf mfmediaengine; do',
                       'nsi.dll has no TCP/UDP table source plumbing (Wine 1187)',
                       "mfreadwrite.dll lacks GE-Proton's source reader (Wine 1191-1192)"):
            self.assertIn(needle, script)
        self.assertIn('for name in PW_FD_LOANS PW_PARK_LOCKED PW_DIR_WATCH PW_POLL_BUDGET_US release_fd_loan; do', script)
        self.assertNotIn('WINE_PS5_FD_LOANS', script)


# ---- the series applies; the Wine patches of each group; authorship --------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Series(unittest.TestCase):
    def test_patches_apply_in_order(self):
        series_tree()
        self.assertEqual(_TREE['failures'], [])
        self.assertEqual(_TREE['checked'][:LAST - FIRST + 1], list(range(FIRST, LAST + 1)))

    def test_wine_patches_of_each_group(self):
        names = sorted(p.name for p in (series_tree() / 'wine/patches').glob('1*.patch'))
        numbers = [int(n[:4]) for n in names]
        ours = sorted(n for v in WINE23.values() for n in v)
        self.assertEqual([n for n in numbers if 1122 <= n <= 1194 and not 1155 <= n <= 1174], ours)
        self.assertFalse(set(numbers) & set(UNUSED))
        for fork, group in FORK_WINE.items():
            text = fork_text(fork)
            for n in WINE23[group]:
                self.assertRegex(text, rf'\+\+\+ b/wine/patches/{n}-', (fork, n))
        for name in (n for n in names if int(n[:4]) in ours):
            text = (series_tree() / 'wine/patches' / name).read_text()
            self.assertRegex(text, r'(?m)^Subject: \[PATCH\] ', name)
            self.assertRegex(name, r'^[0-9]{4}-[a-z0-9][a-z0-9-]*\.patch$')

    def test_fork_patch_authorship(self):
        for n in range(FIRST, LAST + 1):
            text = fork_text(n)
            author = LOBATO if n in (75, 76, 77) else BORNARADUSIN if n == 82 else SYSOPHELPER
            self.assertIn('\n' + author + '\n', text, n)
        for n in (75, 76, 77):
            self.assertIn('Ported from leolobato/prospero-win', fork_text(n))
        self.assertIn('Ported from PC5 (bornaradusin/PC5 3a2decc', fork_text(82))

    def test_wine_patch_authorship(self):
        authors = {1122: BORNARADUSIN, 1123: BORNARADUSIN, 1126: PROSPERO, 1127: PROSPERO, 1128: MIHAWK, 1132: MIHAWK,
                   1133: 'From: PS5_Proton <local>', 1134: MIHAWK, 1137: PROSPERO, 1138: PROSPERO, 1139: SYSOPHELPER,
                   1140: SYSOPHELPER, 1142: SYSOPHELPER, 1143: SYSOPHELPER, 1144: SYSOPHELPER, 1147: PROSPERO, 1148: PROSPERO,
                   1150: PROSPERO, 1175: 'From: GloriousEggroll <gloriouseggroll@gmail.com>', 1176: SYSOPHELPER,
                   1177: 'From: GloriousEggroll <gloriouseggroll@gmail.com>', 1178: 'From: GloriousEggroll <gloriouseggroll@gmail.com>',
                   1179: 'From: Proton GE Team <proton-ge@example.com>', 1180: 'From: GloriousEggroll <gloriouseggroll@gmail.com>',
                   1181: 'From: GloriousEggroll <gloriouseggroll@proton.me>', 1182: MIHAWK,
                   1183: 'From: Proton GE Team <proton-ge@example.com>', 1184: 'From: GloriousEggroll <gloriouseggroll@proton.me>',
                   1185: 'From: GloriousEggroll <gloriouseggroll@proton.me>', 1186: SYSOPHELPER,
                   1187: SYSOPHELPER, 1191: 'From: GloriousEggroll <gloriouseggroll@gmail.com>', 1192: SYSOPHELPER,
                   1193: SYSOPHELPER}
        self.assertEqual(sorted(authors), sorted(n for v in WINE23.values() for n in v))
        for n, author in authors.items():
            text = wine_patch(n)
            self.assertEqual(text.split('\n')[1], author, n)
            if author != SYSOPHELPER or n in (1176, 1186):                          # ports (1176/1186 adapted by us)
                self.assertIn('LGPL-2.1-or-later', text, n)
                self.assertRegex(text, r'Ported (to PS5 PC Game Launcher|from)', n)


# ---- PEERS 27: Wine's own Direct3D (fork 0074, Wine 1122-1123) -------------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Wined3d(unittest.TestCase):
    def test_fork_patch(self):
        text = fork_text(74)
        self.assertIn('Wine patches 1122-1123', text.split('\n\n', 1)[0])
        files = parts(text)
        for path in ('src/pw_wine_d3d_config.h', 'tests/test_pw_wine_d3d_config.c',
                     'wine/patches/1122-wined3d-a-16-bit-back-buffer-presents-through-an-8-bit-vulkan-swapchain.patch',
                     'wine/patches/1123-wined3d-a-front-buffer-drawn-to-on-the-vulkan-renderer-is-presented.patch'):
            self.assertIn(path, files)
        profile = '\n'.join(added(files['src/pw_game_profile.c']))
        self.assertIn('#include "pw_wine_d3d_config.h"', profile)
        self.assertIn('same(value, name_length, "WINE_D3D_CONFIG")', profile)
        self.assertIn('pw_wine_d3d_config_parse(', profile)
        makefile = fork_added('Makefile', [74])
        self.assertIn('test_rule,test_pw_wine_d3d_config,tests/test_pw_wine_d3d_config.c', makefile)

    def test_wine_patches(self):
        p = wine_patch(1122)
        self.assertEqual(wine_files(p), ['dlls/wined3d/swapchain.c'])
        a = wine_added(1122)
        self.assertIn('case VK_FORMAT_R5G6B5_UNORM_PACK16:', a); self.assertIn('case VK_FORMAT_A1R5G5B5_UNORM_PACK16:', a)
        self.assertIn('Ported to PS5 PC Game Launcher as Wine patch 1122 from PC5', p); self.assertIn('0904', p)
        p = wine_patch(1123)
        self.assertEqual(wine_files(p), ['dlls/wined3d/swapchain.c', 'dlls/wined3d/texture_vk.c', 'dlls/wined3d/wined3d_vk.h'])
        self.assertIn('wined3d_swapchain_vk_present_front_buffer', wine_added(1123))
        texture = wine_added(1123, 'dlls/wined3d/texture_vk.c')
        self.assertEqual(texture.count('texture->swapchain->front_buffer'), 2)              # prepare and load (review)
        self.assertIn('if (!texture->swapchain || texture != texture->swapchain->front_buffer)', texture)
        self.assertEqual(texture.count('case WINED3D_LOCATION_DRAWABLE:'), 2)
        self.assertEqual(len(added(parts(p)['dlls/wined3d/texture_vk.c'])), 21)
        self.assertIn('one guard added in review', p)
        self.assertIn('Wine patch 1123 from PC5', p); self.assertIn('1003', p)
        for n in (1122, 1123):
            self.assertNotIn('getenv( "PW_', wine_patch(n))                         # only under renderer=vulkan: no switch

    def test_host_test(self):
        run_host(self, [*SAN_CC, 'tests/test_pw_wine_d3d_config.c'], series_tree(), 'wine d3d config passed')

    def test_title_and_app_grammars_agree(self):
        """The app's prospero_env_wine_d3d_config (src/prospero_env.h) and the title's pw_wine_d3d_config_parse take exactly
        the same values (the review's differential, smaller)."""
        harness = r'''
#include "pw_wine_d3d_config.h"
#include "prospero_env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const char *const atoms[] = {"renderer","VideoMemorySize","csmt","Renderer","shader_backend","=","==",",",",,",";",
 "vulkan","gl","no3d","gdi","opengl","0","1","2","0x1","256","255","2048","02048","16384","16385","100000","-1","x",""};
int main(void){
    unsigned long n=0,bad=0,taken=0;char buf[128];srand(23);
    for(int it=0;it<200000;it++){int k=1+rand()%9;buf[0]=0;
        for(int p=0;p<k;p++){const char *a=atoms[rand()%(int)(sizeof atoms/sizeof *atoms)];if(strlen(buf)+strlen(a)<sizeof buf-1)strcat(buf,a);}
        int t=pw_wine_d3d_config_parse(buf,strlen(buf),NULL),a=prospero_env_wine_d3d_config(buf);n++;taken+=!!t;bad+=!!t!=!!a;}
    const char *items[]={"renderer=vulkan","renderer=gl","renderer=no3d","VideoMemorySize=2048","VideoMemorySize=256","csmt=0","csmt=1"};
    for(int i=0;i<8;i++)for(int j=0;j<8;j++)for(int k=0;k<8;k++){int c=0,ix[3]={i,j,k};buf[0]=0;
        for(int q=0;q<3;q++)if(ix[q]<7){if(c++)strcat(buf,",");strcat(buf,items[ix[q]]);}
        int t=pw_wine_d3d_config_parse(buf,strlen(buf),NULL),a=prospero_env_wine_d3d_config(buf);n++;taken+=!!t;bad+=!!t!=!!a;}
    printf("checked %lu taken %lu mismatches %lu\n",n,taken,bad);return bad!=0;}
'''
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / 'h.c').write_text(harness)
            out = run_host(self, [*SAN_CC, f'-I{series_tree() / "src"}', f'-I{ROOT / "src"}', 'h.c'], tmp, 'mismatches 0')
            self.assertNotIn(' taken 0 ', out)


# ---- PEERS 29: the x86 translator (fork 0075-0079) -------------------------------------------------------------------
class Runtime23X86(unittest.TestCase):
    def test_ports_and_ours(self):
        subjects = {75: 'translator: run the decimal-adjust instructions',
                    76: 'translator: start over when one PC piles up retired blocks',
                    77: 'translator: push and pop a word from memory',
                    78: "ps5steam: the translator's decimal adjust against the processor, and its start over at its threshold",
                    79: "ps5steam: PW_WOW_RETIRED_FLUSH, the way back from the translator's start over"}
        for n, subject in subjects.items():
            head = ' '.join(fork_text(n).split('\n\n', 1)[0].split())
            self.assertIn(subject, head, n)
        for n, sha in ((75, 'ab6fc6ec93b252e2f6ebd15b2cc95f4a5c370754'), (76, '74fa4b049bb4b68abff34d92e74da8ed9761755a'),
                       (77, '993297ad6a5a20d04098ab3aeca202b70fdca3b8')):
            self.assertIn(f'Ported from leolobato/prospero-win {sha}', fork_text(n))
            self.assertIn('LGPL-2.1-or-later', fork_text(n))
        for n in range(75, 80):
            self.assertNotIn('wine/patches/', fork_text(n))                           # the translator only, no Wine patch

    def test_hunks(self):
        hostexec = fork_added('src/pw_x86_hostexec.c', range(75, 80))
        self.assertIn('static int bcd_form(', hostexec)
        self.assertIn('bcd_form(s, src, n) == PW_OK', hostexec)
        self.assertIn('src[at] == 0x66', hostexec)
        header = fork_added('src/pw_x86_engine.h', range(75, 80))
        for needle in ('PW_X86_ENGINE_RETIRED_PER_PC', 'flush_wanted', 'retired_flushes', 'retired_per_pc',
                       'int pw_x86_engine_set_retired_flush(PwX86Engine *', 'pw_x86_engine_retired_flush_option'):
            self.assertIn(needle, header)
        engine = fork_added('src/pw_x86_engine.c', range(75, 80))
        self.assertIn('if(engine->flush_wanted)returnPW_ERR_LIMIT;', engine.replace(' ', ''))
        self.assertIn('PW_ERR_PRECONDITION', engine)
        unix = fork_added('wine/wowprospero/unix.c', range(75, 80))
        self.assertIn('retired_flushes=%llu', unix)
        self.assertIn('getenv( "PW_WOW_RETIRED_FLUSH" )', unix)
        self.assertIn('wowprospero: PW_WOW_RETIRED_FLUSH=', unix)
        self.assertIn('pw_x86_engine_set_retired_flush', unix)
        self.assertIn('python3 tests/test_x86_decimal_differential.py', fork_added('Makefile', range(75, 80)))
        self.assertIn('tests/test_x86_decimal_differential.py', fork_added('PUBLICATION_ALLOWLIST.txt', range(75, 80)))
        smc = fork_added('tests/test_pw_x86_smc.c', range(75, 80))
        for needle in ('test_rewritten_every_time', 'test_retired_flush_setting', 'test_retired_flush_option'):
            self.assertIn(needle, smc)
        self.assertIn('test_decimal_adjust_exhaustive', fork_added('tests/test_pw_x86_hostexec.c', range(75, 80)))
        self.assertIn('test_decimal_adjust', fork_added('tests/test_pw_x86_reencode.c', range(75, 80)))

    def test_option_rule(self):
        """pw_x86_engine_retired_flush_option as its tests describe it: digits only, 0 or 2-65536, else 16."""
        engine = fork_added('src/pw_x86_engine.c', range(75, 80))
        self.assertIn('uint32_t pw_x86_engine_retired_flush_option(const char *text)', engine)
        self.assertIn('65536', engine)


# ---- PEERS 30: descriptor loans and directory watches (fork 0080, Wine 1126-1128) -------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Fd(unittest.TestCase):
    def test_files_and_build(self):
        files = parts(fork_text(80))
        for path in ('wine/patches/1126-server-ntdll-ps5-lend-descriptors-until-they-are-closed.patch',
                     'wine/patches/1127-server-ps5-watch-many-directories.patch',
                     'wine/patches/1128-server-ps5-see-watched-directories-change-at-once.patch',
                     'wine/ps5/files/pw_fd_loans.h', 'tests/test_pw_fd_loans.c'):
            self.assertIn(path, files)
        for script in ('tools/build_wine_ps5.sh', 'tools/build_host_wine.sh'):
            text = fork_added(script, [80])
            self.assertIn('cp "$root/wine/ps5/files/pw_fd_loans.h" "$tree/server/pw_fd_loans.h"', text)
            self.assertIn('cp "$root/wine/ps5/files/pw_fd_loans.h" "$tree/dlls/ntdll/unix/pw_fd_loans.h"', text)
            self.assertIn('"$root/wine/ps5/files/pw_fd_loans.h"', text.split('cp "$root/wine/ps5/files/pw_fd_loans.h" "$tree/dlls/ntdll/unix', 1)[1])
        self.assertIn('test_rule,test_pw_fd_loans,tests/test_pw_fd_loans.c,-pthread', fork_added('Makefile', [80]))

    def test_1126(self):
        p = wine_patch(1126)
        self.assertIn('Ported to PS5 PC Game Launcher as Wine patch 1126 from', p)
        self.assertIn('leolobato/prospero-win 1922abe and bd2da43', ' '.join(p.split()))
        protocol = parts(p)['server/protocol.def']
        last = protocol.split('\n@@')[-1]
        self.assertIn('+@REQ(release_fd_loan)', last)
        self.assertFalse([l for l in last.split('+@REQ(release_fd_loan)', 1)[1].split('\n') if l[:1] in (' ', '-')])
        self.assertIn('+    unsigned int loan;', protocol)
        header = parts(p)['include/wine/server_protocol.h']
        self.assertIn('+    REQ_release_fd_loan,\n     REQ_NB_REQUESTS', header)
        self.assertIn('-#define SERVER_PROTOCOL_VERSION 961', header); self.assertIn('+#define SERVER_PROTOCOL_VERSION 962', header)
        self.assertIn('+DECL_HANDLER(release_fd_loan);', parts(p)['server/request_handlers.h'])
        ntdll = '\n'.join(line for name, t in parts(p).items() if name.startswith('dlls/ntdll/unix/') for line in added(t))
        self.assertIn('void server_put_unix_fd( int fd )', ntdll)
        self.assertIn('void server_move_unix_fd_loan( int from, int to )', ntdll)
        removed_closes = sum(1 for name, t in parts(p).items() if name.startswith('dlls/ntdll/unix/')
                             for l in removed(t) if re.search(r'needs_close\)\s*close\(', l))
        added_puts = sum(1 for name, t in parts(p).items() if name.startswith('dlls/ntdll/unix/')
                         for l in added(t) if re.search(r'needs_close\)\s*server_put_unix_fd\(', l))
        self.assertEqual((removed_closes, added_puts), (66, 66))
        fd = '\n'.join(added(parts(p)['server/fd.c']))
        for needle in ('ps5_lend_fd', 'ps5_give_back', 'DECL_HANDLER(release_fd_loan)', 'pw_fd_park_check', '"PW_FD_LOANS"',
                       '"PW_PARK_LOCKED"', 'inode_has_host_locks', 'pw_fd_reopen_access', 'pw_fd_reopen_accept',
                       'ps5_lend_fd( fd, current->process )', 'static void ps5_release_process_loans( struct process *process )',
                       'ps5_release_process_loans( process );', 'lent=%u locked=%u loans=%u ext'):
            self.assertIn(needle, fd)
        self.assertNotIn('WINE_PS5_FD_LOANS', p); self.assertNotIn('WINE_PS5_PARK_LOCKED', p)   # renamed into PW_ (integration)
        self.assertIn('    if (!force && fd->ps5_lent_ms && ps5_now_ms() - fd->ps5_lent_ms < PS5_LENT_GRACE_MS) return 0;',
                      removed(parts(p)['server/fd.c']))

    def test_1127_1128(self):
        p = wine_patch(1127)
        a = wine_added(1127)
        for needle in ('"PW_DIR_WATCH"', 'set_fd_watched_by_name', 'ps5_track_directory',
                       'pw_dir_poll_budget_us( ps5_dir_watch_enabled(), getenv( "PW_POLL_BUDGET_US" ) )', 'poll_tick',
                       'pw_dir_poll_incomplete( errno )'):
            self.assertIn(needle, a)
        self.assertIn('static void poll_timeout( void *private )', removed(p))
        p = wine_patch(1128)
        a = wine_added(1128)
        for needle in ('EVFILT_VNODE', 'create_anonymous_fd( &vnode_fd_ops', 'get_fd_fixed_unix_fd', 'pw_dir_vnode_eligible',
                       '"wine-ps5: directory changes by %s\\n"'):
            self.assertIn(needle, a)
        self.assertNotIn('server/request.c', wine_files(p))
        self.assertIn('mihawk-99/PS5_MihawkOS ee6f530', ' '.join(p.split()))

    def test_host_test(self):
        run_host(self, [*SAN_CC, '-pthread', 'tests/test_pw_fd_loans.c'], series_tree(),
                 'pw_fd_loans: park rule, loans, client table, the append model and the watch schedule passed')


# ---- PEERS 31: suspend guard, return rewind, priority ceiling (fork 0081, Wine 1132-1134) ----------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Threads(unittest.TestCase):
    def test_wine_patches(self):
        p = wine_patch(1132)
        self.assertEqual(wine_files(p), ['dlls/ntdll/unix/file.c', 'dlls/ntdll/unix/signal_x86_64.c', 'dlls/ntdll/unix/sync.c'])
        a = wine_added(1132)
        for needle in ('getenv( "PW_SAFE_SUSPEND" )', 'pw_wine_heap_set_guard( ps5_suspend_guard_enter, ps5_suspend_guard_leave )',
                       'pw_cwd_set_guard( ps5_suspend_guard_enter, ps5_suspend_guard_leave )', 'ps5_guarded_lock( &write_gather_mutex )',
                       'ps5_guarded_lock( &read_ahead_mutex )', 'ps5_suspend_guard_drop()', 'suspend_depth', 'suspend_pending'):
            self.assertIn(needle, a)
        self.assertEqual(a.count('if (pw_suspend_deferred( data, signal ))'), 2)
        self.assertEqual(a.count('ps5_guarded_lock( &dir_prefix_mutex )'), 2)
        # rebased on 1126: the loan moves to write-gather's copy, then the guarded lock
        self.assertIn(' server_move_unix_fd_loan( fd, copy );\n-    mutex_lock( &write_gather_mutex );\n'
                      '+    ps5_guarded_lock( &write_gather_mutex );', p)
        p = wine_patch(1133)
        self.assertEqual(wine_files(p), ['dlls/ntdll/unix/signal_x86_64.c'])
        a = wine_added(1133)
        for label in ('rax_in_r11', 'rax_back', 'r15_loaded', 'rip_in_r10'):
            self.assertIn(f'__wine_syscall_dispatcher_return_{label}', a)
        self.assertIn('RIP_sig(sigcontext) = (ULONG_PTR)__wine_syscall_dispatcher_return;', a)
        p = wine_patch(1134)
        self.assertEqual(wine_files(p), ['server/thread.c'])
        a = wine_added(1134)
        for needle in ('getenv( "PW_THREAD_PRIORITY_CEILING" )', '#include "pw_thread_priority.h"',
                       'C_ASSERT( PW_PRIORITY_REALTIME_BASE == LOW_REALTIME_PRIORITY );', 'pw_sched_mode( ps5_priority_floor, ps5_scheduling )'):
            self.assertIn(needle, a)
        for n in (1132, 1133, 1134):
            self.assertIn('Ported from MihawkOS ee6f530 wine/patches/', ' '.join(wine_patch(n).split()), n)
            self.assertIn(f'Ported to PS5 PC Game Launcher as Wine patch {n}', ' '.join(wine_patch(n).split()), n)

    def test_fork_files(self):
        text = fork_text(81)
        files = parts(text)
        for path in ('wine/ps5/threads/pw_suspend_guard.h', 'wine/ps5/threads/pw_thread_priority.h', 'tests/test_pw_suspend_guard.c',
                     'tests/test_pw_thread_priority.c'):
            self.assertIn(path, files)
        script = fork_added('tools/build_wine_ps5.sh', [81])
        self.assertIn('cp "$root/wine/ps5/threads/pw_suspend_guard.h" "$tree/dlls/ntdll/unix/pw_suspend_guard.h"', script)
        self.assertIn('cp "$root/wine/ps5/threads/pw_thread_priority.h" "$tree/server/pw_thread_priority.h"', script)
        self.assertIn('"$root"/wine/ps5/threads/*.h', script)
        heap = '\n'.join(added(files['wine/ps5/pw_wine_heap.h']))
        self.assertIn('void pw_wine_heap_set_guard(void (*enter)(void),void (*leave)(void));', heap)
        # the guard test applies in the Wine build's tree too (integration): a function of its own
        self.assertIn('static void test_suspend_guard(void)', '\n'.join(added(files['tests/test_pw_wine_heap.c'])))
        self.assertIn('rebased on Wine 1126', text)

    def test_host_tests(self):
        run_host(self, [*SAN_CC, '-pthread', 'tests/test_pw_suspend_guard.c'], series_tree(), 'suspend guard passed:')
        run_host(self, [*SAN_CC, 'tests/test_pw_thread_priority.c'], series_tree(), 'thread priority passed:')


# ---- PEERS 32: input (fork 0082-0083, Wine 1137-1140) ----------------------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Input(unittest.TestCase):
    def test_title_side(self):
        text = fork_text(82)
        self.assertEqual(sorted(parts(text)), ['native/pw_hid_ps5.c', 'native/pw_hid_ps5.h', 'native/pw_wine_display.c',
                                               'native/pw_wine_display.h', 'native/wine64_main.c', 'tests/test_pw_hid_ps5.c',
                                               'tests/test_pw_wine_display.c'])
        hid = fork_added('native/pw_hid_ps5.h', [82])
        self.assertIn('PW_HID_PS5_KEYBOARDS', hid); self.assertIn('pw_hid_ps5_keyboard_merge', hid)
        display = fork_added('native/pw_wine_display.h', [82])
        for needle in ('pw_wine_taps', 'pw_wine_game_inputs_held', 'pw_wine_dialog_inputs_held'):
            self.assertIn(needle, display)
        main = fork_added('native/wine64_main.c', [82])
        self.assertIn('pw_wine_game_inputs_held(', main); self.assertIn('pw_wine_dialog_inputs_held(', main)
        self.assertIn('pw_wine_dialog_inputs_held(CROSS, CROSS, 0, events, 1) == 1', fork_added('tests/test_pw_wine_display.c', [82]))
        self.assertIn('0124', text); self.assertIn('0125', text)

    def test_wine_patches(self):
        p = wine_patch(1137)
        self.assertEqual(sorted(wine_files(p)), ['dlls/user32/tests/input.c', 'dlls/win32u/input.c'])
        self.assertIn('pull request #746', ' '.join(p.split())); self.assertIn('Wine bug 20834', ' '.join(p.split()))
        self.assertIn('#include "pw_mapvk.h"', wine_added(1137)); self.assertIn('pw_mapvk_untranslated( code, type )', wine_added(1137))
        p = wine_patch(1138)
        self.assertIn('bornaradusin/PC5 3a2decc', ' '.join(p.split())); self.assertIn('prefix-wgi.reg', p)
        self.assertIn('dlls/windows.gaming.input/arcade_stick.c', wine_files(p))
        self.assertIn('dlls/windows.gaming.input/flight_stick.c', wine_files(p))
        idl = wine_added(1138, 'dlls/windows.gaming.input/classes.idl')
        self.assertIn('runtimeclass ArcadeStick;', idl); self.assertIn('runtimeclass FlightStick;', idl)
        p = wine_patch(1139)
        self.assertIn('PS5_MihawkOS ee6f530', ' '.join(p.split())); self.assertIn('2480', p)
        a = wine_added(1139)
        for needle in ('PW_XINPUT_HID', 'XINPUT_DUALSENSE_IDENTITY_XBOX360 = 2', '\\\\Device\\\\PwXusbHid', 'VID_045E&PID_028E&IG_00',
                       '#include "pw_xinput_hid.h"'):
            self.assertIn(needle, a)
        p = wine_patch(1140)
        self.assertEqual(wine_files(p), ['dlls/dinput/joystick_hid.c'])
        self.assertIn('pw_xinput_hid_is_device_path( path )', wine_added(1140))
        self.assertIn('#define PW_XINPUT_HID_CHAR WCHAR', wine_added(1140))

    def test_fork_files(self):
        tree = series_tree()
        header = (tree / 'wine/ps5/input/pw_xinput_hid.h').read_text()
        self.assertIn('PW_XINPUT_HID_SERIAL "3&50533558&0&0000"', header)
        self.assertIn('LGPL-2.1-or-later', header); self.assertIn('LGPL-2.1-or-later', (tree / 'wine/ps5/input/pw_mapvk.h').read_text())
        script = fork_added('tools/build_wine_ps5.sh', [83])
        self.assertIn('cp "$root/wine/ps5/input/pw_mapvk.h" "$tree/dlls/win32u/pw_mapvk.h"', script)
        self.assertIn('cp "$root/wine/ps5/input/pw_xinput_hid.h" "$tree/dlls/xinput1_3/pw_xinput_hid.h"', script)
        self.assertIn('cp "$root/wine/ps5/input/pw_xinput_hid.h" "$tree/dlls/dinput/pw_xinput_hid.h"', script)
        makefile = fork_added('Makefile', [83])
        self.assertIn('test_rule,test_pw_mapvk,tests/test_pw_mapvk.c', makefile)
        self.assertIn('test_rule,test_pw_xinput_hid,tests/test_pw_xinput_hid.c', makefile)

    def test_host_tests(self):
        run_host(self, [*SAN_CC, 'tests/test_pw_mapvk.c'], series_tree(), 'test_pw_mapvk: ok')
        run_host(self, [*SAN_CC, 'tests/test_pw_xinput_hid.c'], series_tree(), 'test_pw_xinput_hid: ok')


# ---- PEERS 34: the console's network tables (fork 0084, Wine 1142-1144) ----------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Net(unittest.TestCase):
    def test_wine_patches(self):
        p = wine_patch(1142)
        self.assertEqual(wine_files(p), ['dlls/nsi/nsi.c'])
        a = wine_added(1142)
        for needle in ('#include "pw_netctl.h"', 'PW_NETTABLES_VARIABLE', 'PW_NETCTL_VARIABLE', 'pw_netctl_parse(', 'pw_netctl_routes(',
                       '0, PW_NETCTL_ROUTES, TRUE, ipv4_forward_fill', "PW_REAL_NETTABLES=1: NSI lists the console's network"):
            self.assertIn(needle, a)
        message = a[a.index("PW_REAL_NETTABLES=1: NSI lists the console's network"):].split(';', 1)[0]
        self.assertNotIn('RtlIpv4AddressToString', message)
        p = wine_patch(1143)
        self.assertEqual(sorted(wine_files(p)), ['dlls/iphlpapi/iphlpapi_main.c', 'dlls/iphlpapi/tests/iphlpapi.c', 'dlls/nsi/nsi.c'])
        a = wine_added(1143)
        for needle in ('nsi_fallback_request_change', 'nsi_fallback_cancel_change', 'ERROR_IO_PENDING', 'STATUS_CANCELLED',
                       'mib_notify_register', 'MibInitialNotification', 'CreateThreadpoolWork', 'WaitForThreadpoolWorkCallbacks',
                       'test_initial_notifications', 'pw_netctl_pending_take( nsi_pending,', 'InterlockedIncrement( &notify->refs )'):
            self.assertIn(needle, a)
        p = wine_patch(1144)
        self.assertEqual(wine_files(p), ['dlls/iphlpapi/iphlpapi_main.c'])
        a = wine_added(1144)
        self.assertIn('console_dns_servers', a); self.assertIn('pw_netctl_dns(', a)
        self.assertNotIn('return ERROR_BUFFER_OVERFLOW;', a)
        self.assertIn('goto err;', a)

    def test_fork_files(self):
        header = (series_tree() / 'wine/ps5/net/pw_netctl.h').read_text()
        for needle in ('#define PW_NETCTL_VARIABLE "WINE_PS5_NETCTL"', '#define PW_NETTABLES_VARIABLE "PW_REAL_NETTABLES"',
                       'PW_NETCTL_PENDING = 64', 'PW_NETCTL_ROUTES = 4', 'static inline int pw_nettables_mode',
                       'static inline int pw_netctl_pending_take'):
            self.assertIn(needle, header)
        self.assertNotIn('#include', header)
        for script in ('tools/build_wine_ps5.sh', 'tools/build_host_wine.sh'):
            text = fork_added(script, [84])
            self.assertIn('cp "$root/wine/ps5/net/pw_netctl.h" "$tree/dlls/nsi/pw_netctl.h"', text)
            self.assertIn('cp "$root/wine/ps5/net/pw_netctl.h" "$tree/dlls/iphlpapi/pw_netctl.h"', text)
        self.assertIn('native/pw_netctl_ps5.c', fork_added('tools/build_native.sh', [84]))
        main = fork_added('native/wine64_main.c', [84])
        self.assertIn('pw_netctl_ps5_export(net_log)', main); self.assertIn('"PW_WINE64 net %s"', main)
        title = (series_tree() / 'native/pw_netctl_ps5.c').read_text()
        self.assertIn('"netctl init=%#x status=%d fields=%#x"', title)
        self.assertLess(title.index('pw_nettables_mode(switch_value) != PW_NETTABLES_REAL'), title.index('sceNetCtlGetInfo('))

    def test_host_tests(self):
        run_host(self, [*SAN_CC, 'tests/test_pw_netctl.c'], series_tree(), 'test_pw_netctl: ok')
        run_host(self, [*SAN_CC, '-DPW_NETCTL_PS5_HOST_TEST', 'tests/test_pw_netctl_ps5.c', 'native/pw_netctl_ps5.c'], series_tree(),
                 'test_pw_netctl_ps5: ok')


# ---- PEERS 35: the pointer at a frame's edge, windows in order (fork 0085, Wine 1147-1148) ---------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Cursor(unittest.TestCase):
    def test_wine_patches(self):
        for n in (1147, 1148):
            p = wine_patch(n)
            self.assertEqual(wine_files(p), ['dlls/win32u/ps5drv.c'])
            flat = ' '.join(p.split())
            self.assertIn(f'Ported to PS5 PC Game Launcher as Wine patch {n}', flat)
            self.assertIn('leolobato/prospero-win d9c00be', flat)
        a = wine_added(1147)
        for needle in ('#include "pw_screen_layout.h"', 'pw_layout_cursor_place(', 'pw_layout_mode_content(', 'pw_layout_shown_motion('):
            self.assertIn(needle, a)
        a = wine_added(1148)
        for needle in ('PW_WINDOW_ORDER', 'pw_layout_order_enabled(', 'list_window_children( 0 )', 'pw_layout_uncovered(',
                       'pw_layout_surface_rect(', 'pw_layout_window_change(', 'layout_generation++', 'windows_under(', 'repaint_window('):
            self.assertIn(needle, a)
        self.assertIn('4c4c3ad', wine_patch(1148)); self.assertIn('86d1917', wine_patch(1148))

    def test_fork_files(self):
        header = (series_tree() / 'wine/ps5/win32u/pw_screen_layout.h').read_text()
        self.assertIn('LGPL-2.1-or-later', header)
        for needle in ('PW_CURSOR_KEEP = 8', 'pw_layout_cursor_place', 'pw_layout_mode_content', 'pw_layout_shown_motion',
                       'pw_layout_surface_rect', 'pw_layout_uncovered', 'pw_layout_window_change', 'pw_layout_order_enabled'):
            self.assertIn(needle, header)
        self.assertIn('cp "$root/wine/ps5/win32u/pw_screen_layout.h" "$tree/dlls/win32u/pw_screen_layout.h"',
                      fork_added('tools/build_wine_ps5.sh', [85]))
        self.assertIn('test_rule,test_pw_screen_layout,tests/test_pw_screen_layout.c,-lm', fork_added('Makefile', [85]))
        self.assertIn('test_same_as_replaced', (series_tree() / 'tests/test_pw_screen_layout.c').read_text())

    def test_host_test(self):
        run_host(self, [*SAN_CC, 'tests/test_pw_screen_layout.c', '-lm'], series_tree(), 'test_pw_screen_layout: ok')


# ---- PEERS C36: small anonymous sections in direct memory (fork 0086, Wine 1150) -------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Sections(unittest.TestCase):
    def test_wine_patch(self):
        p = wine_patch(1150)
        self.assertIn('Subject: [PATCH] ntdll, server: PS5: small anonymous sections in direct memory', p)
        self.assertIn('Ported to PS5 PC Game Launcher as Wine patch 1150 from Playden', ' '.join(p.split()))
        self.assertIn('5234b4b', p)
        self.assertEqual(sorted(wine_files(p)), ['dlls/ntdll/unix/server.c', 'dlls/ntdll/unix/virtual.c', 'server/mapping.c'])
        a = wine_added(1150)
        for needle in ('pw_wineserver_section_callbacks', 'PW_CHILDREN', 'STATUS_NOT_SUPPORTED', 'unix_pid == getpid()',
                       'wine-ps5: a small section in direct memory refused to another process', '__wine_ps5_small_sections()',
                       '__wine_ps5_section_read( fd, map_addr, size, offset )', 'after %d created',
                       'if (section_callbacks && __wine_ps5_small_sections())'):
            self.assertIn(needle, a)
        self.assertGreaterEqual(wine_added(1150, 'server/mapping.c').count('#ifdef __PROSPERO__'), 6)

    def test_fork_files(self):
        tree = series_tree()
        rules = (tree / 'wine/ps5/memory/pw_small_sections.h').read_text()
        self.assertTrue(rules.startswith('/* SPDX-License-Identifier: LGPL-2.1-or-later') or 'LGPL-2.1-or-later' in rules.split('\n')[0])
        for needle in ('#define PW_SMALL_SECTIONS_MAX_BYTES (16ull << 20)', '#define PW_SMALL_SECTIONS_BUDGET_BYTES (2ull << 30)',
                       'PW_SMALL_SECTIONS_SLOTS = 2048', 'PW_SMALL_SECTIONS_VIEW_SLOTS = 4096', 'pw_small_sections_env_on',
                       'pw_small_sections_candidate', 'pw_small_sections_fd_allowed'):
            self.assertIn(needle, rules)
        books = fork_added('wine/ps5/pw_wine_dmem_ps5.c', [86])
        self.assertEqual(books.count('getenv("PW_SMALL_SECTIONS")'), 1)
        self.assertIn('pw_small_sections_size_ok(bytes, PAGE, stats.held_bytes)', books)
        self.assertNotIn('WINE_PS5_SECTIONS_FLEXIBLE', books)
        self.assertIn('held_bytes', (tree / 'wine/ps5/pw_wine_sections.h').read_text())
        script = fork_added('tools/build_wine_ps5.sh', [86])
        self.assertIn('cp "$root/wine/ps5/memory/pw_small_sections.h" "$tree/server/pw_small_sections.h"', script)
        self.assertIn('for unit in pw_wine_dmem pw_wine_sections pw_wine_dmem_ps5; do', script)
        self.assertIn('pw_wineserver_section_callbacks', script)

    def test_host_tests(self):
        run_host(self, [*SAN_CC, 'tests/test_pw_small_sections.c'], series_tree(), 'pw_small_sections tests passed')
        run_host(self, [*SAN_CC, 'tests/test_pw_wine_sections.c', 'wine/ps5/pw_wine_sections.c'], series_tree(),
                 'pw_wine_sections tests passed')


# ---- PEERS C40 (media): GE-Proton's video fixes (fork 0087, Wine 1175-1186) ------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Media(unittest.TestCase):
    NAMES = ['1175-amstream-no-sample-while-the-ddraw-stream-is-flushing.patch',
             '1176-winegstreamer-flush-the-directshow-decoder-downstream-first.patch',
             '1177-quartz-implement-the-rgb-color-space-converter-filter.patch',
             '1178-qasf-decommit-allocators-before-stopping-the-reader.patch',
             '1179-qasf-honor-allocator-video-row-orientation.patch',
             '1180-qasf-negotiate-and-deliver-compressed-asf-streams.patch',
             '1181-rtworkq-release-completed-serial-work-items.patch',
             '1182-rtworkq-wait-for-system-queue-callbacks-without-the-queues-lock.patch',
             '1183-mfmediaengine-honor-autoplay-in-load-and-report-seekable-ranges.patch',
             '1184-mfmediaengine-read-media-type-stream-attributes-and-stream-selection.patch',
             '1185-winedmo-drop-discard-marked-demuxer-packets.patch',
             '1186-winegstreamer-an-mpeg-4-audio-packet-outside-the-edit-list-is-not-passed-on.patch']

    def test_wine_patches(self):
        names = sorted(p.name for p in (series_tree() / 'wine/patches').glob('11[789]*.patch'))
        self.assertEqual([n for n in names if 1175 <= int(n[:4]) <= 1186], self.NAMES)
        for n in range(1175, 1187):
            p = wine_patch(n)
            self.assertTrue(p.startswith('From 0000000000000000000000000000000000000000'), n)
            self.assertIn('Ported from MihawkOS (PS5_MihawkOS ee6f5304)', ' '.join(p.split()), n)
            self.assertFalse([f for f in wine_files(p) if f.endswith('pw_media_ge.h')], n)
            self.assertNotIn('configure', ' '.join(wine_files(p)))
        a = lambda n: wine_added(n)
        self.assertIn('return VFW_E_WRONG_STATE;', a(1175))
        self.assertIn('CRITICAL_SECTION transform_cs;', a(1176))
        self.assertIn('{ &CLSID_Colour, colour_create }', a(1177)); self.assertIn('MERIT_UNLIKELY', a(1177))
        for fn in ('pw_media_ge_rgb_layout', 'pw_media_ge_flip_needed', 'pw_media_ge_flip_source_row', 'pw_media_ge_flip_length'):
            self.assertIn(fn, a(1179))
        for fn in ('pw_media_ge_offer', 'pw_media_ge_stream_index', 'pw_media_ge_ask_reader', 'pw_media_ge_accept_delivery',
                   'IWMReaderAdvanced_SetAllocateForStream', 'IWMReaderAdvanced_SetReceiveStreamSamples', 'BOOL parser_compressed;'):
            self.assertIn(fn, a(1180))
        self.assertIn('IUnknown_Release(&item->IUnknown_iface);', a(1181))
        self.assertIn('static BOOL system_queues_closing;', a(1182)); self.assertIn('return RTWQ_E_SHUTDOWN;', a(1182))
        self.assertIn('MFMEDIASOURCE_CAN_SEEK', a(1183)); self.assertIn('Live stream selection', a(1184))
        self.assertIn('AV_PKT_FLAG_DISCARD', a(1185))
        self.assertIn('pw_media_ge_drop_packet(', a(1186)); self.assertIn('AVMEDIA_TYPE_AUDIO', a(1186))

    def test_fork_files_and_no_switch(self):
        header = (series_tree() / 'wine/ps5/media/pw_media_ge.h').read_text()
        self.assertTrue(header.startswith('/* SPDX-License-Identifier: LGPL-2.1-or-later */'))
        self.assertNotIn('#include', header)
        self.assertNotIn('pw_media_ge_env_on', header)                               # 0087 itself has no switch (PW_MEDIA_GE came with 0092)
        for n in range(1175, 1187):
            self.assertFalse(re.search(r'getenv|GetEnvironmentVariable', wine_added(n)), n)   # no switch in any of them
        script = fork_added('tools/build_wine_ps5.sh', [87])
        self.assertIn('PE_MODULES="$PE_MODULES amstream qasf mfmediaengine"', script)
        self.assertIn('cp "$root/wine/ps5/media/pw_media_ge.h" "$tree/dlls/$dir/pw_media_ge.h"', script)
        self.assertIn('test_rule,test_pw_media_ge,tests/test_pw_media_ge.c', fork_added('Makefile', [87]))

    def test_host_test(self):
        run_host(self, [*SAN_CC, 'tests/test_pw_media_ge.c'], series_tree(), 'test_pw_media_ge: ok')


# ---- PEERS C39: helper processes and programs a game starts (fork 0088-0089, Wine 1155-1162, capability bit 29) ------
DEFAULT_OFF_C = r'''/* children, off by default: with PW_CHILDREN, WINE_PS5_SERVER_FD and WINE_PS5_HEADLESS unset every rule of
 * Wine 1155-1162 and of the title gives .22's answer (test_runtime23 Runtime23Children). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "wine/ps5/children/pw_children_rules.h"
#include "wine/ps5/children/pw_children_budget.h"
int main(void)
{
    const char *children = getenv(PW_CHILDREN_ENV), *fd = getenv(PW_CHILDREN_SERVER_FD_ENV),
               *headless = getenv(PW_CHILDREN_HEADLESS_ENV);
    const long me = (long)getpid();
    const int role = pw_children_role(children, fd);
    assert(!children && !fd && !headless);
    assert(role == PW_CHILDREN_OFF);                                     /* 1155: no helper, no title role, no log line */
    assert(!pw_children_headless(headless, fd));                         /* 1158: the display stays the title's */
    assert(pw_children_slot_mode(16384, 4096, role != PW_CHILDREN_OFF) == PW_CHILDREN_SLOT_USD);   /* 1156: 0530's slot */
    assert(pw_children_slot_mode(4096, 4096, role != PW_CHILDREN_OFF) == PW_CHILDREN_SLOT_PRIVATE);
    assert(!pw_children_remote_thread(me, 1234, me));                    /* 1159: the title's own threads */
    assert(pw_children_keep_system_apc(1, 0) && !pw_children_keep_system_apc(0, 0));
    assert(!pw_children_remote_process(me, me));                         /* 1162: no census, files cached as .22 */
    assert(!pw_children_uncached(pw_children_remote_process(me, me), 1));
    assert(pw_children_resident_mib(1000, NULL, 0, NULL) == 1000);       /* P3: the guard's figure is the title's */
    assert(pw_children_resident_mib(PW_CHILDREN_UNKNOWN, NULL, 0, NULL) == PW_CHILDREN_UNKNOWN);
    puts("children default off: ok");
    return 0;
}
'''


@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Children(unittest.TestCase):
    P1 = ['1155-ntdll-ps5-connect-a-helper-process-to-the-title-s-in-process-server.patch',
          '1156-ntdll-ps5-keep-one-syscall-dispatcher-slot-value-for-every-process-of-a-title-s-server.patch',
          '1157-ntdll-ps5-let-the-title-act-once-the-server-is-connected.patch',
          '1158-win32u-ps5-leave-the-display-to-the-title-in-a-headless-helper-process.patch',
          '1159-server-ps5-keep-system-apcs-for-a-thread-of-a-title-s-helper-process.patch']
    P2 = ['1160-ntdll-ps5-start-an-allowed-program-as-a-process-of-its-own-through-the-title.patch',
          '1161-ntdll-ps5-let-the-title-signal-the-threads-of-a-started-program.patch',
          '1162-server-ps5-count-what-started-programs-hold-and-give-them-files-uncached.patch']

    def test_fork_patches_and_lock(self):
        fork = lock()['fork']
        entries = {int(p['file'][:4]): p for p in fork['patches']}
        for n, subject in ((88, "ps5steam: helper processes on the title's server, the base (Wine patches 1155-1159)"),
                           (89, 'ps5steam: programs a game starts run as processes of their own, with limits (Wine patches '
                                '1160-1162)')):
            text = fork_text(n)
            self.assertIn('\n' + SYSOPHELPER + '\n', text, n)
            self.assertIn(subject, ' '.join(re.search(r'(?m)^Subject: \[PATCH\] (.*(?:\n .*)*)', text).group(1).split()), n)
            self.assertEqual(sha256(fork_patch(n)), entries[n]['sha256'], n)
            self.assertIn('LGPL-2.1-or-later', entries[n]['origin'], n)
            self.assertIn('PEERS C39', entries[n]['origin'], n)
            for wine in CHILDREN_WINE[n]:
                self.assertRegex(text, rf'\+\+\+ b/wine/patches/{wine}-', (n, wine))
        self.assertEqual((entries[88]['capabilities'], entries[89]['capabilities']), ([], ['child_processes']))
        self.assertIn('leolobato/prospero-win 3c436a8', entries[88]['origin'])
        self.assertIn('bornaradusin/PC5 3a2decc', entries[89]['origin'])
        self.assertIn('MihawkOS 0929', entries[89]['origin'])
        self.assertIn('child_processes', fork['capabilities'])
        import runtime_manifest
        names = list(runtime_manifest.CAPABILITIES)
        self.assertEqual(names[names.index('dxvk3') + 1], 'child_processes')
        # the app's name and bit (src/runtime_prospero.[ch]) and its writer of PW_CHILDREN=1 (only with the capability)
        self.assertIn('{"child_processes",RUNTIME_CAP_CHILD_PROCESSES}', (ROOT / 'src/runtime_prospero.c').read_text())
        self.assertRegex((ROOT / 'src/runtime_prospero.h').read_text(), r'RUNTIME_CAP_CHILD_PROCESSES=1u<<29\b')
        launch = (ROOT / 'src/game_launch.c').read_text()
        # the player's switch; 1.4.8 (#8): also BeamNG's 64-bit engine with CEF, and no other game
        self.assertIn('int want_children=p->children==GAME_CHILDREN_ON||(beam&&cef&&s->arch==64);', launch)
        self.assertIn('const int children=want_children&&(caps&RUNTIME_CAP_CHILD_PROCESSES);', launch)
        self.assertIn('if(children&&!env_named(s,"PW_CHILDREN="))', launch)
        self.assertIn('((caps&RUNTIME_CAP_CHILD_PROCESSES)||strncmp(ro->env[i],"PW_CHILDREN=",12))', launch)
        # the loader is pinned with the title (runtime_release.pin), current or kept by a later release
        title = fork if is_current() else fork['previous'][VERSION]
        if title.get('child_loader_sha256'):
            self.assertEqual(title['child_loader_sha256'], CHILD_LOADER_SHA256)
        # no new PE module: nothing for ship/added
        wine = lock()['wine_ps5']
        self.assertFalse([m for m in wine['ship'] + wine['added'] if 'child' in m])

    def test_wine_patches(self):
        names = sorted(p.name for p in (series_tree() / 'wine/patches').glob('11*.patch'))
        # 1155-1174 are children's; 1163+ came with later releases (1163: .24, fork 0094).
        self.assertEqual([n for n in names if 1155 <= int(n[:4]) <= (1174 if is_current() else 1162)], self.P1 + self.P2)
        for name in self.P1 + self.P2:
            n, text = int(name[:4]), wine_patch(int(name[:4]))
            flat = ' '.join(text.split())
            self.assertRegex(text, r'(?m)^Subject: \[PATCH\] ', n)
            self.assertIn('LGPL-2.1-or-later', text, n)
            self.assertFalse([f for f in wine_files(text) if f == 'server/protocol.def' or f.startswith('configure')
                              or f.endswith('Makefile.in')], n)
            if n <= 1161:
                self.assertEqual(text.split('\n')[1], PROSPERO, n)
                source = 'from Playden' if n <= 1159 else 'from PC5'
                self.assertIn(f'Ported to PS5 PC Game Launcher as Wine patch {n} {source}', flat, n)
                self.assertIn('leolobato/prospero-win 3c436a8' if n <= 1159 else 'bornaradusin/PC5 3a2decc', flat, n)
            else:
                self.assertEqual(text.split('\n')[1], SYSOPHELPER, n)
                self.assertIn('MihawkOS', text); self.assertIn('0929', text)
            self.assertTrue('__PROSPERO__' in text or 'WINE_PS5_USER_DRIVER' in text, n)   # PS5-only code
        a = wine_added
        for needle in ('PW_CHILDREN_SERVER_FD_ENV', 'pw_children_parse_fd', 'pw_cwd_listings_enable( 0 )',
                       "wine-ps5: PW_CHILDREN=1: helper processes may run on this title's server"):
            self.assertIn(needle, a(1155))
        self.assertIn('pw_children_slot_mode( host_page, page_size, ps5_children_role() != PW_CHILDREN_OFF )', a(1156))
        self.assertIn('*(void **)ptr = __wine_syscall_dispatcher;', wine_patch(1156))       # 0530's slot kept
        self.assertIn('DECLSPEC_EXPORT void __wine_ps5_set_server_connected_hook', a(1157))
        self.assertIn('pw_children_headless( getenv( PW_CHILDREN_HEADLESS_ENV ), getenv( PW_CHILDREN_SERVER_FD_ENV ) )', a(1158))
        self.assertEqual(a(1159).count('pw_children_remote_thread('), 2)
        self.assertIn('pw_children_keep_system_apc(', a(1159))
        self.assertIn('if (!send_thread_signal( thread, SIGUSR1 )) return 0;', wine_patch(1159))
        self.assertEqual(wine_files(wine_patch(1160)), ['dlls/ntdll/unix/process.c'])
        for needle in ('DECLSPEC_EXPORT void __wine_ps5_set_spawn', '#include "pw_children_allow.h"',
                       'if (!ps5_spawn || role == PW_CHILDREN_OFF) return PW_CHILDREN_CLASS_NONE;', 'pw_children_split_command(',
                       'pw_children_env_drop(', '(void)spawn_process;'):
            self.assertIn(needle, a(1160))
        self.assertIn('if ((status = spawn_process( params, socketfd[0], unixdir, winedebug, &pe_info ))) goto done;',
                      wine_patch(1160))
        self.assertIn('status = STATUS_NOT_SUPPORTED;', a(1160))                   # refused as on .22 for class 0
        self.assertEqual(wine_files(wine_patch(1161)), ['dlls/ntdll/unix/server.c'])
        for needle in ('DECLSPEC_EXPORT void __wine_ps5_set_remote_kill', 'DECLSPEC_EXPORT void __wine_ps5_set_thread_registry',
                       '"pw_wine_set_remote_kill"', 'ps5_children_role() != PW_CHILDREN_TITLE',
                       'ps5_children_role() != PW_CHILDREN_CHILD'):
            self.assertIn(needle, a(1161))
        self.assertEqual(sorted(wine_files(wine_patch(1162))), ['server/fd.c', 'server/mapping.c', 'server/process.c',
                                                                'server/process.h', 'server/thread.c', 'server/thread.h'])
        for needle in ('DECLSPEC_EXPORT void pw_wineserver_children_census', 'pw_children_uncached( 1,', 'reply->cacheable = 0;'):
            self.assertIn(needle, a(1162))
        self.assertGreaterEqual(wine_patch(1162).count('#ifdef __PROSPERO__'), 6)

    def test_fork_files(self):
        tree = series_tree()
        for name in ('rules', 'allow', 'wire', 'budget'):
            header = (tree / f'wine/ps5/children/pw_children_{name}.h').read_text()
            self.assertTrue(header.startswith('/* SPDX-License-Identifier: LGPL-2.1-or-later */'), name)
        rules = (tree / 'wine/ps5/children/pw_children_rules.h').read_text()
        for needle in ('#define PW_CHILDREN_ENV "PW_CHILDREN"', '#define PW_CHILDREN_SERVER_FD_ENV "WINE_PS5_SERVER_FD"',
                       '#define PW_CHILDREN_HEADLESS_ENV "WINE_PS5_HEADLESS"', 'PW_CHILDREN_FD_MAX = 65535',
                       'PW_CHILDREN_USD_BLOCK = 0x10000', "return value && value[0] == '1' && !value[1];"):
            self.assertIn(needle, rules)
        wire = (tree / 'wine/ps5/children/pw_children_wire.h').read_text()
        for needle in ('PW_CHILDREN_BOOT_MAGIC UINT32_C(0x42435750)', 'PW_CHILDREN_FRAME_MAGIC UINT32_C(0x46435750)',
                       'PW_CHILDREN_MAX_BOOT = 256 * 1024', 'PW_CHILDREN_MAX_FRAME = 128 * 1024'):
            self.assertIn(needle, wire)
        budget = (tree / 'wine/ps5/children/pw_children_budget.h').read_text()
        for needle in ('#define PW_CHILDREN_MAX_ENV "PW_CHILDREN_MAX"', 'PW_CHILDREN_RUNNING_DEFAULT = 4',
                       'PW_CHILDREN_RUNNING_HARD = 6', 'PW_CHILDREN_STARTS_MAX = 64', 'struct pw_children_census'):
            self.assertIn(needle, budget)
        for path in ('native/child/pw_child.c', 'native/pw_children.c', 'native/pw_children_io.c', 'native/pw_children_run.c',
                     'native/pw_children_ps5.c'):
            self.assertTrue((tree / path).is_file(), path)
        script = fork_added('tools/build_wine_ps5.sh', CHILDREN_FORK)
        self.assertIn('for dir in dlls/ntdll/unix dlls/win32u server; do', script)
        self.assertIn('cp "$root/wine/ps5/children/pw_children_rules.h" "$tree/$dir/pw_children_rules.h"', script)
        self.assertIn('cp "$root/wine/ps5/children/pw_children_allow.h" "$tree/dlls/ntdll/unix/pw_children_allow.h"', script)
        self.assertIn('cp "$root/wine/ps5/children/pw_children_budget.h" "$tree/server/pw_children_budget.h"', script)
        for export in ('__wine_ps5_set_server_connected_hook', '__wine_ps5_set_spawn __wine_ps5_set_remote_kill '
                       '__wine_ps5_set_thread_registry', 'pw_wine_set_remote_kill pw_wineserver_children_census'):
            self.assertIn(export, script)
        native = fork_added('tools/build_native.sh', CHILDREN_FORK)
        self.assertIn('native/pw_children.c native/pw_children_io.c native/pw_children_run.c native/pw_children_ps5.c', native)
        self.assertIn('"$root/native/child/pw_child.c"', native)
        self.assertIn('-o "$dist/pw_child.elf"', native)
        self.assertIn('7f454c46', native)
        make = fork_added('Makefile', CHILDREN_FORK)
        for test in ('test_pw_children_rules', 'test_pw_children', 'test_pw_children_allow', 'test_pw_children_wire',
                     'test_pw_children_budget'):
            self.assertIn(f'$(eval $(call test_rule,{test},tests/{test}.c', make)
        self.assertIn('test_rule,test_pw_children_run,tests/test_pw_children_run.c native/pw_children_run.c '
                      'native/pw_children_io.c,-pthread', make)
        threads = fork_added('wine/ps5/pw_wine_threads.c', CHILDREN_FORK)
        self.assertIn('void pw_wine_set_remote_kill(int (*remote)(pid_t,long,int))', threads)
        self.assertIn('if(remote)return remote(pid,tid,signal);', threads)
        self.assertIn('errno=EPERM;return -1;', threads)

    def test_default_off_in_the_title(self):
        """Without PW_CHILDREN=1 the title registers nothing, starts nothing, adds nothing to the guard and logs nothing."""
        main = fork_added('native/wine64_main.c', CHILDREN_FORK)
        self.assertIn('pw_children_prepare(&children, getenv("PW_CHILDREN"), &children_wine)', main)
        self.assertIn('if (children.enabled)\n', main + '\n')
        self.assertIn('PW_WINE64 children enabled=1 status=%d hook=%d', main)
        self.assertIn('if (children.enabled && children_status == 0 && !strcmp(library_root, PW_WINE64_ROOT_DATA)) {', main)
        self.assertIn('(void)pw_children_ps5_start(&children_ps5);', main)
        self.assertIn('if (!pw_children_ps5_started()) return;', main)                  # children_stop on every exit
        self.assertIn('if (tick % 120 == 0 && pw_children_ps5_started() && pw_children_run_running())', main)
        self.assertIn('sample.resident_mib = pw_children_ps5_guard_resident(sample.resident_mib);', main)
        ps5 = (series_tree() / 'native/pw_children_ps5.c').read_text()
        self.assertIn('if (!started || title_mib == PW_CHILDREN_UNKNOWN) return title_mib;', ps5)
        # children_stop before the display quiesces, on each way out (restart, home, leaving the game)
        tree = ROOT / '.local/fork/native/wine64_main.c'
        if tree.is_file() and 'children_stop(' in tree.read_text():
            text = tree.read_text()
            for fn in ('static void restart_title(', 'static void exit_to_home(void)', 'static void leave_game(const char *reason)'):
                body = text[text.index(fn):]
                body = body[:body.index('\n}\n')]
                self.assertLess(body.index('children_stop('), body.index('display_quiesce('), fn)
        children = (series_tree() / 'native/pw_children.c').read_text()
        self.assertIn('pw_children_enabled', children)

    def test_default_off_rules(self):
        tree = series_tree()
        (tree / 'test_children_default_off.c').write_text(DEFAULT_OFF_C)
        env = {k: v for k, v in RUN_ENV.items() if k not in ('PW_CHILDREN', 'WINE_PS5_SERVER_FD', 'WINE_PS5_HEADLESS')}
        run_host(self, [*SAN_CC, '-I.', 'test_children_default_off.c'], tree, 'children default off: ok', env=env)

    def test_host_tests(self):
        tree = series_tree()
        run_host(self, [*SAN_CC, 'tests/test_pw_children_rules.c'], tree, 'pw_children_rules: ok')
        run_host(self, [*SAN_CC, 'tests/test_pw_children.c', 'native/pw_children.c'], tree, 'pw_children: ok')
        run_host(self, [*SAN_CC, 'tests/test_pw_children_allow.c'], tree, 'pw_children_allow: ok')
        run_host(self, [*SAN_CC, 'tests/test_pw_children_wire.c'], tree, 'pw_children_wire: ok')
        run_host(self, [*SAN_CC, 'tests/test_pw_children_budget.c'], tree, 'pw_children_budget: ok')
        run_host(self, [*SAN_CC, '-pthread', 'tests/test_pw_children_run.c', 'native/pw_children_run.c',
                        'native/pw_children_io.c'], tree, 'pw_children_run: ok')

    def test_reviewed_fixes(self):
        run = (series_tree() / 'native/pw_children_run.c').read_text()
        test = (series_tree() / 'tests/test_pw_children_run.c').read_text()
        failed = run[run.index('\nfail_started:\n'):]
        failed = failed[:failed.index('\n}\n')]
        self.assertIn('ops.stream_shutdown(ops.ctx, child->stream);', failed)        # the reader and slot after a failed start
        self.assertIn('send_locked_frame(child, &frame, MSG_DONTWAIT);', failed)     # STOP never blocks under the lock
        self.assertIn('POLLOUT', (series_tree() / 'native/pw_children_io.c').read_text())
        self.assertIn('test_deaf_loader', test)
        self.assertIn('alive=%d', run)
        self.assertIn("errno == EPERM ? -1 : 0", run)                               # unknown is not "gone"
        self.assertIn('logged("alive=-1")', test)

    def test_project_scripts(self):
        script = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        loop = re.search(r'for test in (test_pw_net .*?); do', script, re.S).group(1).split()
        for test in ('test_pw_children_rules', 'test_pw_children', 'test_pw_wine_threads', 'test_pw_children_allow',
                     'test_pw_children_wire', 'test_pw_children_budget'):
            self.assertIn(test, loop)
        self.assertIn('for export in __wine_ps5_set_server_connected_hook __wine_ps5_set_spawn __wine_ps5_set_remote_kill', script)
        self.assertIn('fail "ntdll.prx does not export $export (children, Wine 1157/1160/1161)"', script)
        self.assertIn('for export in pw_wine_set_remote_kill pw_wineserver_children_census; do', script)
        title = (ROOT / 'docker/runtime/build-title.sh').read_text()
        # The loader comes from the title's dist folder: PPSA99995, or PPSA99587 for the in-title host (since .34).
        self.assertIn('local dist="$tree/dist/PPSA99995"', title)
        self.assertIn('dist="$tree/dist/PPSA99587"', title)
        self.assertIn('cp "$dist/pw_child.elf" "$out/pw_child.elf"', title)
        for test in ('test_pw_children_run', 'test_pw_children_wire', 'test_pw_children_budget'):
            self.assertIn(f'build/host/{test}', title)
        build = (ROOT / 'scripts/runtime_build.py').read_text()
        self.assertIn('child_processes is declared but title-build has no pw_child.elf', build)
        self.assertIn('title-build pw_child.elf is not the locked', build)

    def test_pin_takes_the_loader_with_the_title(self):
        import runtime_manifest
        import runtime_release as rr
        doc = lock()
        doc['fork']['runtime_version'] = VERSION
        doc['fork']['eboot_sha256'] = doc['fork']['eboot_build_id'] = rr.PENDING
        doc['fork']['child_loader_sha256'] = rr.PENDING
        doc['build']['template']['zip_sha256'] = rr.PENDING
        if VERSION in doc['fork']['previous_runtime_versions']:
            self.skipTest('a later release is current')
        with tempfile.TemporaryDirectory() as scratch:
            title = Path(scratch) / 'title'
            title.mkdir()
            (title / 'eboot.bin').write_bytes(b'not an eboot of any release')
            build_id = 'a' * 40
            (title / 'build_id.txt').write_text(build_id + '\n')
            (title / 'patches.txt').write_text(''.join(f'{build_id if i == 0 else "b" * 40} p{i}\n'
                                                       for i in range(len(doc['fork']['patches']))))
            pin = lambda: rr.pin(doc, patch_dir=PATCHES, capabilities=runtime_manifest.CAPABILITIES, title_dir=title,
                                 template_zip=Path(scratch) / 'none.zip', derivation='test', changed='test')
            with self.assertRaisesRegex(rr.ReleaseError, 'child_processes is declared but there is no'):
                pin()
            (title / 'pw_child.elf').write_bytes(b'\x7fELF loader')
            with self.assertRaisesRegex(rr.ReleaseError, 'template-overlay'):    # past the loader: the template is next
                pin()
            doc['fork']['child_loader_sha256'] = '0' * 64
            with self.assertRaisesRegex(rr.ReleaseError, 'child_loader_sha256 is already'):
                pin()
        doc['fork']['child_loader_sha256'] = 'xyz'
        self.assertTrue([p for p in rr.problems(doc, PATCHES, runtime_manifest.CAPABILITIES, pinned=False)
                         if 'child_loader_sha256' in p])
        doc['fork']['child_loader_sha256'] = rr.PENDING
        self.assertTrue([p for p in rr.problems(doc, PATCHES, runtime_manifest.CAPABILITIES, pinned=True)
                         if 'child_loader_sha256' in p and 'not pinned yet' in p])

    def test_built_title_and_wine(self):
        """The title and Wine builds of this checkout, when they are .23's: the loader beside eboot.bin, the strings."""
        title = OUT / 'title-build/title'
        if not (title / 'eboot.bin').is_file() or sha256(title / 'eboot.bin') != EBOOT_SHA256:
            self.skipTest('no title build of .23 here')
        loader = (title / 'pw_child.elf').read_bytes()
        self.assertTrue(loader.startswith(b'\x7fELF'))
        self.assertEqual(hashlib.sha256(loader).hexdigest(), CHILD_LOADER_SHA256)
        eboot = (title / 'eboot.bin').read_bytes()
        for needle in (b'PW_WINE64 children spawn=1 loader=%d', b'PW_CHILDREN started pid=%d program=%08x class=%s',
                       b'PW_WINE64 children census why=%s', b'PW_WINE64 children enabled=1 status=%d hook=%d'):
            self.assertIn(needle, eboot)
        self.assertIn('pw_children_run: ok', (title / 'host_tests.log').read_text())
        out = OUT / 'wine-ps5/patched'
        sums = out / 'SHA256SUMS'
        if not sums.is_file() or modules_of(lock()['wine_ps5'], VERSION)['x86_64-unix/ntdll.prx'] not in sums.read_text():
            return
        ntdll = (out / 'prx/ntdll.prx').read_bytes()
        for needle in (b'wine-ps5: program %08x (%s) runs as process %d', b'PW_CHILD=1', b'WINE_PS5_HEADLESS=1',
                       b"wine-ps5: signals for started programs' threads go through the title: %s", b'PW_CHILDREN',
                       b'WINE_PS5_SERVER_FD', b'__wine_ps5_set_server_connected_hook', b'__wine_ps5_set_spawn'):
            self.assertIn(needle, ntdll)
        self.assertIn(b'pw_wineserver_children_census', (out / 'prx/wineserver.prx').read_bytes())
        self.assertIn(b'WINE_PS5_HEADLESS', (out / 'prx/win32u.prx').read_bytes())
        log = (out / 'host_tests.log').read_text()
        for line in ('pw_children_rules: ok', 'pw_children: ok', 'pw_children_allow: ok', 'pw_children_wire: ok',
                     'pw_children_budget: ok'):
            self.assertIn(line, log)


# ---- components of .23 (part components; scratchpad integration components_test_spec.md): RADV 0013-0015, Zink 0001, DXVK 3.1.1
TITLE = 'homebrew/PPSA99995/'
TEMPLATE_ZIP = OUT / f'template-build/ps5steam-template-{VERSION}.zip'


def current_or_previous(block: dict, key: str):
    """block[key] while .23 is the lock's release; block['previous'][VERSION][key] once a later release moved it there
    (a block a later release left unchanged, e.g. RADV, Zink and DXVK 3 in .24, keeps .23's values in place)."""
    return block[key] if is_current() or VERSION not in block.get('previous', {}) else block['previous'][VERSION][key]


def zip_files(path: Path, strip: str = '') -> dict:
    """member (without strip) -> sha256 of a zip's files."""
    out = {}
    with zipfile.ZipFile(path) as archive:
        for info in archive.infolist():
            if not info.is_dir():
                name = info.filename[len(strip):] if strip and info.filename.startswith(strip) else info.filename
                out[name] = hashlib.sha256(archive.read(info)).hexdigest()
    return out


_PACKAGE = {}


def package_files(test) -> tuple:
    """(package.json, path of the runtime zip, member -> sha256) of the built .23 package; skips the test without one."""
    if not (PACKAGE / 'package.json').is_file():
        test.skipTest(f'package {VERSION} not built')
    if 'files' not in _PACKAGE:
        meta = json.loads((PACKAGE / 'package.json').read_text())
        _PACKAGE.update(meta=meta, zip=PACKAGE / meta['zip'], files=zip_files(PACKAGE / meta['zip']))
    return _PACKAGE['meta'], _PACKAGE['zip'], _PACKAGE['files']


RADV23 = {13: ('0013-radv-ps5-Copies-clears-resets-and-barriers-split-a-l.patch',
               '798723b4972c21604bf89d0fad66266ea82403c31683b4dd155519d3fedd1ae3'),
          14: ('0014-wsi-videoout-A-newer-smaller-window-gets-a-swapchain.patch',
               'c9ebb7b4e4aff265a8039f465c82f0e2e0ecb7693899f34cbef3687bbc47c721'),
          15: ('0015-wsi-videoout-A-movie-s-window-takes-the-display-whil.patch',
               'ef9b42769cb68216d9cb88d2114e97dbcae5e040377220a47a70b1462a9b8cb4')}
RADV_SWITCHES = {13: 'RADV_PS5_SPLIT_TRANSFERS', 14: 'RADV_PS5_HIDDEN_SWAPCHAIN', 15: 'RADV_PS5_MOVIE_TAKEOVER'}
RADV_REVISION, RADV_ARCHIVE = '4c20a72f082a48d82351f227ae9f3a0c2a094ca1', '546a024309ca241e2dab727b6a8f38dc688c346099fda5696c5ba75a39edac54'


def radv_text(n: int) -> str:
    return (PATCHES / 'radv' / RADV23[n][0]).read_text()


class Runtime23Radv(unittest.TestCase):
    """PEERS B25/B26: RADV 0013 (copies, clears, resets and barriers split a long stream), 0014 (a newer, smaller window's
    hidden swapchain), 0015 (a movie's window takes the display), PC5's, bornaradusin, MIT; each on with a RADV_PS5_*=0 way back."""

    def test_patch_files(self):
        for n, (name, digest) in RADV23.items():
            with self.subTest(n=n):
                text = radv_text(n)
                self.assertEqual(sha256(PATCHES / 'radv' / name), digest)
                self.assertIn(f'\n{BORNARADUSIN}\n', text)
                self.assertIn(f'Ported to PS5 PC Game Launcher as RADV patch {n:04d} from PC5', text)
                self.assertIn(f'{RADV_SWITCHES[n]}=0', text)

    def test_split_transfers(self):
        text = radv_text(13)
        for needle in ('bornaradusin/PC5 3a2decc', 'patches/radv/0009-radv-ps5-Copies-clears-resets-and-barriers-split-a-l.patch',
                       'MIT as Mesa', ' 8 files changed, 66 insertions(+), 6 deletions(-)'):
            self.assertIn(needle, text)
        meta = 'src/amd/vulkan/meta/'
        files = parts(text)
        self.assertEqual(set(files), {meta + 'radv_meta_blit.c', meta + 'radv_meta_buffer.c', meta + 'radv_meta_clear.c',
                                      meta + 'radv_meta_copy.c', meta + 'radv_meta_resolve.c', 'src/amd/vulkan/radv_cmd_buffer.c',
                                      'src/amd/vulkan/radv_cmd_buffer.h', 'src/amd/vulkan/radv_query.c'})
        split = '   radv_split_cmd_stream_before_transfer(cmd_buffer);'
        counts = {name.rsplit('/', 1)[1]: added(part).count(split) for name, part in files.items()}
        self.assertEqual(counts, {'radv_meta_blit.c': 1, 'radv_meta_buffer.c': 3, 'radv_meta_clear.c': 2, 'radv_meta_copy.c': 3,
                                  'radv_meta_resolve.c': 1, 'radv_cmd_buffer.c': 1, 'radv_cmd_buffer.h': 0, 'radv_query.c': 1})
        for name, part in files.items():
            if name.startswith(meta):
                self.assertFalse([l for l in added(part) if 'radv_split_cmd_stream_if_due(cmd_buffer);' in l], name)
        query = files['src/amd/vulkan/radv_query.c']
        at = query.index('+' + split)
        self.assertLess(query.index("/* video queries don't work like this */"), at)
        self.assertIn('return;', query[query.index("/* video queries don't work like this */"):at])
        cmd = files['src/amd/vulkan/radv_cmd_buffer.c']
        self.assertLess(cmd.index('+' + split), cmd.index('radv_barrier(cmd_buffer, 1, pDependencyInfo, barrier_reason);'))
        body = '\n'.join(added(text))
        for needle in ('debug_get_bool_option("RADV_PS5_SPLIT_TRANSFERS", true)', 'p_atomic_cmpxchg(&enabled, -1, value)',
                       'void\nradv_split_cmd_stream_before_transfer(struct radv_cmd_buffer *cmd_buffer)',
                       'if (likely(!device->ws->cs_split_due) || !radv_ps5_split_transfers())',
                       '"radv/ps5: RADV_PS5_SPLIT_TRANSFERS=0: copies, clears, resets and barriers don\'t split "'):
            self.assertIn(needle, body)
        self.assertIn('void radv_split_cmd_stream_before_transfer(struct radv_cmd_buffer *cmd_buffer);',
                      added(files['src/amd/vulkan/radv_cmd_buffer.h']))
        self.assertIn('#include "util/u_atomic.h"', added(cmd))
        self.assertIn('#include "util/u_debug.h"', added(cmd))
        gone = removed(text)
        self.assertEqual(len(gone), 6)
        self.assertTrue(all(l.startswith(' * ') or l.startswith(' */') or l.startswith('/*') for l in gone), gone)
        self.assertIn('radv_split_cmd_stream_before_transfer', '\n'.join(added(cmd)))

    def test_hidden_swapchain(self):
        text = radv_text(14)
        self.assertIn('patches/radv/0010-wsi-videoout-A-newer-smaller-window-gets-a-swapchain.patch', text)
        self.assertIn(' 3 files changed, 159 insertions(+), 19 deletions(-)', text)
        wsi = 'src/vulkan/wsi/'
        files = parts(text)
        self.assertEqual(set(files), {wsi + 'wsi_common_private.h', wsi + 'wsi_common_videoout.c', wsi + 'wsi_common_videoout_takeover.h'})
        header = '\n'.join(added(files[wsi + 'wsi_common_videoout_takeover.h']))
        for needle in ('#define WSI_VIDEOOUT_RULE_HIDDEN 0x1u', 'WSI_VIDEOOUT_HIDDEN,',
                       'wsi_videoout_takeover_rules(const struct wsi_videoout_window *owner, bool replaces,',
                       'return rules & WSI_VIDEOOUT_RULE_HIDDEN ? WSI_VIDEOOUT_HIDDEN : WSI_VIDEOOUT_REFUSED;',
                       'return wsi_videoout_takeover_rules(owner, replaces, chain, now_ns, WSI_VIDEOOUT_RULES_ALL);'):
            self.assertIn(needle, header)
        self.assertIn('   bool hidden;', added(files[wsi + 'wsi_common_private.h']))
        videoout = files[wsi + 'wsi_common_videoout.c']
        body = '\n'.join(added(videoout))
        for needle in ('getenv("RADV_PS5_HIDDEN_SWAPCHAIN")', 'videoout_output.rules &= ~WSI_VIDEOOUT_RULE_HIDDEN;',
                       '"wsi/videoout: RADV_PS5_HIDDEN_SWAPCHAIN=0: a newer, smaller window\'s swapchain is refused\\n"',
                       'static uint64_t videoout_current_serial;', 'uint64_t hidden_due_ns;',
                       'UINT64_C(1000000000000) / (high ? VIDEOOUT_HIGH_REFRESH_MILLIHERTZ : VIDEOOUT_REFRESH_MILLIHERTZ);',
                       'os_time_nanosleep_until((int64_t)chain->hidden_due_ns);',
                       'chain->hidden_due_ns = MAX2(now, chain->hidden_due_ns) + period;', 'videoout_output.rules)) {',
                       '.hidden = hidden,',
                       '"wsi/videoout: a newer, smaller window\'s %ux%u swapchain is never shown; a %ux%u one keeps the display\\n"'):
            self.assertIn(needle, body)
        # Read once per process: the hunk adding the getenv is the one of videoout_output_init_once.
        hunk = next(h for h in re.split(r'(?m)^(?=@@ )', videoout) if 'getenv("RADV_PS5_HIDDEN_SWAPCHAIN")' in h)
        self.assertIn('cnd_init(&videoout_output.changed);', hunk)

    def test_movie_takeover(self):
        text = radv_text(15)
        self.assertIn('patches/radv/0012-wsi-videoout-A-movie-s-window-takes-the-display-whil.patch', text)
        self.assertIn(' 2 files changed, 87 insertions(+), 17 deletions(-)', text)
        wsi = 'src/vulkan/wsi/'
        files = parts(text)
        self.assertEqual(set(files), {wsi + 'wsi_common_videoout.c', wsi + 'wsi_common_videoout_takeover.h'})
        header = '\n'.join(added(files[wsi + 'wsi_common_videoout_takeover.h']))
        for needle in ('#define WSI_VIDEOOUT_RULE_MOVIE  0x2u',
                       '#define WSI_VIDEOOUT_RULES_ALL   (WSI_VIDEOOUT_RULE_HIDDEN | WSI_VIDEOOUT_RULE_MOVIE)', 'WSI_VIDEOOUT_BACK,',
                       'wsi_videoout_owner_stale(const struct wsi_videoout_window *owner, uint64_t now_ns)',
                       'const bool movie = (rules & WSI_VIDEOOUT_RULE_HIDDEN) && (rules & WSI_VIDEOOUT_RULE_MOVIE);',
                       'return stale && movie ? WSI_VIDEOOUT_STALE : WSI_VIDEOOUT_HIDDEN;',
                       'if (movie && owner->inside && (chain->width > owner->width || chain->height > owner->height))'):
            self.assertIn(needle, header)
        body = '\n'.join(added(files[wsi + 'wsi_common_videoout.c']))
        for needle in ('getenv("RADV_PS5_MOVIE_TAKEOVER")', 'videoout_output.rules &= ~WSI_VIDEOOUT_RULE_MOVIE;',
                       'if (!current || !(videoout_output.rules & WSI_VIDEOOUT_RULE_MOVIE))',
                       'videoout_hidden_out_of_date_locked(const struct wsi_videoout_swapchain *chain)',
                       'chain->inside = why && !strcmp(why, "a newer, smaller window\'s");', '*why = "an older, larger window\'s";'):
            self.assertIn(needle, body)

    def test_lock(self):
        radv = lock()['wine_ps5']['radv']
        self.assertEqual([e['file'][:9] for e in radv['patches']][:15], [f'radv/{n:04d}' for n in range(1, 16)])
        for e in radv['patches'][12:15]:
            self.assertEqual(e['sha256'], RADV23[int(e['file'][5:9])][1])
        before = json.loads((OUT / f'package/{PREVIOUS}/UPSTREAM-{PREVIOUS}.json').read_text())['wine_ps5']['radv'] \
            if (OUT / f'package/{PREVIOUS}/UPSTREAM-{PREVIOUS}.json').is_file() else None
        if before:                                          # 0001-0012 are .22's, byte for byte
            self.assertEqual(radv['patches'][:12], before['patches'])
        released = radv['previous'].get(VERSION) or radv if not is_current() else radv   # .24 left RADV as .23 had it
        if released is radv and radv['previous'].get('0.2.0-ps5steam.36'):      # .37 (RADV 0016): .23's pins kept from .24 to .36
            released = radv['previous']['0.2.0-ps5steam.36']
        self.assertEqual((released['ps5_mesa']['patched_revision'] if 'ps5_mesa' in released else released['patched_revision'],
                          released['archive_sha256']), (RADV_REVISION, RADV_ARCHIVE))
        self.assertEqual(radv['previous'][PREVIOUS], {'patched_revision': 'a13d2e2370ac52af1822d39accbb04a1084d5f1f',
                                                      'archive_sha256': 'd795bad8cd31ce4ebf0f7dbcdc9f137cd2a003b504eefb6ffc7862dae6d0949d',
                                                      'patches': 12})
        self.assertEqual(radv['volume'], 'ps5steam-pc5-radv')
        self.assertIn('0.2.0-ps5steam.23 (PEERS B25/B26)', radv['origin'])
        for name in RADV_SWITCHES.values():
            self.assertIn(name, radv['origin'])

    def test_build_script_checks_the_prx(self):
        script = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        for n, name in RADV_SWITCHES.items():
            self.assertIn(f'libvulkan.prx lacks {name} (RADV {n:04d})', script)
            self.assertIn(f"'{name}'", script)
        checks = OUT / 'wine-ps5/patched/checks.txt'
        if not checks.is_file():
            self.skipTest('no wine-ps5 build')
        lines = checks.read_text().splitlines()
        for name in RADV_SWITCHES.values():
            self.assertIn(name, lines)


import tests.test_runtime_prospero as rp  # noqa: E402  (module, not its classes: they are not collected here)


def _borrow(cls, source):
    """cls gets source's fixtures and helpers (no test_* methods: those run in their own module)."""
    for name, value in vars(source).items():
        if name not in vars(cls) and not name.startswith('test') and name not in (
                '__dict__', '__weakref__', '__module__', '__doc__', '__qualname__'):
            setattr(cls, name, value)
    return cls


@unittest.skipUnless(Path('/usr/bin/clang').is_file(), 'no /usr/bin/clang')
class Runtime23RadvEnv(unittest.TestCase):
    """The ways back of RADV 0013-0015 as [debug] env lines: RADV_ family, which the app's editor and the fork's title take."""

    def test_env_names(self):
        lines = [f'{name}=0' for name in RADV_SWITCHES.values()]
        for line in lines:
            with self.subTest(line=line):
                rc, text, path = self.render(rp.CAP_RETURN, env=line)
                self.assertEqual(rc, 0)
                self.assertIn(f'env = {line}\n'.encode(), text)
                self.contract_ok(path)
                self.assertEqual(self.fork_parse(path)['status'], rp.PW_OK)
        codes = json.loads(subprocess.run([str(self.bin), 'envcheck', '0', *lines], capture_output=True, env=rp.ENV,
                                          check=True).stdout)
        self.assertEqual(codes, [0, 0, 0])


_borrow(Runtime23RadvEnv, rp.RuntimeProsperoTests)


ZINK_PATCH = 'zink/0001-wgl-ChoosePixelFormat-picks-only-a-format-SetPixelFo.patch'
ZINK_SHA256 = '01927f08fe7f73809e1e67cb41b028ac3fb574d2ac5a201493ec3b0f867a5ea3'
ZINK_DLLS_23 = {'i386-windows/opengl32.dll': 'f57c885169d94f1ab0ba3dbe2cd6b1460d51e2a69064820c63c76a037d730395',
                'i386-windows/libgallium_wgl.dll': '1abe8d63e23fd6e5506cb488da956ee85c36d2797d8bf5185767fa00a2ce9e34',
                'x86_64-windows/opengl32.dll': '16205f81cc6465d4ac3620a1b0c78979cd57ba7150a9c0fdbbf3eed48b76748f',
                'x86_64-windows/libgallium_wgl.dll': '887f89e69a41924a402a16738f46abae4e0e58ead9fc81b03e6030834afb2ef6'}
ZINK_DLLS_22 = {'i386-windows/opengl32.dll': '74f798429622380d995f525c283a71e0b897acdcc6dbb9af2648368957a9d656',
                'i386-windows/libgallium_wgl.dll': '342b79b139c4178d3041b3708336cde588135999ee6a0cbb8ccb263ee79baffd',
                'x86_64-windows/opengl32.dll': '92f794979f14a9c2e2c634e74ba23940d0f08ac8f80b50cfd2f8b98656f90f3d',
                'x86_64-windows/libgallium_wgl.dll': 'df67770dba76a3f4332d1f14a2a0aec03388439c09bac627ecba1f89cf309689'}


class Runtime23Zink(unittest.TestCase):
    """PEERS B28: patches/zink 0001 = PC5 Zink 0002 (ChoosePixelFormat picks only a format SetPixelFormat takes), applied as one
    commit on PS5_Mesa 4778ff0; the Zink DLLs now link without a PE time stamp (two builds byte for byte the same)."""

    def test_patch(self):
        self.assertEqual(sorted(p.name for p in (PATCHES / 'zink').glob('*.patch')), [ZINK_PATCH.split('/')[1]])
        self.assertEqual(sha256(PATCHES / ZINK_PATCH), ZINK_SHA256)
        text = (PATCHES / ZINK_PATCH).read_text()
        for needle in (BORNARADUSIN, 'Ported from bornaradusin/PC5 a291400369bee82459027f1be242a3706fe379d0', '(MIT, as Mesa)',
                       'index 5b42ba0..681bfe8'):
            self.assertIn(needle, text)
        self.assertEqual(list(parts(text)), ['src/gallium/frontends/wgl/stw_pixelformat.c'])
        self.assertEqual(removed(text), ['   count = stw_pixelformat_get_extended_count(hdc);'])
        code = [l for l in added(text) if not (l.startswith('   /*') or l.startswith('    *'))]
        self.assertEqual(code, ['   count = stw_pixelformat_get_count(hdc);'])

    def test_lock(self):
        z = lock()['components']['zink']
        self.assertEqual(z['commit'], '4778ff0a643eb7eb45d43c412d4d3d776444060c')
        self.assertEqual(current_or_previous(z, 'patched_revision'), 'e80806494bab0843f9a3aa11a4a921bd23c8b489')
        patches = current_or_previous(z, 'patches')
        self.assertEqual([(p['file'], p['sha256']) for p in patches], [(ZINK_PATCH, ZINK_SHA256)])
        for needle in ('bornaradusin/PC5', 'patches/zink/0002', 'MIT'):
            self.assertIn(needle, patches[0]['origin'])
        self.assertEqual(current_or_previous(z, 'files_in_repo'),
                         [{'path': f'third_party/prospero-win/patches/{ZINK_PATCH}', 'sha256': ZINK_SHA256,
                           'to': f'ps5steam-source/{ZINK_PATCH}'}])
        dlls = current_or_previous(z, 'dlls')
        self.assertEqual(dlls, ZINK_DLLS_23)
        self.assertEqual(z['previous'][PREVIOUS]['dlls'], ZINK_DLLS_22)
        self.assertFalse(set(dlls.values()) & set(ZINK_DLLS_22.values()))
        self.assertEqual(z.get('capabilities', []), [])
        self.assertIn('--no-insert-timestamp', z['built_by'])

    def test_staged_dlls_have_no_link_stamp(self):
        staged = OUT / 'components/zink'
        if not all((staged / rel).is_file() for rel in ZINK_DLLS_23):
            self.skipTest('Zink not staged (runtime_build.py components)')
        for rel, digest in ZINK_DLLS_23.items():
            data = (staged / rel).read_bytes()
            if hashlib.sha256(data).hexdigest() != digest:
                self.skipTest(f'staged {rel} is of another release')
            pe = struct.unpack_from('<I', data, 0x3c)[0]
            self.assertEqual(data[pe:pe + 4], b'PE\0\0', rel)
            self.assertEqual(struct.unpack_from('<I', data, pe + 8)[0], 0, rel)

    def test_package(self):
        meta, path, files = package_files(self)
        for rel, digest in ZINK_DLLS_23.items():
            self.assertEqual(files.get(f'{TITLE}win/mesa-zink/{rel}'), digest, rel)
        self.assertEqual(files.get(f'{TITLE}ps5steam-source/{ZINK_PATCH}'), ZINK_SHA256)
        source = zipfile.ZipFile(path).read(f'{TITLE}ps5steam-source/SOURCE.txt').decode()
        self.assertIn('zink/0001-0001: opengl32.dll and libgallium_wgl.dll of win/mesa-zink;', source)


DXVK3_DLLS = {'x64/d3d10core.dll': 'bf424bed7750e9388758846305ad1fc1e554d9beed62b94535d43794583ad170',
              'x64/d3d11.dll': '7f1b669faa7225130046dc96c6fae18ba4c99c52a9174df601f83a53e3e30c48',
              'x64/d3d8.dll': '331da81f448915d32bbedf9eb674a033c2f0c39bb7383685d79f75c1b457c4ba',
              'x64/d3d9.dll': 'f1d0f165e80e8040da182ac58ccd5613b1e4ebde1349de964f017e718094f2fa',
              'x64/dxgi.dll': '410bc56fd4676ebf10016fba6a8a936695b0b647b62623b3224fbb864efff008',
              'x86/d3d10core.dll': '5f418dfd738db6a0d2a1f181cdc553ecd4e582b79503d426ad5c8dcafc718437',
              'x86/d3d11.dll': '4317b5071ddd61f8b47d590c9ed61af5890f7b96ebe68101a50969a1b8257384',
              'x86/d3d8.dll': '54a8474e045930234ba56ed0ecdd6225b3565d68c2d544a74966c236cefe9a3a',
              'x86/d3d9.dll': 'c81ff089d556701ef526cb3d0e3617ef12aeb47a498ef53168de84768f43f156',
              'x86/dxgi.dll': '1784c47ccc99102d79fb9695d0653d9bf16ad5189b9cce2fe5bb138a9ff4ec01'}
DXVK2_DLLS_22 = {'x64/d3d10core.dll': '7e0d9a9e433a81974f134a753fb8e51ee1e055d536239665635281309abd0eca',   # template default
                 'x64/d3d11.dll': 'a73f41365c34efe20d41153f109618cbfee2fc701221dfd4e91f297d8458622e',
                 'x64/d3d8.dll': '47099ada7e15c27c35c4d15747026f13733854b64afd4cdc5488922f06be8b75',
                 'x64/d3d9.dll': '35532b2e81a16fb0c3e272d8ca546d60b52a897d93eb9ec71eb45bc198623bad',
                 'x64/dxgi.dll': 'af8838ef41d7dc1dc1c9d9dab38d88af527eb9855cf5dfc28f89a76f5b918c43',
                 'x86/d3d10core.dll': '4093d8d2bce3c5ce0d1600bbaa7e2082a35d2b8527038e30af1657fd0a9b73c3',
                 'x86/d3d11.dll': '6009a92ef33a0bc7b192f793a6961019514f08495fff0e50f8eb25b50c7bc2db',
                 'x86/d3d8.dll': 'ae082f1d137be4e668d2dd7c3cb5c64ffad76354fdc62fc1eef2a4a7516fdcfc',
                 'x86/d3d9.dll': '1e5fe37912dbe7dfe4a7a3fade3f7e5431545226c6c9d2b3d2b9602434832ba5',
                 'x86/dxgi.dll': '90e81fac42ffee700470a2d6248f1468e1df2c4187d1bb4d06226f2f339cd2ff'}
DXVK3_AUTHORS = {**{n: 'Manuel Pereira' for n in (1, *range(3, 13))}, 2: 'lavavex', 13: 'bornaradusin', 14: 'bornaradusin',
                 17: 'bornaradusin', 18: 'bornaradusin', 15: 'SuperLeiyan', 16: 'Mihawk', 19: 'Leonardo Lobato'}


def dxvk3_series() -> list:
    return sorted((PATCHES / 'dxvk3').glob('*.patch'))


class Runtime23Dxvk3(unittest.TestCase):
    """PEERS C37: DXVK 3.1.1 with patches/dxvk3 0001-0019 (ports of the 2.6.2 series, lavavex's, PC5's, MihawkOS's, Playden's;
    Zlib) beside the title (<title>/dxvk3/{x64,x86}) for a game whose profile asks for it (capability dxvk3, app bit 31);
    the template keeps DXVK 2.6.2-prospero3-ps5steam.2."""

    def test_series(self):
        series = dxvk3_series()
        self.assertEqual([int(p.name[:4]) for p in series], list(range(1, 20)))
        for p in series:
            text = p.read_text()
            n = int(p.name[:4])
            with self.subTest(patch=p.name):
                self.assertTrue(text.startswith('From 0000000000000000000000000000000000000000'))
                author = re.search(r'(?m)^From: (.*?) <', text).group(1)
                self.assertEqual(author, DXVK3_AUTHORS[n])
                self.assertNotIn(SYSOPHELPER, text)
                self.assertTrue(re.search(r'(?m)^Ported from .*\(Zlib\)$', text), 'no Ported from ... (Zlib) line')
                self.assertFalse([l for l in added(text) if 'padVsOutputs' in l])
        hud = series[8].read_text()
        for needle in ('addItem<HudTitleMenuItem>("menu", -1);', '0x50574D01u', 'MenuVersion = 1u', 'MenuLines = 16u',
                       'MenuColumns = 48u', 'const Rc<DxvkCommandList>&ctx'):
            self.assertIn(needle, hud)
        share = parts(series[12].read_text())
        for name in ('DXVKLocalShareFindDevice', 'DXVKLocalShareAdd', 'DXVKLocalShareOpen', 'DXVKLocalShareRemove'):
            self.assertIn(name, '\n'.join(added(share['src/d3d11/d3d11.def'])))
        self.assertIn('const DxvkDeviceFeatures& features() const', '\n'.join(added(share['src/dxvk/dxvk_adapter.h'])))
        self.assertIn('if (!device->features().khrExternalSemaphoreWin32)', series[18].read_text())

    def test_lock(self):
        pw = lock()
        d = pw['components']['dxvk3']
        expect = {'version': '3.1.1', 'build': '3.1.1-ps5steam.1', 'repository': 'https://github.com/doitsujin/dxvk.git',
                  'commit': 'b1a1c99ab52b687cf950d62c88bc2fa316b41663', 'license': 'Zlib', 'to': 'dxvk3',
                  'from': 'dlls/dxvk-3.1.1-ps5steam.1', 'capabilities': ['dxvk3'],
                  'licenses': {'dxvk-LICENSE': 'a5cb1a6ded7d2d7e92d550ba28edd21be2d1d4044662b399887351023e30ce64'}}
        for key, value in expect.items():
            self.assertEqual(current_or_previous(d, key), value, key)
        self.assertNotIn('template', d)
        self.assertEqual(current_or_previous(d, 'dlls'), DXVK3_DLLS)
        self.assertEqual([(p['file'], p['sha256']) for p in current_or_previous(d, 'patches')],
                         [(f'dxvk3/{p.name}', sha256(p)) for p in dxvk3_series()])
        dxvk = pw['components']['dxvk']                                 # the default stays 2.6.2
        dxvk = dxvk.get('previous', {}).get('0.2.0-ps5pcgl.46', dxvk)
        self.assertEqual(dxvk['build'], '2.6.2-prospero3-ps5steam.2')
        self.assertEqual(dxvk['dlls'], DXVK2_DLLS_22)
        self.assertIn('dxvk3', pw['fork']['capabilities'])
        import runtime_manifest
        self.assertIn('dxvk3', runtime_manifest.CAPABILITIES)
        template = pw['build']['template']      # not in the template (its derivation text may name it)
        self.assertFalse([name for name in (*template['registries'], *template.get('user_registries', [])) if 'dxvk' in name])
        self.assertNotIn('template', d)
        self.assertIn('RUNTIME_CAP_DXVK3=1u<<31', (ROOT / 'src/runtime_prospero.h').read_text())
        self.assertIn('{"dxvk3",RUNTIME_CAP_DXVK3}', (ROOT / 'src/runtime_prospero.c').read_text())
        self.assertIn('RUNTIME_CAP_CHILD_PROCESSES=1u<<29', (ROOT / 'src/runtime_prospero.h').read_text().replace(' ', ''))

    def test_staged_build(self):
        build = ROOT / '.local/runtime04/pe/dlls/dxvk-3.1.1-ps5steam.1/build.json'
        if not build.is_file():
            self.skipTest('DXVK 3.1.1 not built here (runtime04_pe.py dxvk3-build)')
        doc = json.loads(build.read_text())
        self.assertEqual({rel: f['sha256'] for rel, f in doc['files'].items()}, DXVK3_DLLS)
        self.assertIn('byte for byte the same', doc['reproducible'])
        self.assertEqual([(p['file'], p['sha256']) for p in doc['patches']],
                         [(p['file'], p['sha256']) for p in current_or_previous(lock()['components']['dxvk3'], 'patches')])

    def test_package(self):
        meta, path, files = package_files(self)
        for rel, digest in DXVK3_DLLS.items():
            self.assertEqual(files.get(f'{TITLE}dxvk3/{rel}'), digest, rel)
        self.assertEqual(files.get(f'{TITLE}win/wine/share/wine/licenses/dxvk3/dxvk-LICENSE'),
                         'a5cb1a6ded7d2d7e92d550ba28edd21be2d1d4044662b399887351023e30ce64')
        for p in dxvk3_series():
            self.assertEqual(files.get(f'{TITLE}ps5steam-source/dxvk3/{p.name}'), sha256(p), p.name)
        manifest = json.loads(zipfile.ZipFile(path).read(TITLE + 'ps5steam-runtime.json'))
        self.assertIn('dxvk3', manifest['capabilities'])
        self.assertIn('dxvk3', meta['capabilities'])
        source = zipfile.ZipFile(path).read(f'{TITLE}ps5steam-source/SOURCE.txt').decode()
        self.assertIn('dxvk3/0001-0019: dxvk3/, for the games whose profile asks for it;', source)
        from tests.test_runtime_build import caps_of
        self.assertEqual(caps_of(manifest['capabilities']) & (1 << 31), 1 << 31)

    def test_template_keeps_dxvk_2(self):
        if not TEMPLATE_ZIP.is_file():
            self.skipTest('no .23 template (runtime_build.py template-overlay)')
        files = zip_files(TEMPLATE_ZIP, f'ps5steam/runtime/template/{VERSION}/')
        folders = {'x64': 'drive_c/windows/system32', 'x86': 'drive_c/windows/syswow64'}
        for rel, digest in DXVK2_DLLS_22.items():
            arch, name = rel.split('/')
            self.assertEqual(files.get(f'{folders[arch]}/{name}'), digest, rel)
        self.assertFalse([n for n in files if '/dxvk3/' in n or n.startswith('dxvk3/')])


# ---- the fold of 2026-11-17: fork 0090-0093 (PEERS B30, B34, C40, C39 P4) into the unreleased .23 ---------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Fold(unittest.TestCase):
    """Phase 2 of the night (2026-11-17 04:40-08:15): the partial items' reviewed work, folded into .23 before it shipped
    (test_spec.md of the groups p-wtests, p-net, p-media and p-steam)."""
    def test_fork_patches_lock_and_authorship(self):
        fork = lock()['fork']
        entries = {int(p['file'][:4]): p for p in fork['patches'] if int(p['file'][:4]) in FOLD}
        self.assertEqual(sorted(entries), sorted(FOLD))
        if is_current():                                                       # later releases append (0094: .24)
            self.assertEqual(max(int(p['file'][:4]) for p in fork['patches']), max(FOLD))
        for n, entry in entries.items():
            self.assertEqual(entry['sha256'], sha256(PATCHES / entry['file']), n)
            self.assertEqual(entry['capabilities'], [], n)                     # the capability word stays full: no new bit
            self.assertIn('LGPL-2.1-or-later', entry['origin'], n)
            self.assertIn('\n' + SYSOPHELPER + '\n', fork_text(n), n)
        for n, needle in ((90, '1922abe'), (90, '17ab677'), (90, 'PEERS B30'), (91, 'Wine patch 1187'), (91, 'PEERS B34'),
                          (92, 'GloriousEggroll'), (92, '2017'), (92, 'PEERS C40'), (93, 'idea only'), (93, 'PEERS C39 P4')):
            self.assertIn(needle, entries[n]['origin'], n)
        self.assertEqual([int(n[:4]) for n in sorted(p.name for p in (series_tree() / 'wine/patches').glob('1*.patch'))
                          if 1187 <= int(n[:4]) <= 1199], [1187, 1191, 1192, 1193])   # 1188-1190, 1194, 1197-1199 unused

    def test_wtests_ported_programs(self):
        """B30: Playden's two LGPL host-Wine checks, ported with their origin; the host Wine stages every header."""
        for name, commit in (('tests/wine_written_files.c', '1922abe'), ('tests/wine_directory_watch.c', '17ab677')):
            text = (series_tree() / name).read_text()
            self.assertTrue(text.startswith('/* SPDX-License-Identifier: LGPL-2.1-or-later'), name)
            self.assertIn(f'Ported from Playden (leolobato/prospero-win {commit}, Leonardo Lobato', text)
        make = fork_added('Makefile', [90])
        for runner in ('tests/test_wine_written_files.py', 'tests/test_wine_directory_watch.py', 'tests/test_build_host_wine_staging.py'):
            self.assertIn(runner, make)
        staged = fork_added('tools/build_host_wine.sh', [90, 91, 92])
        for entry in ('net/pw_nettables.h:dlls/nsi', 'media/pw_media_ge.h:dlls/mfreadwrite', 'children/pw_children_budget.h:server'):
            self.assertIn(entry, staged)

    @unittest.skipUnless((ROOT / '.local/fork/tests/test_build_host_wine_staging.py').is_file(), 'no fork checkout (.local/fork)')
    def test_fork_staging_checks(self):
        """The fork's own staging checks on the fork checkout (fork.py checkout of this series): each header a Wine patch
        includes is staged by both build scripts (the cross of 0091/0092 with 0090 found two gaps at the fold)."""
        tree = ROOT / '.local/fork'
        head = subprocess.run(['git', '-C', str(tree), 'rev-parse', 'HEAD'], capture_output=True, text=True).stdout.strip()
        title = lock()['fork']
        if head != (title['eboot_build_id'] or head):
            self.skipTest(f'.local/fork is at {head[:12]}, not the locked title build')
        for script, expect in (('tests/test_build_host_wine_staging.py', 'host wine staging passed'),
                               ('tests/test_build_wine_ps5.py', f'wine ps5 patch series passed')):
            out = subprocess.run([sys.executable, script], cwd=tree, capture_output=True, text=True, timeout=600)
            self.assertEqual(out.returncode, 0, (out.stdout + out.stderr)[-2000:])
            self.assertIn(expect, out.stdout)

    def test_net_1187(self):
        """B34: with PW_REAL_NETTABLES=1 the TCP/UDP tables come from the wineserver; the statistics stay unavailable."""
        self.assertEqual(wine_files(wine_patch(1187)), ['dlls/nsi/nsi.c'])
        a = wine_added(1187)
        for needle in ('#include "pw_nettables.h"', 'nettables() != PW_NETTABLES_REAL', 'get_tcp_connections', 'get_udp_endpoints',
                       'wine_server_call', '"wine: PW_REAL_NETTABLES=1: NSI table %d asked for; %s\\n"'):
            self.assertIn(needle, a)
        header = (series_tree() / 'wine/ps5/net/pw_nettables.h').read_text()
        for needle in ('pw_net_bsd_tcp_state', 'PW_NETSOURCE_UNAVAILABLE', 'pw_netsource_probe_pcblist'):
            self.assertIn(needle, header)
        self.assertNotIn('#include <', header)
        title = (series_tree() / 'native/pw_netctl_ps5.c').read_text()
        self.assertLess(title.index('pw_nettables_mode(switch_value) != PW_NETTABLES_REAL'), title.index('sysctlbyname'))
        self.assertIn('cp "$root/wine/ps5/net/pw_nettables.h" "$tree/dlls/nsi/pw_nettables.h"', fork_added('tools/build_wine_ps5.sh', [91]))
        run_host(self, [*SAN_CC, 'tests/test_pw_nettables.c'], series_tree(), 'test_pw_nettables: ok')
        run_host(self, [*SAN_CC, '-DPW_NETCTL_PS5_HOST_TEST', 'tests/test_pw_netctl_ps5.c', 'native/pw_netctl_ps5.c'], series_tree(),
                 'test_pw_netctl_ps5: ok')

    def test_media_1191_1193(self):
        """C40: GE-Proton's source reader rebuilt byte for byte (blob 3b55129), chosen only with PW_MEDIA_GE exactly 1."""
        p = wine_patch(1191)
        self.assertEqual(wine_files(p), ['dlls/mfreadwrite/reader_ge.c'])
        for needle in ('Co-authored-by: atty303', 'Co-authored-by: Mihawk', 'Ported from MihawkOS (PS5_MihawkOS ee6f5304)',
                       'LGPL-2.1-or-later'):
            self.assertIn(needle, p)
        body = '\n'.join(added(parts(p)['dlls/mfreadwrite/reader_ge.c'])) + '\n'
        blob = subprocess.run(['git', 'hash-object', '--stdin'], input=body, capture_output=True, text=True).stdout.strip()
        self.assertEqual(blob, '3b5512929939af3a5349b3ed8aadbc2f4c310103')
        a = wine_added(1192)
        for needle in ('#include "pw_media_ge.h"', 'pw_media_ge_reader_selected', 'GetEnvironmentVariableA(PW_MEDIA_GE_VARIABLE',
                       '"mfreadwrite: PW_MEDIA_GE=1, GE-Proton\'s source reader selected\\n"', 'pw_ge_create_source_reader_from_source'):
            self.assertIn(needle, a)
        a = wine_added(1193)
        for needle in ('AV_CODEC_ID_VC1', 'AV_CODEC_ID_WMV3', 'pw_media_ge_wmv_pts', 'VC-1/WMV3 frame times follow the frame rate'):
            self.assertIn(needle, a)
        p = wine_patch(1193)
        self.assertIn('Co-authored-by: Proton GE Team', p); self.assertIn('Ported from MihawkOS', p)
        header = (series_tree() / 'wine/ps5/media/pw_media_ge.h').read_text()
        self.assertIn('#define PW_MEDIA_GE_VARIABLE "PW_MEDIA_GE"', header)
        self.assertIn('for dir in qasf winegstreamer mfreadwrite', fork_added('tools/build_wine_ps5.sh', [92]))
        run_host(self, [*SAN_CC, 'tests/test_pw_media_ge.c'], series_tree(), 'test_pw_media_ge: ok')

    def test_helper_0093(self):
        """C39 P4: the profile's helper only with PW_CHILDREN=1 and PW_HELPER; the reviewed fixes (NULL slot, O_NOFOLLOW)."""
        helper = (series_tree() / 'native/pw_children_helper.c').read_text()
        self.assertIn('if (n + 4 >= max) return -1;', helper)
        self.assertNotIn('n + 3 >= max', helper)
        main = fork_added('native/wine64_main.c', [93])
        self.assertIn('O_RDONLY | O_CLOEXEC | O_NOFOLLOW', main)
        self.assertIn('pw_helper_parse(getenv(PW_HELPER_ENV), getenv(PW_HELPER_READY_ENV), &children_helper)', main)
        self.assertIn('helper_parse == PW_HELPER_PARSE_OK && run_status == 0', main)    # only when the children run module started
        self.assertIn('native/pw_children_helper.c', fork_added('tools/build_native.sh', [93]))
        self.assertIn('test_pw_children_helper', (ROOT / 'docker/runtime/build-title.sh').read_text())
        run_host(self, [*SAN_CC, 'tests/test_pw_children_helper.c', 'native/pw_children_helper.c'], series_tree(),
                 'pw_children_helper: ok')
        app = (ROOT / 'src/game_launch.c').read_text()
        self.assertIn('PW_HELPER', app)


# ---- the switches: names, defaults, and that a profile can set every one --------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime23Switches(unittest.TestCase):
    def test_each_switch_is_read_where_it_says(self):
        where = {'PW_WOW_RETIRED_FLUSH': fork_added('wine/wowprospero/unix.c', range(75, 80)),
                 'PW_FD_LOANS': wine_added(1126), 'PW_PARK_LOCKED': wine_added(1126), 'PW_DIR_WATCH': wine_added(1127),
                 'PW_POLL_BUDGET_US': wine_added(1127), 'PW_SAFE_SUSPEND': wine_added(1132),
                 'PW_THREAD_PRIORITY_CEILING': wine_added(1134), 'PW_XINPUT_HID': wine_added(1139),
                 'PW_REAL_NETTABLES': (series_tree() / 'wine/ps5/net/pw_netctl.h').read_text(),
                 'PW_WINDOW_ORDER': wine_added(1148), 'PW_SMALL_SECTIONS': fork_added('wine/ps5/pw_wine_dmem_ps5.c', [86]),
                 'PW_MEDIA_GE': (series_tree() / 'wine/ps5/media/pw_media_ge.h').read_text(),
                 'PW_HELPER': (series_tree() / 'native/pw_children_helper.h').read_text(),
                 'PW_HELPER_READY': (series_tree() / 'native/pw_children_helper.h').read_text()}
        self.assertEqual(set(where), set(SWITCHES))
        for name, text in where.items():
            self.assertIn(f'"{name}"', text, name)
            self.assertTrue(name.startswith('PW_') and not name.startswith('PW_QPC_TSC_'), name)   # the title's [debug] env family

    def test_defaults(self):
        self.assertIn('pw_fd_env_default_on( getenv( "PW_FD_LOANS" ) )', wine_added(1126))
        self.assertIn('pw_fd_env_default_on( getenv( "PW_PARK_LOCKED" ) )', wine_added(1126))
        header = (series_tree() / 'wine/ps5/files/pw_fd_loans.h').read_text()
        self.assertIn('on unless exactly "0"', header)
        guard = (series_tree() / 'wine/ps5/threads/pw_suspend_guard.h').read_text()
        self.assertIn('pw_safe_suspend_mode', guard)


# ---- the documents (release stage) -----------------------------------------------------------------------------------
@unittest.skipUnless((ROOT / 'docs/RUNTIME_23.md').is_file() and 'fork 0074' in (ROOT / 'docs/RUNTIME_23.md').read_text(),
                     "docs/RUNTIME_23.md has no fork section yet (release stage writes 'fork 0074'-0087)")
class Runtime23Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_23.md', 'docs/en/RUNTIME_23.md'):
            text = (ROOT / path).read_text()
            for needle in ('0074', '0087', 'wine_d3d_config', 'PW_WOW_RETIRED_FLUSH', 'wowprospero.prx', 'PW_FD_LOANS',
                           'PW_SAFE_SUSPEND', 'PW_THREAD_PRIORITY_CEILING', 'PW_XINPUT_HID', 'PW_REAL_NETTABLES', 'PW_WINDOW_ORDER',
                           'PW_SMALL_SECTIONS', '1122', '1186', 'Fallout'):
                self.assertIn(needle, text, (path, needle))

    def test_children_docs(self):
        for path in ('docs/RUNTIME_23.md', 'docs/en/RUNTIME_23.md'):
            text = (ROOT / path).read_text()
            for needle in ('0088', '0089', 'child_processes', 'PW_CHILDREN', 'pw_child.elf', '1155', '1162', 'elfldr'):
                self.assertIn(needle, text, (path, needle))

    def test_fold_docs(self):
        """The fold of 2026-11-17 (fork 0090-0093, Wine 1187 and 1191-1193, unpin) and the new title pin."""
        for path in ('docs/RUNTIME_23.md', 'docs/en/RUNTIME_23.md'):
            text = (ROOT / path).read_text()
            for needle in ('0090', '0093', '1187', '1191', '1193', 'PW_MEDIA_GE', 'PW_HELPER', 'unpin', EBOOT_BUILD_ID[:12]):
                self.assertIn(needle, text, (path, needle))

    def test_components_docs(self):
        """Part components (RADV 0013-0015, Zink 0001, DXVK 3.1.1 beside the title) and the package's pins."""
        for path in ('docs/RUNTIME_23.md', 'docs/en/RUNTIME_23.md'):
            text = (ROOT / path).read_text()
            for needle in ('RADV 0013', '0014', '0015', 'zink/0001', 'dxvk3', 'bit 31', 'RADV_PS5_SPLIT_TRANSFERS',
                           'RADV_PS5_HIDDEN_SWAPCHAIN', 'RADV_PS5_MOVIE_TAKEOVER', 'prefix-wgi.reg', EBOOT_SHA256[:16]):
                self.assertIn(needle, text, (path, needle))


PACKAGE = OUT / f'package/{VERSION}'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.23 not built')
class Runtime23Package(unittest.TestCase):
    def test_lock_copy_title_and_modules(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        fork = lock()['fork']
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertEqual(copy['fork']['eboot_sha256'], fork['eboot_sha256'] if is_current() else fork['previous'][VERSION]['eboot_sha256'])
        self.assertEqual(copy['wine_ps5']['modules_sha256'], modules_of(lock()['wine_ps5'], VERSION))
        self.assertIn('wine_d3d_config', copy['fork']['capabilities'])
        package = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual(package['eboot_sha256'], copy['fork']['eboot_sha256'])
        self.assertIn('wine_d3d_config', package['capabilities'])

    def test_child_loader(self):
        """C39: the package declares child_processes and carries pw_child.elf beside eboot.bin, as the lock pins it."""
        package = json.loads((PACKAGE / 'package.json').read_text())
        self.assertIn('child_processes', package['capabilities'])
        manifest = json.loads((PACKAGE / 'ps5steam-runtime.json').read_text())
        entry = next(f for f in manifest['files'] if f['path'] == 'pw_child.elf')
        self.assertEqual((entry['sha256'], entry['exec']), (CHILD_LOADER_SHA256, False))
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        self.assertEqual(copy['fork']['child_loader_sha256'], CHILD_LOADER_SHA256)


# Pins written after the builds (title x2, wine-ps5 x2; scratchpad integration fork.md, children.md for 0088-0089, fold.md for 0090-0093).
PREVIOUS_LAST = 73
EBOOT_SHA256 = '8ca0db2706f48c697115ba37a67a77a07ba6f814b1c77eed5a2797fa4253c9b1'   # fork 0001-0093 (fold of 2026-11-17), two builds identical
EBOOT_BUILD_ID = '585542196a2ef7b4cb69a4d68926d016cc85d89d'
CHILD_LOADER_SHA256 = '63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b'   # pw_child.elf, the same two builds
WINE_SERIES_SHA256 = '8bdad88492b2b424258e63b194e6b4e3e92e5d7ac08b14fb1b9a514ebe0a0bb8'   # 271 patches (0074-0093)
CHANGED = {   # .23 module pins of the modules .23 changes (.22's are in previous_modules_sha256)
    'i386-windows/dinput.dll': 'b32b70c43cf0844f3aa42d6a613286ccebb2b2424f23975441898239ddb32f97',
    'i386-windows/dinput8.dll': 'f417e01ed8cc38abdebe4582831a880c762ebfb1fea13f6c1786931ebc416db3',
    'i386-windows/iphlpapi.dll': 'e1c135527d64b5918e6c32518d4263c3a86d5c0143e67249e1d6d81fb32fd389',
    'i386-windows/mfreadwrite.dll': '07b926d54e593d6d3aba978bf7a014246ea4cf2ccfe852d27e955faf9f539d63',   # fold 0092 (Wine 1191-1192)
    'i386-windows/nsi.dll': 'aa3b3e97c92012c6580a5d8aff8625c822b6df36cb14d418cba5d8bd109880ed',
    'i386-windows/ntdll.dll': 'c3476ce9bb248e2629e643aa7bed15254d820e8810f60a2c548d31a7e43d7590',
    'i386-windows/quartz.dll': '0ec609c960d2a305e1b83d00e0a6a284c43d1fbf8656a74da882abdb362186bb',
    'i386-windows/rtworkq.dll': 'd58578fcdf6184bbb2e8f1f1d8cae08a55b2fb895a1dc1d4ee201517d9a46280',
    'i386-windows/windows.gaming.input.dll': '6fe2f90a6b9d244b7a5c99327e9209ac2710ec64c8829755fcea93f7e0edc159',
    'i386-windows/wined3d.dll': 'eb188bdea4a7d022e49dce3a019e3bf067037635c245f0b2919ba27cf7b6a8dd',
    'i386-windows/winegstreamer.dll': '0df8334fd6cc8d107a03f6fa4c56551218fce6f5d8b69c91110c519f0595cf4a',
    'i386-windows/xinput1_3.dll': 'd84901e8e5f33aee1509f1a42a8331aa97eed2dbaf33c3caddcf17fbdcd015db',
    'x86_64-unix/libvulkan.prx': '7df928f13706c9ede1c7b712f1e4a44e802338126cb61ee926661fa66cfd9ada',
    'x86_64-unix/ntdll.prx': 'b2860244d7c9ff67222405c724d4e9fa239134fb2da35adc57ffc05adf10459b',
    'x86_64-unix/win32u.prx': 'a0fc21d1b51f74066a742299ff2c80a3c1d14cf904056cf03c1137a74f2b12a3',
    'x86_64-unix/winedmo.prx': '7864a8d0c3a0765142ba2e95e542b47e14866e20b0afd15ff75236a769060dbb',
    'x86_64-unix/winegstreamer.prx': '6b645794a8d1e52e825cab4c3134c94b7fc6464753870e0cbeec43ffd5c98261',
    'x86_64-unix/wineserver.prx': 'c00638d86a0b7bf06ab5da7aab29816d5e46d6657a699e5e9506d96c196d0de3',
    'x86_64-unix/xinput1_3.prx': 'b135a53c8b605547556ce68c8923f2ae32f92ede5a2ead261cf21a99953b223b',
    'x86_64-windows/dinput.dll': 'b9877fb0ebb2915c0d9d40bf29d22a99112f3613c7cd4dd343e7be3c0394e68a',
    'x86_64-windows/dinput8.dll': '478e29eb0a24d7afbf589951c6dec551a5f16aa35560881edbc3354c5cfc5c45',
    'x86_64-windows/iphlpapi.dll': '4e2c42a7e635041fa6a53bda6eba112defbab7a753bcbf30c9b957fe66a5eeb0',
    'x86_64-windows/mfreadwrite.dll': 'f8646cbbfd87b8c491cb401352539e85b15702bb078c8e5444983c219d824d6e',   # fold 0092 (Wine 1191-1192)
    'x86_64-windows/nsi.dll': 'a95c4300d1cbbf00690b24cef1a49396178c75d3aceec8e717d55879c06f52b8',
    'x86_64-windows/ntdll.dll': '9ab8e223f592239e9d73f645ae262c026c251c9c9175b83007e61d9678905534',
    'x86_64-windows/quartz.dll': 'ceb8be3fcad75ccfed264fd1bbd70fed5d8fd13352991d4f3625865d6161042b',
    'x86_64-windows/rtworkq.dll': 'a76538744753870a7b257f689bf90a28ebf1ec227ac6141039355a1d232f9701',
    'x86_64-windows/windows.gaming.input.dll': 'e0420f6186a2a8be63cb0da53ba823b3641aebbf7c43345a09eb1b23777fa981',
    'x86_64-windows/wined3d.dll': 'ef5d258a952a1120a3e0f9c4dfacee220c92892b848da160f793559a53b8e6e9',
    'x86_64-windows/winegstreamer.dll': '1f2a6f92dc414006dcc07d273c92fe1d4c92983dc2345697838bbc37242c978d',
    'x86_64-windows/xinput1_3.dll': '82515053ccb0fe4abcbce39153d38d5947d983f160a0acb37160ce88cc85a6d7',
}


if __name__ == '__main__':
    unittest.main()
