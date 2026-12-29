# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.21 (night 2026-11-16, docs/NIGHT_PLAN_2026-11-16.md; docs/research/PEERS_2026-11-16.md A1 items 1-19
and the runtime side of A2): fork patches 0060-0072 (VideoOut drain, Wine 1085-1121 with their fork files, PC5 0120/0132, the
title's LC_ALL), RADV 0011/0012 (wave32 pixel shaders, PCI ID 1002:73DF), DXVK 0007, VKD3D-Proton 0002 and the lock
(UPSTREAM.json) that pins them; the app side of the contract (capabilities chromium_memory = bit 27, game_locale = bit 28);
and the release package (template-overlay of .21, the package, the upload folder of .20 -> .21) once built.

The fork's files are rebuilt from the patch series (git apply of every file the series creates, 0001-0072 in order) and the
groups' host tests - C tests and the Python harnesses that compile the Wine patches' own hunks - compiled and run here with
ASan/UBSan, as test_runtime20 rebuilds pw_stall. Files the series only changes (Makefile, tools/build_wine_ps5.sh,
native/wine64_main.c) live in the v0.2.0 tree, which is not on the host: their hunks are checked in the patch text."""
import hashlib
import json
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from tests.leak_terms import leak_terms

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'docker/runtime'))
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
VERSION, PREVIOUS = '0.2.0-ps5steam.21', '0.2.0-ps5steam.20'
SAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
SAN_CC = ['cc', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *SAN]
RUN_ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
HAVE_CC_GIT = bool(shutil.which('cc') and shutil.which('git'))
NO_CC_GIT = 'no C compiler or git'
# Wine patches of .21, by group (1110 and 1111 were reserved for crypto and stay unused)
WINE21 = {
    'net': (1085, 1086, 1087, 1088), 'mem': (1089, 1090, 1091, 1092, 1093, 1094), 'disk': (1095, 1096),
    'ntdll': (1097, 1098, 1099, 1100), 'misc': (1101, 1102, 1103, 1104), 'd3dx9': (1105, 1106), 'crypto': (1107, 1108, 1109),
    'media': tuple(range(1112, 1120)), 'gpu': (1120, 1121)}
FORK_WINE = {61: 'net', 62: 'mem', 65: 'disk', 66: 'ntdll', 67: 'misc', 68: 'd3dx9', 69: 'crypto', 70: 'media', 71: 'gpu'}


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


def fork_added(path: str, numbers=range(60, 73)) -> str:
    """Every line patches 0060-0072 add to a file of the fork tree (a file of the v0.2.0 tree: Makefile, build scripts)."""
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
    """The files the series creates, as patches 0001-0072 leave them: each patch applied in order with git apply
    --include of those files, every one from 0060 on checked (--check) on the tree the one before it left."""
    if 'path' not in _TREE:
        tree = Path(tempfile.mkdtemp(prefix='runtime21-'))
        includes = [f'--include={name}' for name in created_files()]
        failures, checked = [], []
        for patch in sorted(PATCHES.glob('*.patch')):
            if int(patch.name[:4]) >= 60:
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


def wine_files(text: str) -> set:
    return set(parts(text))


def lock() -> dict:
    return json.loads(LOCK.read_text())


def dxvk21():
    dx = lock()['components']['dxvk']
    return dx.get('previous', {}).get('0.2.0-ps5pcgl.46', dx)


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run_host(test, cmd, cwd, expect):
    """Compile (cmd, without -o) and run a host test in cwd; its stdout must hold expect."""
    exe = Path(cwd) / ('bin-' + Path(cmd[-1]).stem)
    build = subprocess.run([*cmd, '-o', str(exe)], cwd=cwd, capture_output=True, text=True)
    test.assertEqual(build.returncode, 0, build.stderr[-3000:])
    out = subprocess.run([str(exe)], cwd=cwd, capture_output=True, text=True, env=RUN_ENV, timeout=300)
    test.assertEqual(out.returncode, 0, (out.stdout + out.stderr)[-3000:])
    test.assertIn(expect, out.stdout)
    return out.stdout


# ---- the lock --------------------------------------------------------------------------------------------------------
class Runtime21Lock(unittest.TestCase):
    def test_version_previous_pins_and_capabilities(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS], {'eboot_sha256': 'b1dfcea0bdebff54a2374117f2812965e234101817c3cce1774d7460631d0fb7',
                                                     'eboot_build_id': 'b6cab70938e2ea2d6e0abe2216958d4976a34216'})   # .20
        title = fork if fork['runtime_version'] == VERSION else fork['previous'][VERSION]   # .21's title, current or rollback
        self.assertEqual((title['eboot_sha256'], title['eboot_build_id']),
                         ('6014da6d6ccd9f156dd9d006ef8984115c4d9c444f2131f937eb34c36814a0b5',
                          '6f84ec071d154933159a6034d5c5bac88ff7c69a'))
        caps = fork['capabilities']
        self.assertEqual(caps[caps.index('url_open') + 1:caps.index('url_open') + 3], ['chromium_memory', 'game_locale'])
        self.assertEqual(len(caps), len(set(caps)))
        import runtime_manifest
        self.assertTrue(set(caps) <= set(runtime_manifest.CAPABILITIES))
        app = (ROOT / 'src/runtime_prospero.c').read_text()
        self.assertIn('{"chromium_memory",RUNTIME_CAP_CHROMIUM_MEMORY},{"game_locale",RUNTIME_CAP_GAME_LOCALE}', app)
        header = (ROOT / 'src/runtime_prospero.h').read_text()
        self.assertRegex(header, r'RUNTIME_CAP_CHROMIUM_MEMORY=1u<<27\b')
        self.assertRegex(header, r'RUNTIME_CAP_GAME_LOCALE=1u<<28\b')

    def test_every_fork_patch_is_pinned_in_order(self):
        fork = lock()['fork']
        files = sorted(p.name for p in PATCHES.glob('*.patch'))
        numbers = [int(f[:4]) for f in files]
        # .21 is fork 0001-0072; later releases add after it (0.2.0-ps5steam.22: 0073)
        self.assertEqual([n for n in numbers if n <= 72], [n for n in range(1, 73) if n != 9])            # 0009 was never used (fork.not_carried)
        self.assertIn('fork patch number 0009', fork['not_carried'])
        self.assertEqual([p['file'] for p in fork['patches']], files)
        for entry in fork['patches']:
            self.assertEqual(sha256(PATCHES / entry['file']), entry['sha256'], entry['file'])
        caps = {int(p['file'][:4]): p['capabilities'] for p in fork['patches'] if 60 <= int(p['file'][:4]) <= 72}
        self.assertEqual(caps, {n: (['chromium_memory'] if n == 62 else ['game_locale'] if n == 72 else []) for n in range(60, 73)})
        origin = {int(p['file'][:4]): p['origin'] for p in fork['patches']}
        self.assertIn('2ccffbbd040753c2efd2f513c3b9fc3f43530529', origin[60])
        for n in (63, 64):
            self.assertIn('bornaradusin/PC5 v2.3.13 fb458e5', origin[n])
        self.assertIn('0120', origin[63]); self.assertIn('0132', origin[64])

    def test_wine_series_and_modules(self):
        wine = lock()['wine_ps5']
        # .21's: current, or kept when a later release changes it (.22 had .21's series; .23 keeps it as .22's)
        previous = wine['wine_series']['previous']
        series = previous.get(VERSION) or previous.get('0.2.0-ps5steam.22') or wine['wine_series']
        self.assertEqual((series['patches'], series['sha256']),
                         (229, 'e44cdcfbdd92cc1e35e494eabaf8355192e444665ced6a4903048a239180c88d'))   # .20's 194 + 35
        self.assertEqual(wine['wine_series']['previous'][PREVIOUS],
                         {'patches': 194, 'sha256': '3b9d4e70ccacbed6fdd5e0a19a8c463b4742e229f90b669d11dc40afe7c5e941'})
        self.assertEqual(194 + sum(len(v) for v in WINE21.values()), 229)
        # .21's modules: the current pins until a later release changes one (then previous_modules_sha256 keeps .21's).
        pins = modules_of(wine, VERSION)
        ship, sizes = sorted(pins), wine['modules_size']
        self.assertEqual(len(ship), len(set(ship)))
        self.assertLessEqual(set(ship), set(sizes))
        if is_current():
            self.assertEqual(set(ship), set(wine['ship'])); self.assertEqual(set(ship), set(sizes))
        new = ['iphlpapi', 'msvcp80', 'msvcp90', 'dbghelp', 'quartz', 'colorcnv', 'msvproc', 'mfplat', 'mfreadwrite', 'mf',
               *[f'd3dx9_{n}' for n in range(24, 44)]]
        old = wine['previous_modules_sha256'][PREVIOUS]
        for arch in ('i386', 'x86_64'):
            for module in new:
                path = f'{arch}-windows/{module}.dll'
                self.assertIn(path, ship)
                self.assertIsNone(old[path], path)                                   # not shipped by .20
        changed = {'x86_64-unix/ntdll.prx': '81a41bed6847', 'x86_64-unix/wineserver.prx': 'b080d3a5755c',
                   'x86_64-unix/win32u.prx': 'accfeab9e40f', 'x86_64-unix/winedmo.prx': '15cfe4e84b03',
                   'x86_64-unix/winegstreamer.prx': 'c7c9f5278346', 'x86_64-unix/libvulkan.prx': '1eca8bf9786e',
                   'x86_64-windows/ntdll.dll': 'f86f8682ddbb', 'i386-windows/ntdll.dll': '6ebd3f7518a1',
                   'x86_64-windows/kernelbase.dll': '5bbddfacd7d6', 'i386-windows/kernelbase.dll': 'e5a24912ff2a',
                   'x86_64-windows/wined3d.dll': '207c5a2c1d01', 'i386-windows/wined3d.dll': '341666aaaf66',
                   'x86_64-windows/amd_ags_x64.dll': 'b91d0ffab100', 'i386-windows/amd_ags_x64.dll': '9d4d54b75ee1',
                   'x86_64-windows/winegstreamer.dll': '0fee2125d0ec', 'i386-windows/winegstreamer.dll': 'cce4df88f9a7',
                   'x86_64-windows/wow64.dll': 'f60d653da5c8'}
        for path, prefix in changed.items():
            self.assertTrue(old[path].startswith(prefix), path)                     # .20's module kept for the way back
            self.assertNotEqual(pins[path], old[path], path)
        self.assertEqual(pins['x86_64-unix/ntdll.prx'], '05a8886f9db9e2cb40045f97e90b55ed00631a62643581601534e4eb513a1395')
        self.assertEqual(pins['x86_64-unix/libvulkan.prx'], '24204c659c8f8672899852211b87a3775df6340a5dd9dfc481c56b77ec56d1fb')
        for path, digest in old.items():                                             # everything else is .20's byte for byte
            if path not in changed and digest is not None:
                self.assertEqual(pins.get(path), digest, path)
        # crypto group: crypt32.prx/secur32.prx stay the release's (1107 acts through ntdll.prx's loader pin); no bcrypt.prx
        self.assertNotIn('x86_64-unix/bcrypt.prx', ship)
        self.assertIn('runtime_0.2.0-ps5steam.21', wine['checks'])

    def test_built_modules_match_the_pins(self):
        """The patched Wine build of this checkout (.toolchain/runtime/wine-ps5/patched), when it is the locked one: every
        shipped module's digest, the strings build-wine-ps5.sh checks for the .21 patches and its host tests."""
        out = ROOT / '.toolchain/runtime/wine-ps5/patched'
        wine = lock()['wine_ps5']
        sums = out / 'SHA256SUMS'
        if not sums.is_file() or modules_of(wine, VERSION)['x86_64-unix/ntdll.prx'] not in sums.read_text():
            self.skipTest('no Wine build of .21 here')
        built = {line.split()[1]: line.split()[0] for line in sums.read_text().splitlines() if line.strip()}
        for path, digest in wine['modules_sha256'].items():
            arch, name = path.split('/', 1)
            key = f'prx/{name}' if arch == 'x86_64-unix' else f'pe/{path}'
            if key in built:
                self.assertEqual(built[key], digest, path)
            else:
                self.assertEqual(arch, 'x86_64-unix', path)                          # a PRX the build links elsewhere
        checks = (out / 'checks.txt').read_text()
        self.assertIn('series: 229 patches, sha256 e44cdcfbdd92cc1e35e494eabaf8355192e444665ced6a4903048a239180c88d', checks)
        for line in ('pw_videoout_quiesce', 'RADV_PS5_PS_WAVE64', 'PW_CHROMIUM_MEMORY', 'PW_DATA_RESERVE_MB', 'PW_PS5_GPU_REGION',
                     'WINE_PS5_HIGH_RESERVE_ELSEWHERE', 'win32u: AMD Radeon PlayStation 5 GPU',
                     'server: wine-ps5: socket %s of %u bytes refused by the kernel, %u set'):
            self.assertIn('\n' + line + '\n', checks)
        self.assertIn("\nwine-ps5: the GPU driver's device memory %p-%p is no place for Windows memory", checks)
        log = (out / 'host_tests.log').read_text()
        for line in ('wine ps5 patch series passed: 229 patch(es)', 'pw_net passed', 'pw_wine_vm: PASS', 'test_pw_disk_space passed',
                     'wine cwd passed', 'test_pw_ntdll_query: ok', 'test_pw_desktop_send: ok', 'test_pw_console_nowin: ok',
                     'fx function passed', 'test_pw_media_rules: ok', 'control messages passed', 'adapters without DNS passed',
                     'socket buffers passed', 'test_ags_ps5_gpu passed', 'wine gpu identity passed'):
            self.assertIn(line, log)

    def test_build_scripts_check_the_new_patches(self):
        script = (ROOT / 'docker/runtime/build-wine-ps5.sh').read_text()
        for needle in ("libvulkan.prx lacks pw_videoout_quiesce (fork 0060)", "libvulkan.prx lacks RADV_PS5_PS_WAVE64 (RADV 0011)",
                       'PW_CHROMIUM_MEMORY PW_PS5_GPU_REGION WINE_PS5_HIGH_RESERVE_ELSEWHERE PW_DATA_RESERVE_MB',
                       "ntdll.prx lacks Wine 1094's message", "wineserver.prx lacks Wine 1088's message",
                       "win32u.prx lacks the GPU's name (Wine 1120)", 'no $arch amd_ags_x64.dll with Wine 1121',
                       'test_pw_net', 'test_pw_wine_vm', 'test_pw_disk_space', 'test_pw_ntdll_query', 'test_pw_desktop_send',
                       'test_pw_console_nowin', 'test_pw_fx_function', 'test_pw_tls_keep', 'test_pw_debug_regs', 'test_pw_media_rules',
                       'test_wine_sock_buffer_halving test_wine_gpu_identity'):
            self.assertIn(needle, script)
        modules = re.search(r'for module in (iphlpapi .*?); do', script, re.S).group(1).split()
        self.assertEqual(set(modules) - {'\\'}, {'iphlpapi', 'msvcp80', 'msvcp90', 'dbghelp', 'quartz', 'colorcnv', 'msvproc', 'mfplat',
                                                 'mfreadwrite', 'mf', *[f'd3dx9_{n}' for n in range(24, 44)]})
        title = (ROOT / 'docker/runtime/build-title.sh').read_text()
        self.assertEqual(title.count('test_pw_videoout_quiesce'), 2)                 # built and run
        self.assertIn('test_display_quiesce_wiring.py', title)


# ---- the series applies; authorship ---------------------------------------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21Series(unittest.TestCase):
    def test_patches_apply_in_order(self):
        series_tree()
        self.assertEqual(_TREE['failures'], [])
        self.assertEqual(_TREE['checked'][:13], list(range(60, 73)))

    def test_wine_patches_of_each_group(self):
        names = sorted(p.name for p in (series_tree() / 'wine/patches').glob('1*.patch'))
        new = [n for n in names if 1085 <= int(n[:4]) <= 1121]                    # later releases add after 1121 (.23: 1122+)
        self.assertEqual([int(n[:4]) for n in new], sorted(n for v in WINE21.values() for n in v))
        for name in new:
            self.assertRegex(name, r'^[0-9]{4}-[a-z0-9][a-z0-9-]*\.patch$')
        for n, group in FORK_WINE.items():                                  # each group's patches come with its fork patch
            carried = sorted(int(p.split('/')[-1][:4]) for p in parts(fork_text(n)) if p.startswith('wine/patches/'))
            self.assertEqual(carried, list(WINE21[group]), n)
        for n in (60, 63, 64, 72):
            self.assertFalse([p for p in parts(fork_text(n)) if p.startswith('wine/patches/')], n)

    def test_authorship(self):
        authors = {60: 'mpereiraesaa <manuelpereiralds@gmail.com>', 63: 'bornaradusin <bornaradusin@users.noreply.github.com>',
                   64: 'bornaradusin <bornaradusin@users.noreply.github.com>'}
        for n in range(60, 73):
            text = fork_text(n)
            self.assertIn('\nFrom: ' + authors.get(n, 'sysophelper <sysophelper@gmail.com>') + '\n', text, n)
            [self.assertNotIn(term, text.lower(), n) for term in leak_terms()]
        mihawk, borna, playden = ('Mihawk <163614687+mihawk-99@users.noreply.github.com>', 'bornaradusin <bornaradusin@users.noreply.github.com>',
                                  'prospero-win <prospero-win@invalid>')
        wine_authors = {
            1085: 'Leonardo Lobato <leo@lobato.org>', 1086: 'Leonardo Lobato <leo@lobato.org>', 1087: 'Leonardo Lobato <leo@lobato.org>',
            1088: borna, 1089: playden, 1093: mihawk, 1094: mihawk, 1095: 'Leonardo Lobato <leo@lobato.org>',
            1096: 'sysophelper <sysophelper@gmail.com>', **{n: borna for n in (1097, 1098, 1099, 1100, 1103, 1104, *range(1112, 1117))},
            1101: playden, 1102: playden, 1105: playden, 1107: 'youss17x <a.fzc17@gmail.com>', 1108: mihawk, 1109: mihawk,
            **{n: 'GloriousEggroll <gloriouseggroll@gmail.com>' for n in (1117, 1118, 1119)}, 1120: mihawk, 1121: mihawk}
        for n in sorted(n for v in WINE21.values() for n in v):
            text = wine_patch(n)
            [self.assertNotIn(term, text.lower(), n) for term in leak_terms()]
            if n in wine_authors:
                self.assertIn('\nFrom: ' + wine_authors[n] + '\n', text, n)
            if n != 1096:                                                    # ours; every other one names its source
                self.assertRegex(text, r'(?m)^Ported (from|to PS5 PC Game Launcher)', n)
                self.assertNotIn('From: sysophelper', text, n)


# ---- title: fork 0060 (A17, upstream #698) ----------------------------------------------------------------------------
QUIESCE_FILES = ('wine/ps5/pw_videoout_quiesce.h', 'native/pw_display_quiesce.c', 'native/pw_display_quiesce.h',
                 'tests/test_pw_videoout_quiesce.c')


class Runtime21Quiesce(unittest.TestCase):
    def test_authorship_and_origin(self):
        text = fork_text(60)
        self.assertIn('Ported from mpereiraesaa/prospero-win 2ccffbbd040753c2efd2f513c3b9fc3f43530529', text)
        self.assertIn('(LGPL-2.1-or-later', text)
        self.assertIn('8ec2090a13bff09ec81e0914457930ea29883e97d781de73a3ea25dbebc0c760', text)
        self.assertIn('ported by hand by sysophelper <sysophelper@gmail.com>', text)
        for name in QUIESCE_FILES:
            self.assertIn('\n--- /dev/null\n', parts(text)[name])

    def test_libvulkan_exports_quiesce_without_wsi_locks(self):
        text = fork_text(60)
        self.assertIn('+    pw_gpu_busy_ns pw_videoout_overlay pw_videoout_quiesce \\', text)
        self.assertIn('+int pw_videoout_quiesce(unsigned timeout_ms, unsigned *waited_ms, int *pending_last)', text)
        self.assertIn('+extern int sceVideoOutIsFlipPending(int32_t handle);', text)
        driver = '\n'.join(added(parts(text)['wine/ps5/pw_vulkan_radv.c']))
        body = driver.split('int pw_videoout_quiesce(unsigned timeout_ms, unsigned *waited_ms, int *pending_last)', 1)[1]
        body = body.split('\n}', 1)[0]
        self.assertNotIn('cursor_lock', body); self.assertNotIn('wsi_', body)

    def test_every_way_out_drains_first(self):
        """native/wine64_main.c (a v0.2.0 file): the hunks of 0060 put display_quiesce before each LoadExec/launch."""
        main = parts(fork_text(60))['native/wine64_main.c']
        hunks = {h.split('@@', 2)[2].split('\n', 1)[0]: h for h in re.split(r'(?m)^(?=@@ )', main)[1:]}
        restart = next(h for k, h in hunks.items() if 'restart_title' in k)
        self.assertLess(restart.index('+    display_quiesce(reason);'), restart.index(' for (size_t i = 0; i < sizeof(eboots)'))
        home = next(h for h in hunks.values() if 'exit_to_home' in h)
        self.assertLess(home.index('+    display_quiesce("home");'), home.index('+    rc = sceSystemServiceLoadExec("exit", NULL);'))
        leave = next(h for k, h in hunks.items() if 'leave_game' in k)
        self.assertLess(leave.index(' session_end();'), leave.index('+    display_quiesce(reason);'))
        self.assertLess(leave.index('+    display_quiesce(reason);'), leave.index(' if (launch.return_title[0]) {'))
        start = next(h for h in hunks.values() if 'wine_dlsym_fn = ' in h)
        self.assertLess(start.index('pw_prx_lookup(start.descriptor, "dlsym")'), start.index(' atexit(on_exit_report);'))
        logs = [line for line in added(main) if 'PS5LOG_LOG(' in line]
        self.assertEqual([re.search(r'"(.*?)"', l).group(1) for l in logs],
                         ['PW_WINE64 display quiesce reason=%s status=unavailable',
                          'PW_WINE64 display quiesce reason=%s status=%d waited_ms=%u pending=%d'])
        self.assertIn('native/pw_display_quiesce.c', '\n'.join(added(parts(fork_text(60))['tools/build_native.sh'])))
        self.assertIn('test_pw_videoout_quiesce', '\n'.join(added(parts(fork_text(60))['Makefile'])))

    @unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
    def test_constants_are_upstreams(self):
        tree = series_tree()
        header = (tree / 'wine/ps5/pw_videoout_quiesce.h').read_text()
        for c in ('PW_VIDEOOUT_QUIESCE_POLL_US = 4000', 'PW_VIDEOOUT_QUIESCE_SETTLED_POLLS = 5', 'PW_VIDEOOUT_QUIESCE_TIMEOUT_MS = 500'):
            self.assertIn(c, header)
        self.assertIn('if (pending <= 0) settled++;', header)
        self.assertIn('PW_DISPLAY_QUIESCE_TIMEOUT_MS = 500', (tree / 'native/pw_display_quiesce.h').read_text())

    @unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
    def test_fork_quiesce_host_test(self):
        run_host(self, [*SAN_CC, '-I.', 'native/pw_display_quiesce.c', 'tests/test_pw_videoout_quiesce.c'], series_tree(),
                 'test_pw_videoout_quiesce: ok')

    @staticmethod
    def model(answers, timeout, step=0, handle=0):
        """An independent model of the loop: poll; <= 0 is quiet; stop after 5 quiet in a row or once the clock reached the
        deadline; sleep 4 ms between polls. The clock moves by the sleeps and by step on every reading."""
        if handle < 0:
            return 1, 0, 0, 0
        now = [0]

        def clock():
            now[0] += step
            return now[0]
        start = clock(); quiet = polls = 0; status = -1; pending = 0
        while True:
            pending = answers[min(polls, len(answers) - 1)]; polls += 1
            quiet = quiet + 1 if pending <= 0 else 0
            if quiet >= 5:
                status = 0; break
            if clock() >= start + timeout:
                break
            now[0] += 4
        return status, clock() - start, pending, polls

    @unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
    def test_python_model_of_the_loop(self):
        """The header's loop against the model on fixed and random VideoOut answers (so a changed constant shows twice)."""
        harness = r'''
#include "wine/ps5/pw_videoout_quiesce.h"
#include <stdio.h>
#include <stdlib.h>
typedef struct { int *a; unsigned n, polls; uint64_t now, step; } F;
static int pending(void *c, int32_t h) { F *f = c; unsigned i = f->polls < f->n ? f->polls : f->n - 1; (void)h; f->polls++; return f->a[i]; }
static uint64_t now(void *c) { F *f = c; f->now += f->step; return f->now; }
static void nap(void *c, unsigned us) { F *f = c; f->now += us / 1000u; }
int main(int argc, char **argv)
{
    static int a[256]; F f = { a, 0, 0, 0, 0 }; unsigned waited = 7; int last = 7, rc;
    int32_t handle = atoi(argv[1]); unsigned timeout = (unsigned)atoi(argv[2]); f.step = (uint64_t)atoi(argv[3]);
    for (int i = 4; i < argc && f.n < 256; i++) a[f.n++] = atoi(argv[i]);
    PwVideoOutQuiesceOps ops = { pending, now, nap, &f };
    rc = pw_videoout_quiesce_run(&ops, handle, timeout, &waited, &last);
    printf("%d %u %d %u\n", rc, waited, last, f.polls);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            shutil.copytree(series_tree() / 'wine', Path(tmp) / 'wine')
            (Path(tmp) / 'h.c').write_text(harness)
            subprocess.run([*SAN_CC, 'h.c', '-o', 'h'], cwd=tmp, check=True, capture_output=True, text=True)

            def c(answers, timeout, step=0, handle=0):
                out = subprocess.run([str(Path(tmp) / 'h'), str(handle), str(timeout), str(step), *map(str, answers)],
                                     capture_output=True, text=True, env=RUN_ENV, check=True).stdout
                return tuple(int(x) for x in out.split())
            # drained at once: 5 quiet polls 4 ms apart; never quiet: 126 polls to the 500 ms deadline; errors count as
            # quiet; a flip after quiet polls restarts the count; timeout 0: one poll; no output: 1 without polling
            fixed = [(([0], 500), (0, 16, 0, 5)), (([1], 500), (-1, 500, 1, 126)), (([0], 0), (-1, 0, 0, 1)),
                     (([1], 0), (-1, 0, 1, 1)), (([-5, 0, -1, 0, 0], 500), (0, 16, 0, 5)),
                     (([0, 0, 1, 0, 0, 0, 0, 0], 500), (0, 28, 0, 8)), (([1], 500, 0, -1), (1, 0, 0, 0))]
            for args, want in fixed:
                with self.subTest(args=args):
                    self.assertEqual(self.model(*args), want)
                    self.assertEqual(c(*args), want)
            rng = random.Random(21)
            for _ in range(150):
                answers = [rng.choice((-2, 0, 0, 0, 1, 1, 3)) for _ in range(rng.randint(1, 60))]
                args = (answers, rng.choice((0, 4, 17, 100, 500)), rng.choice((0, 0, 1, 3)))
                self.assertEqual(c(*args), self.model(*args), args)

    def test_host_tests_in_the_title_build(self):
        log = ROOT / '.toolchain/runtime/title-build/title/host_tests.log'
        sums = ROOT / '.toolchain/runtime/title-build/title/SHA256SUMS'
        if not log.is_file() or not sums.is_file() or lock()['fork']['eboot_sha256'] not in sums.read_text():
            self.skipTest('no title build of the locked eboot here')
        self.assertIn('test_pw_videoout_quiesce: ok', log.read_text())


# ---- net: fork 0061, Wine 1085-1088 (items 1, 14) ----------------------------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21Net(unittest.TestCase):
    def test_wine_patches(self):
        for n in (1085, 1086, 1087):
            text = wine_patch(n)
            self.assertIn('leolobato/prospero-win 244a115', text); self.assertIn('(LGPL-2.1-or-later)', text)
        text = wine_patch(1088)
        for s in ('bornaradusin/PC5 fb458e5', '0130-PC5-socket-buffer-sizes', '(Wine patch 1002, LGPL-2.1-or-later)'):
            self.assertIn(s, text)
        p = '\n'.join(added(wine_patch(1085)))
        self.assertEqual(wine_files(wine_patch(1085)), {'dlls/ntdll/unix/socket.c'})
        for s in ('#include "pw_ip_cmsg.h"', '#if defined(__PROSPERO__) && defined(IP_RECVTOS) && (!defined(IP_TOS) || IP_RECVTOS != IP_TOS)',
                  '#if defined(__PROSPERO__) && defined(IP_RECVTTL) && (!defined(IP_TTL) || IP_RECVTTL != IP_TTL)',
                  '                    case IP_RECVTOS:', '                    case IP_RECVTTL:', 'WS_IP_TOS', 'WS_IP_TTL'):
            self.assertIn(s, p)
        self.assertEqual(p.count('pw_ip_cmsg_byte( CMSG_DATA(cmsg_unix), cmsg_unix->cmsg_len, CMSG_LEN(0) )'), 2)
        text = wine_patch(1086); p = added(text)
        self.assertEqual(wine_files(text), {'server/sock.c'})
        self.assertLess(p.index('#ifdef __PROSPERO__'), p.index('        if (!sndbuf)'))
        self.assertIn('            sock->sndbuf = sndbuf;', p)
        self.assertEqual(removed(text), [])                                         # Apple's block unchanged
        text = wine_patch(1087); p = added(text)
        self.assertEqual(wine_files(text), {'dlls/iphlpapi/iphlpapi_main.c'})
        for s in ('static BOOL dns_servers_error_fails_call( DWORD err )', '    return err == ERROR_NOT_ENOUGH_MEMORY || err == ERROR_OUTOFMEMORY;',
                  '            size = sizeof(buf);', '            if (dns_servers_error_fails_call( err )) return err;'):
            self.assertIn(s, p)
        self.assertIn('            if (err) return err;', removed(text))
        self.assertFalse([l for l in p if l.startswith('#include')])            # the host Wine builds it without staged headers
        text = wine_patch(1088); p = '\n'.join(added(text))
        self.assertEqual(wine_files(text), {'server/sock.c', 'dlls/ntdll/unix/socket.c'})
        for s in ('#include "pw_sock_buffer.h"', 'static int sock_set_buffer_size( int fd, int option, unsigned int size )',
                  'pw_sock_buffer_set( sock_buffer_setsockopt, &target, size, &granted )',
                  '"wine-ps5: socket %s of %u bytes refused by the kernel, %u set\\n"',
                  '        if (!sock_set_buffer_size( unix_fd, SO_RCVBUF, set_rcvbuf ))', '        if (!sock_set_buffer_size( unix_fd, SO_SNDBUF, sndbuf ))'):
            self.assertIn(s, p)
        for f in ('server/sock.c', 'dlls/ntdll/unix/socket.c'):
            self.assertTrue([l for l in added(parts(text)[f]) if l.startswith('        case ENOBUFS:           return STATUS_INSUFFICIENT_RESOURCES;')], f)
        self.assertFalse([l for l in removed(text) if 'setsockopt( unix_fd, SOL_SOCKET, SO_' in l])   # kept on the #else side

    def test_headers_and_build_files(self):
        tree = series_tree()
        buf = (tree / 'wine/ps5/net/pw_sock_buffer.h').read_text()
        for s in ('PW_SOCK_BUFFER_FLOOR = 4096', 'PW_SOCK_BUFFER_NOTES = 8', 'err != ENOBUFS && err != EINVAL', 'static inline int pw_sock_buffer_set('):
            self.assertIn(s, buf)
        self.assertIn('cmsg_len <= header_len) return -1', (tree / 'wine/ps5/net/pw_ip_cmsg.h').read_text())
        self.assertFalse((tree / 'wine/ps5/net/pw_dns_servers.h').exists())
        script = fork_added('tools/build_wine_ps5.sh')
        for s in ('PE_MODULES="$PE_MODULES iphlpapi"', 'cp "$root/wine/ps5/net/pw_ip_cmsg.h" "$tree/dlls/ntdll/unix/pw_ip_cmsg.h"',
                  'cp "$root/wine/ps5/net/pw_sock_buffer.h" "$tree/server/pw_sock_buffer.h"', '"$root"/wine/ps5/net/*.h'):
            self.assertIn(s, script)
        self.assertNotIn('pw_dns_servers', fork_text(61))
        make = fork_added('Makefile')
        self.assertIn('$(eval $(call test_rule,test_pw_net,tests/test_pw_net.c,))', make)
        for t in ('bsd_control_messages', 'sndbuf_zero', 'adapters_without_dns', 'sock_buffer_halving'):
            self.assertIn(f'python3 tests/test_wine_{t}.py', make)

    def test_host_test(self):
        run_host(self, [*SAN_CC, 'tests/test_pw_net.c'], series_tree(), 'pw_net passed: TOS/TTL byte, socket buffers halved until taken')

    def test_wine_patch_harnesses(self):
        """The fork's Python harnesses compile 1085-1088's own hunks against a model of the server/ntdll code."""
        env = {**RUN_ENV, 'CC': 'cc', 'CFLAGS': '-O1 ' + ' '.join(SAN)}
        for name, want, times in (('bsd_control_messages', 'control messages passed', 1), ('sndbuf_zero', 'send buffer passed', 3),
                                  ('adapters_without_dns', 'adapters without DNS passed', 1), ('sock_buffer_halving', 'socket buffers passed', 2)):
            with self.subTest(name=name):
                out = subprocess.run([sys.executable, f'tests/test_wine_{name}.py'], cwd=series_tree(), capture_output=True,
                                     text=True, env=env, timeout=600)
                self.assertEqual(out.returncode, 0, (out.stdout + out.stderr)[-3000:])
                self.assertEqual(out.stdout.count(want), times, out.stdout)


# ---- mem: fork 0062, Wine 1089-1094 (items 7, 8, 18; chromium_memory) --------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21Memory(unittest.TestCase):
    NEEDLES = {
        1089: ('leolobato/prospero-win 1abcbab', '+#include "pw_wine_vm.h"', 'getenv( "PW_CHROMIUM_MEMORY" )', 'pw_wine_vm_env_on(',
               'static int on = -1;', 'wine-ps5: PW_CHROMIUM_MEMORY=1:', 'pw_wine_vm_host_page(', 'get_host_page_vprot( host_page )',
               'if (chromium_memory())',
               'else if (mprotect_range( page, page_size, VPROT_READ | VPROT_WRITE, VPROT_GUARD | VPROT_WRITEWATCH ))'),
        1090: ('leolobato/prospero-win 8e67a99c', 'static NTSTATUS commit_pages(',
               'if (!chromium_memory()) return set_protection( view, base, size, protect );',
               'pw_wine_vm_commit_limit( TRUE, status == STATUS_ACCESS_DENIED, error, ENOMEM )', 'status = STATUS_COMMITMENT_LIMIT;',
               'pw_wine_vm_inner_host_pages(',
               '+        else if (!(status = commit_pages( view, base, size, protect )) && (view->protect & SEC_RESERVE))',
               '-        else if (!(status = set_protection( view, base, size, protect )) && (view->protect & SEC_RESERVE))'),
        1091: ('leolobato/prospero-win 88caebe', 'static unsigned int ps5_reserve_quiet(', 'pw_wine_vm_half( size, granularity_mask )',
               'ps5_reserve_quiet( (char *)PW_WINE_VM_2G, (char *)PW_WINE_VM_LAA_TOP )',
               "wine-ps5: a 32-bit program's 4 GiB of address space: %zu of %u MiB above 2 GiB", 'static size_t ps5_reserved_mib(',
               'reserve_area( (void *)0xfff00000, (void *)0xffff0000 );'),
        1092: ('leolobato/prospero-win 5bd69cc', '+#if defined(__i386__) || defined(__PROSPERO__)', '-#ifdef __i386__',
               'if (pw_wine_vm_fake_reserved( is_wow64(), (UINT_PTR)base ))', 'Wanted: Weapons of Fate'),
        1093: ('MihawkOS ee6f530', '2430-ntdll-ps5-a-reservation-above-the-console-s-address-space-may-be-placed-elsewhere.patch',
               'getenv( "WINE_PS5_HIGH_RESERVE_ELSEWHERE" )', 'pw_wine_vm_high_elsewhere( ps5_high_reserve_forced(), type,',
               '!(type & MEM_REPLACE_PLACEHOLDER)', 'status = map_view( &view, NULL, size, type, vprot, 0, 0,', 'only the first is said'),
        1094: ('MihawkOS ee6f530', '2461-ntdll-ps5-the-gpu-driver-s-device-memory-is-no-windows-program-s-in-the-title.patch',
               'Adapted by sysophelper', 'static char *ps5_gpu_low, *ps5_gpu_high;', 'getenv( "PW_PS5_GPU_REGION" )',
               'free_ranges[1].base = ps5_gpu_high;', 'free_ranges_end = free_ranges + 2;',
               'if (ps5_gpu_overlaps( base, size )) return STATUS_CONFLICTING_ADDRESSES;', 'ps5_map_free_area(',
               'pw_wine_vm_gpu_extension(', 'pw_wine_vm_next_try( more, PS5_HIGH_RESERVE )', 'pw_wine_vm_top_fit(',
               'if (++holds > 16) return STATUS_NO_MEMORY;', "wine-ps5: the GPU driver's device memory %p-%p is no place for Windows memory")}

    def test_wine_patches(self):
        limit = 0
        for n, needles in self.NEEDLES.items():
            text = wine_patch(n)
            self.assertIn(f'Ported to PS5 PC Game Launcher as Wine patch {n} from', text)
            self.assertIn('LGPL-2.1-or-later', text)
            self.assertEqual(wine_files(text), {'dlls/ntdll/unix/virtual.c'}, n)
            for s in needles:
                self.assertIn(s, text, (n, s))
            limit += sum('STATUS_COMMITMENT_LIMIT' in l for l in added(text))
        self.assertEqual(limit, 1)                                    # only inside commit_pages' switched branch (item 7 default)

    def test_header_and_build_files(self):
        header = (series_tree() / 'wine/ps5/memory/pw_wine_vm.h').read_text()
        self.assertIn('SPDX-License-Identifier: LGPL-2.1-or-later', header)
        for s in ('PW_WINE_VM_GPU_BASE 0x4000000000ull', 'PW_WINE_VM_GPU_BYTES (256ull << 30)', 'PW_WINE_VM_LAA_TOP 0xfff00000ull'):
            self.assertIn(s, header)
        for f in ('env_on', 'env_default_on', 'env_force', 'overlap', 'overlaps', 'host_page', 'commit_limit', 'inner_host_pages', 'half',
                  'fake_reserved', 'high_elsewhere', 'around', 'gpu_extension', 'next_try', 'top_fit'):
            self.assertRegex(header, rf'pw_wine_vm_{f}\s*\(', f)
        self.assertFalse(re.search(r'#include\s*[<"](windef|winbase|windows|winternl|ntstatus)\.h', header))
        cp = 'cp "$root/wine/ps5/memory/pw_wine_vm.h" "$tree/dlls/ntdll/unix/pw_wine_vm.h"'
        self.assertIn(cp, fork_added('tools/build_wine_ps5.sh'))
        self.assertIn('"$root/wine/ps5/memory/pw_wine_vm.h"', fork_added('tools/build_wine_ps5.sh'))
        self.assertIn(cp, fork_added('tools/build_host_wine.sh'))
        self.assertIn('cat "$root/wine/ps5/memory/pw_wine_vm.h"', fork_added('tools/build_host_wine.sh'))
        make = fork_added('Makefile')
        self.assertIn('$(eval $(call test_rule,test_pw_wine_vm,tests/test_pw_wine_vm.c,))', make)
        self.assertEqual(make.count('python3 tests/test_wine_chromium_memory.py'), 2)
        dmem = '\n'.join(added(parts(fork_text(62))['wine/ps5/pw_wine_dmem_ps5.c']))
        for s in ('static void log_refusal(', 'wine-ps5: direct memory %s refused:', '8e67a99c', '#include <unistd.h>'):
            self.assertIn(s, dmem)

    def test_host_test(self):
        tree = series_tree()
        out = run_host(self, [*SAN_CC, 'tests/test_pw_wine_vm.c'], tree, 'pw_wine_vm: PASS')
        self.assertTrue(out.startswith('pw_wine_vm: PASS'))
        with tempfile.TemporaryDirectory() as tmp:                     # the fork Makefile's own flags
            subprocess.run(['cc', '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror', 'tests/test_pw_wine_vm.c', '-o', str(Path(tmp) / 't')],
                           cwd=tree, check=True, capture_output=True)

    def test_chromium_harness_without_a_host_wine(self):
        out = subprocess.run([sys.executable, 'tests/test_wine_chromium_memory.py'], cwd=series_tree(), capture_output=True, text=True,
                             env={**RUN_ENV, 'PROSPERO_HOST_WINE': str(series_tree() / 'no-wine')}, timeout=600)
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertIn('wine chromium memory skipped', out.stdout)


# ---- disk: fork 0063-0065, Wine 1095-1096 (item 6; /data reserve) -----------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21Disk(unittest.TestCase):
    def test_wine_patches(self):
        text = wine_patch(1095)
        self.assertIn("Ported to PS5 PC Game Launcher as Wine patch 1095 from Playden's runtime (leolobato/prospero-win d9c00be, commit 37576d0", text)
        self.assertEqual(wine_files(text), {'dlls/ntdll/unix/file.c'})
        for s in ('+static int statvfs_for_size( int fd, const struct stat *st, struct statvfs *stfs )',
                  '+    if (statvfs_for_size( fd, &st, &stfs ) < 0) return errno_to_status( errno );', 'open( "/data", O_RDONLY )'):
            self.assertIn(s, text)
        text = wine_patch(1096)
        for s in ('+#include "pw_disk_space.h"', 'pw_disk_is_title_root(', 'pw_disk_on_data(',
                  'pw_disk_apply_reserve( &figures, pw_disk_reserve_bytes( getenv( "PW_DATA_RESERVE_MB" ) ) );'):
            self.assertIn(s, text)
        self.assertEqual(wine_files(text), {'dlls/ntdll/unix/file.c'})

    def test_pc5_ports(self):
        text = fork_text(63)
        self.assertIn('Ported to PS5 PC Game Launcher from PC5 (bornaradusin/PC5 v2.3.13 fb458e5, patches/prospero-win/0120-', text)
        libc = parts(text)['wine/ps5/pw_wine_compat_libc.c']
        self.assertIn('int _fstatfs(int fd,struct statfs *buf);', added(libc)); self.assertIn('int fstatvfs(int fd,struct statvfs *buf)', '\n'.join(added(libc)))
        self.assertFalse([l for l in removed(libc) if 'int fstatfs(int fd,struct statfs *buf){(void)fd;(void)buf;return pw_compat_no_fstatfs();}' in l])
        text = fork_text(64)
        self.assertRegex(text, r'Ported[\s\S]{0,300}PC5[\s\S]{0,300}0132-')
        cwd = '\n'.join(added(parts(text)['wine/ps5/pw_wine_cwd.c']))
        self.assertIn("int slash = *p == '/';", cwd); self.assertIn('(!*p && !follow_last && !slash)', cwd)
        self.assertIn('pw_cwd_follow("/v/a/", 0, out, sizeof(out))', '\n'.join(added(parts(text)['tests/test_pw_wine_cwd.c'])))

    def test_reserve_header_matches_the_app(self):
        header = (series_tree() / 'wine/ps5/files/pw_disk_space.h').read_text()
        mb = int(re.search(r'#define PW_DISK_DEFAULT_RESERVE_MB (\d+)u', header).group(1))
        for f in ('pw_disk_from_statfs', 'pw_disk_reserve_bytes', 'pw_disk_apply_reserve', 'pw_disk_is_title_root', 'pw_disk_on_data'):
            self.assertIn(f, header)
        m = re.search(r'#define APP_PATHS_CONSOLE_RESERVE \((\d+)ull\*1024u\*1024u\*1024u\)', (ROOT / 'src/app_paths.h').read_text())
        self.assertEqual(mb << 20, int(m.group(1)) << 30)                        # 61440 MiB = 60 GiB, both sides
        libc = '\n'.join(added(parts(fork_text(65))['wine/ps5/pw_wine_compat_libc.c']))
        self.assertIn('#include "files/pw_disk_space.h"', libc); self.assertIn('pw_disk_from_statfs(', libc)
        script = fork_added('tools/build_wine_ps5.sh')
        self.assertIn('cp "$root/wine/ps5/files/pw_disk_space.h" "$tree/dlls/ntdll/unix/pw_disk_space.h"', script)
        self.assertIn('"$root/wine/ps5/files/pw_disk_space.h"', script)
        self.assertIn('test_rule,test_pw_disk_space,tests/test_pw_disk_space.c', fork_added('Makefile'))

    def test_host_test(self):
        run_host(self, [*SAN_CC, '-Wdeclaration-after-statement', 'tests/test_pw_disk_space.c'], series_tree(), 'test_pw_disk_space passed')


# ---- ntdll: fork 0066, Wine 1097-1100 (item 15) -----------------------------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21Ntdll(unittest.TestCase):
    def test_wine_patches(self):
        for n in (1097, 1098, 1099, 1100):
            text = wine_patch(n)
            self.assertIn(f'Ported to PS5 PC Game Launcher as Wine patch {n} from PC5 fb458e5', text)
            self.assertIn('(LGPL-2.1-or-later)', text)
        text = wine_patch(1097)
        self.assertEqual(wine_files(text), {'server/token.c'})
        self.assertIn('+#ifdef __PROSPERO__', text); self.assertIn('+    return &local_user_sid;', text); self.assertIn('Necesse', text)
        text = wine_patch(1098)
        self.assertEqual(wine_files(text), {'dlls/ntdll/unix/process.c', 'dlls/wow64/process.c'})
        for f in wine_files(text):
            self.assertIn('    case ProcessCommandLineInformation:', added(parts(text)[f]), f)
        for s in ('+#include "../pw_ntdll_query.h"', 'pw_cmdline_needed( sizeof(UNICODE_STRING), command.Length )',
                  'pw_cmdline_fits( size, sizeof(UNICODE_STRING), command.Length )', 'own = ps5_is_own_process( handle )',
                  'STATUS_INFO_LENGTH_MISMATCH', 'Mihawk OS (mihawk-99/PS5_MihawkOS) 6e3b82a',
                  '2427-ntdll-ps5-a-process-s-command-line-for-any-process.patch'):
            self.assertIn(s, text)
        text = wine_patch(1099)
        self.assertEqual(wine_files(text), {'dlls/ntdll/loader.c'})
        for s in ('+#include "pw_ntdll_query.h"', 'find_apiset_dll( libname, &host )', 'find_basename_module( pw_path_basename( host ) )',
                  'RtlFreeHeap( GetProcessHeap(), 0, host )', 'Company of Heroes 3'):
            self.assertIn(s, text)
        self.assertFalse([l for l in added(parts(text)['dlls/ntdll/loader.c']) if 'wcsrchr( host' in l])
        text = wine_patch(1100)
        self.assertEqual(wine_files(text), {'dlls/ntdll/unix/thread.c'})
        for s in ('+#include <time.h>', '+#include "../pw_ntdll_query.h"', 'CLOCK_THREAD_CPUTIME_ID', 'pw_timespec_to_100ns( now.tv_sec, now.tv_nsec )',
                  '#if defined(__PROSPERO__) && defined(__x86_64__)', '"rdtscp"', 'pw_cpu_has_rdtscp( max_ext, edx )',
                  'pw_cpu_number( aux, peb->NumberOfProcessors )', '780fc1a', '2457-ntdll-ps5-getcurrentprocessornumber'):
            self.assertIn(s, text)

    def test_header_build_and_host_test(self):
        header = (series_tree() / 'wine/ps5/ntdll/pw_ntdll_query.h').read_text()
        self.assertIn('LGPL-2.1-or-later', header); self.assertIn('& 0xfffu', header)
        for f in ('pw_cmdline_needed', 'pw_cmdline_fits', 'pw_path_basename', 'pw_cpu_has_rdtscp', 'pw_cpu_number', 'pw_timespec_to_100ns'):
            self.assertIn(f, header)
        script = fork_added('tools/build_wine_ps5.sh')
        self.assertIn('cp "$root/wine/ps5/ntdll/pw_ntdll_query.h" "$tree/dlls/ntdll/pw_ntdll_query.h"', script)
        self.assertIn('"$root/wine/ps5/ntdll/pw_ntdll_query.h"', script)
        self.assertIn("('ntdll', 'ntdll', 'pw_ntdll_query.h')", fork_added('tests/test_build_wine_ps5.py'))
        self.assertIn('test_rule,test_pw_ntdll_query,tests/test_pw_ntdll_query.c,', fork_added('Makefile'))
        run_host(self, [*SAN_CC, 'tests/test_pw_ntdll_query.c'], series_tree(), 'test_pw_ntdll_query: ok')


# ---- misc: fork 0067, Wine 1101-1104 (items 9, 16) ---------------------------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21Misc(unittest.TestCase):
    def test_wine_patches(self):
        text = wine_patch(1101)
        self.assertIn('Ported from leolobato/prospero-win 38f0998', text)
        self.assertEqual(wine_files(text), {'dlls/win32u/message.c'})
        for s in ('#include "pw_desktop_send.h"', 'pw_desktop_send_may_answer( info->dest_tid, GetCurrentThreadId(),',
                  'info->type == MSG_OTHER_PROCESS', 'cache_thread_desktop_windows();', 'is_desktop_window( info->hwnd )',
                  'return pw_desktop_send_answer( res_ptr );', 'WINE_PS5_USER_DRIVER'):
            self.assertIn(s, text)
        text = wine_patch(1102)
        self.assertIn('Ported from leolobato/prospero-win fc7f6ba', text); self.assertIn("PC5's Wine 1012", text)
        specs = [f for f in wine_files(text) if f.endswith('.spec')]
        self.assertEqual(sorted(specs), ['dlls/msvcp80/msvcp80.spec', 'dlls/msvcp90/msvcp90.spec'])
        for f in specs:
            self.assertIn('@ stdcall -arch=i386 -norelay ?narrow@?$ctype@D@std@@QBEPBDPBD0DPAD@Z() ctype_char_narrow_vtbl', added(parts(text)[f]))
            self.assertIn('@ thiscall -arch=i386 ?narrow@?$ctype@D@std@@QBEPBDPBD0DPAD@Z(ptr ptr ptr long ptr) ctype_char_narrow', removed(parts(text)[f]))
        for s in ('__ASM_STDCALL_FUNC(ctype_char_narrow_vtbl, 0,', '"movl (%ecx), %eax\\n\\t"', '"jmp *32(%eax)")',
                  '#if defined(__i386__) && _MSVCP_VER >= 80 && _MSVCP_VER <= 90', 'test_ctype_char_narrow_vtbl'):
            self.assertIn(s, text)
        self.assertIn('dlls/msvcp90/tests/misc.c', wine_files(text))
        text = wine_patch(1103)
        self.assertIn('Ported from bornaradusin/PC5 v2.3.13', text); self.assertIn('0951-', text); self.assertIn('0964-', text)
        self.assertEqual(wine_files(text), {'dlls/kernelbase/console.c'})
        for s in ('#include "pw_console_nowin.h"', 'pw_console_nowin( RtlGetCurrentPeb()->ProcessParameters->ConsoleHandle, CONSOLE_HANDLE_SHELL_NO_WINDOW )',
                  'no_window_std_handle', 'no_window_buffer_info', 'pw_console_nowin_fill_count', 'PW_CONSOLE_NOWIN_CURSOR_SIZE',
                  'info->bFullscreenSupported = FALSE;'):
            self.assertIn(s, text)
        text = wine_patch(1104)
        self.assertIn('Ported from bornaradusin/PC5 v2.3.13', text)
        self.assertEqual(wine_files(text), {'libs/vkd3d/libs/vkd3d-shader/hlsl_codegen.c'})
        for s in ('static struct hlsl_ir_node *lower_sat_vs2(', 'ctx->profile->major_version >= 3', 'HLSL_OP2_MAX', 'HLSL_OP2_MIN',
                  'replace_ir(ctx, lower_sat_vs2, body);'):
            self.assertIn(s, text)

    def test_build_files_and_host_tests(self):
        tree = series_tree()
        self.assertTrue((tree / 'wine/ps5/win32u/pw_desktop_send.h').is_file())
        self.assertTrue((tree / 'wine/ps5/console/pw_console_nowin.h').is_file())
        script = fork_added('tools/build_wine_ps5.sh')
        for s in ('"$tree/dlls/win32u/pw_desktop_send.h"', '"$tree/dlls/kernelbase/pw_console_nowin.h"', '"$root/wine/ps5/win32u/pw_desktop_send.h"',
                  '"$root/wine/ps5/console/pw_console_nowin.h"', 'msvcp80', 'msvcp90'):
            self.assertIn(s, script)
        make = fork_added('Makefile')
        self.assertIn('test_rule,test_pw_desktop_send,tests/test_pw_desktop_send.c,', make)
        self.assertIn('test_rule,test_pw_console_nowin,tests/test_pw_console_nowin.c,', make)
        run_host(self, [*SAN_CC, 'tests/test_pw_desktop_send.c'], tree, 'test_pw_desktop_send: ok')
        run_host(self, [*SAN_CC, 'tests/test_pw_console_nowin.c'], tree, 'test_pw_console_nowin: ok')


# ---- d3dx9: fork 0068, Wine 1105-1106 (item 10) -------------------------------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21D3dx9(unittest.TestCase):
    def test_wine_patches(self):
        text = wine_patch(1105)
        for s in ('Subject: [PATCH] d3dx9: Compile a function of the source in',
                  'Ported to PS5 PC Game Launcher as Wine patch 1105 from Playden (leolobato/prospero-win 88caebe', 'PC5 Wine 1011',
                  'LGPL-2.1-or-later', 'BIT.TRIP RUNNER'):
            self.assertIn(s, text)
        self.assertEqual(wine_files(text), {'dlls/d3dx9_36/effect.c', 'dlls/d3dx9_36/tests/effect.c'})
        p = added(text)
        for s in ('#include "pw_fx_function.h"', 'struct effect_compiler_function', '    return pw_fx_has_function(compiler->data, compiler->data_size, name);',
                  '    length = pw_fx_name_length(name);', '        hr = D3DPreprocess(data, data_size, NULL, defines, include, &preprocessed, &errors);',
                  '        if (!(compiler->data = malloc(pw_fx_copy_size(compiler->data_size))))',
                  '    return D3DXCompileShader(compiler->data, compiler->data_size, NULL, NULL,',
                  '        ID3DXEffectCompilerImpl_Release(&object->ID3DXEffectCompiler_iface);',
                  '        include_from_file.ID3DXInclude_iface.lpVtbl = &d3dx_include_from_file_vtbl;',
                  'static void test_effect_compiler_compile_shader(void)', '    test_effect_compiler_compile_shader();'):
            self.assertTrue(any(l.startswith(s) for l in p), s)
        self.assertIn('    FIXME("iface %p, name %s stub!\\n", iface, debugstr_a(name));', removed(text))
        self.assertIn('D3DXCreateEffectCompilerFromFileA(filename, NULL, NULL, 0, &compiler, &messages)', text)
        self.assertNotIn('isalnum(', text)
        text = wine_patch(1106)
        for s in ('Subject: [PATCH] d3dx9: Compile the effect in',
                  'Ported to PS5 PC Game Launcher as Wine patch 1106 from PC5 (bornaradusin/PC5 fb458e5, patches/prospero-win/0149',
                  'Mini Ninjas', '1035-1039', '0xfeff0901'):
            self.assertIn(s, text)
        p = added(text)
        for s in ('C_ASSERT(PW_FX_NOT_CLONEABLE == D3DXFX_NOT_CLONEABLE);', 'C_ASSERT(PW_FX_LARGEADDRESSAWARE == D3DXFX_LARGEADDRESSAWARE);',
                  'C_ASSERT(PW_FX_BACKWARDS_COMPATIBILITY == D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY);',
                  '    hr = D3DCompile(compiler->data, compiler->data_size, NULL, NULL, NULL, NULL, "fx_2_0",',
                  '            pw_fx_effect_compile_flags(flags, D3DX_SDK_VERSION), 0, &bytecode, &errors);',
                  '    *effect = (ID3DXBuffer *)bytecode;', 'static void test_effect_compiler_compile_effect(IDirect3DDevice9 *device)',
                  '    test_effect_compiler_compile_effect(device);'):
            self.assertIn(s, p)
        self.assertIn('    FIXME("iface %p, flags %#lx, effect %p, error_msgs %p stub!\\n", iface, flags, effect, error_msgs);', removed(text))

    def test_header_build_files_ship_and_host_test(self):
        header = (series_tree() / 'wine/ps5/d3dx9/pw_fx_function.h').read_text()
        for s in ('static inline int pw_fx_has_function(', 'static inline size_t pw_fx_name_length(', 'static inline unsigned int pw_fx_effect_compile_flags(',
                  'static inline size_t pw_fx_copy_size(', '#define PW_FX_NAME_MAX 256u', 'LGPL-2.1-or-later'):
            self.assertIn(s, header)
        script = fork_added('tools/build_wine_ps5.sh')
        self.assertIn('PE_MODULES="$PE_MODULES d3dx9_24 d3dx9_25 d3dx9_26 d3dx9_27 d3dx9_28 d3dx9_29 d3dx9_30 d3dx9_31 d3dx9_32 d3dx9_33"', script)
        self.assertIn('PE_MODULES="$PE_MODULES d3dx9_34 d3dx9_35 d3dx9_36 d3dx9_37 d3dx9_38 d3dx9_39 d3dx9_40 d3dx9_41 d3dx9_42 d3dx9_43"', script)
        self.assertIn('cp "$root/wine/ps5/d3dx9/pw_fx_function.h" "$tree/dlls/d3dx9_36/pw_fx_function.h"', script)
        self.assertIn('"$root/wine/ps5/d3dx9/pw_fx_function.h"', script)
        self.assertIn('test_pw_fx_function', fork_added('Makefile'))
        self.assertIn("('d3dx9', 'd3dx9_36', 'pw_fx_function.h')", fork_added('tests/test_build_wine_ps5.py'))
        ship = lock()['wine_ps5']['ship']
        self.assertEqual(sum(1 for p in ship if re.fullmatch(r'(x86_64|i386)-windows/d3dx9_(2[4-9]|3[0-9]|4[0-3])\.dll', p)), 40)
        run_host(self, [*SAN_CC, 'tests/test_pw_fx_function.c'], series_tree(), 'fx function passed:')


# ---- crypto: fork 0069, Wine 1107-1109 (items 11, 19) ------------------------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21Crypto(unittest.TestCase):
    def test_wine_patches(self):
        text = wine_patch(1107)
        self.assertIn('keep libgnutls loaded across PE', text)
        for s in ('Spec Ops: The Line', '121 ScePthread mutexes', 'release_builtin_module'):
            self.assertIn(s, text)
        self.assertRegex(text, r'(?m)^Ported from PC5 fb458e5 patches/prospero-win/0136-PC5-crypt32-and-secur32-keep-libgnutls-loaded-across\.patch.*\(LGPL-2\.1-or-later\)$')
        self.assertEqual(wine_files(text), {'dlls/crypt32/unixlib.c', 'dlls/secur32/schannel_gnutls.c'})
        crypt32, secur32 = added(parts(text)['dlls/crypt32/unixlib.c']), added(parts(text)['dlls/secur32/schannel_gnutls.c'])
        self.assertIn('    if (libgnutls_handle) return TRUE;', crypt32); self.assertIn('    if (libgnutls_handle) return STATUS_SUCCESS;', secur32)
        p = added(text)
        self.assertEqual(p.count('#ifndef __PROSPERO__'), 2); self.assertEqual(p.count('#else'), 2)
        for lines, cond in ((crypt32, '    if (libgnutls_handle && TRACE_ON( crypt ))'), (secur32, '    if (libgnutls_handle && TRACE_ON(secur32))')):
            i = lines.index(cond)
            self.assertIn('pgnutls_global_set_log_function', lines[i + 1]); self.assertIn('NULL', lines[i + 1])
        text = wine_patch(1108)
        self.assertIn('Ported from MihawkOS 8a9c117 wine/patches/2083-ntdll-ps5-a-thread-reads-back-the-debug-registers-it-set.patch (LGPL-2.1-or-later)', text)
        self.assertEqual(wine_files(text), {'dlls/ntdll/unix/signal_x86_64.c'})
        p = '\n'.join(added(text))
        for s in ('#include "pw_debug_regs.h"', 'pw_debug_regs_from_cache( self, &needed_flags, CONTEXT_DEBUG_REGISTERS )',
                  'pw_debug_regs_from_cache( self, &needed_flags, CONTEXT_I386_DEBUG_REGISTERS )',
                  'PW_DEBUG_REGS_FROM_CACHE( context, amd64_data, CONTEXT_DEBUG_REGISTERS )',
                  'PW_DEBUG_REGS_FROM_CACHE( context, amd64_data, CONTEXT_I386_DEBUG_REGISTERS )'):
            self.assertIn(s, p)
        self.assertEqual(added(text).count('#ifdef __PROSPERO__'), 3)
        text = wine_patch(1109)
        self.assertIn('Ported from MihawkOS 8a9c117 wine/patches/2101-dbghelp-a-live-process-without-a-unix-loader-address-is-still-live.patch (LGPL-2.1-or-later)', text)
        self.assertEqual(wine_files(text), {'dlls/dbghelp/dbghelp.c'})
        self.assertIn('    if (!base) return FALSE;', removed(text))
        self.assertIn('        pcs->loader = &empty_loader_ops;', added(text)); self.assertIn('        return TRUE;', added(text))

    def test_fork_files_and_ship(self):
        tree = series_tree()
        regs = (tree / 'wine/ps5/context/pw_debug_regs.h').read_text()
        self.assertIn('pw_debug_regs_from_cache', regs); self.assertIn('PW_DEBUG_REGS_FROM_CACHE', regs)
        self.assertIn('pw_tls_keep_loaded', (tree / 'wine/ps5/crypto/pw_tls_keep.h').read_text())
        script = fork_added('tools/build_wine_ps5.sh')
        self.assertIn('cp "$root/wine/ps5/context/pw_debug_regs.h" "$tree/dlls/ntdll/unix/pw_debug_regs.h"', script)
        self.assertIn('"$root/wine/ps5/context/pw_debug_regs.h"', script)
        self.assertIn('PE_MODULES="$PE_MODULES dbghelp"', script)
        self.assertIn("('context', 'ntdll/unix', 'pw_debug_regs.h')", fork_added('tests/test_build_wine_ps5.py'))
        dl = '\n'.join(added(parts(fork_text(69))['wine/ps5/pw_wine_dl.c']))
        self.assertIn('#include "crypto/pw_tls_keep.h"', dl); self.assertIn('if(pw_tls_keep_loaded(path))module->references++;', dl)
        ship = lock()['wine_ps5']['ship']
        for p in ('x86_64-windows/dbghelp.dll', 'i386-windows/dbghelp.dll', 'x86_64-unix/ntdll.prx'):
            self.assertIn(p, ship)
        self.assertNotIn('x86_64-unix/bcrypt.prx', ship)

    def test_bcrypt_has_no_gnutls_backend(self):
        """Item 19 / MihawkOS 2100 is moot while Wine's bcrypt has no GnuTLS backend (bcrypt_main.c only)."""
        out = subprocess.run(['git', '-C', str(ROOT / '.toolchain/runtime/src/wine'), 'show',
                              '490f6d5dcbb2a5047345b8af88d114bbcaad69a8:dlls/bcrypt/Makefile.in'], capture_output=True, text=True)
        if out.returncode:
            self.skipTest('no Wine 490f6d5 objects in .toolchain/runtime/src/wine')
        sources = re.search(r'SOURCES\s*=\s*\\\n((?:\t.*\n?)+)', out.stdout).group(1).split()
        self.assertEqual([s for s in sources if s != '\\'], ['bcrypt_main.c'])
        self.assertNotIn('gnutls.c', out.stdout)

    def test_host_tests(self):
        tree = series_tree()
        run_host(self, [*SAN_CC, 'tests/test_pw_debug_regs.c'], tree, '')
        name_rule = [l.strip() for l in (tree / 'tests/test_pw_tls_keep.c').read_text().splitlines()
                     if l.strip().startswith('assert(') and 'pw_tls_keep_loaded' in l]
        self.assertGreaterEqual(len(name_rule), 8)
        with tempfile.TemporaryDirectory() as tmp:     # the name rule of the C test (its loader half needs v0.2.0's pw_wine_dl.c)
            shutil.copytree(tree / 'wine', Path(tmp) / 'wine')
            (Path(tmp) / 'h.c').write_text('#include "wine/ps5/crypto/pw_tls_keep.h"\n#include <assert.h>\n#include <stdio.h>\n'
                                          'int main(void)\n{\n    ' + '\n    '.join(name_rule) + '\n    puts("tls name rule: ok");\n    return 0;\n}\n')
            run_host(self, [*SAN_CC, 'h.c'], tmp, 'tls name rule: ok')


# ---- media: fork 0070, Wine 1112-1119 (items 12, 13) -------------------------------------------------------------------
@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21Media(unittest.TestCase):
    SOURCES = {1112: ('bornaradusin', ('fb458e5', '0137-PC5-video-frames-are-converted-on-one-thread', 'LGPL-2.1-or-later')),
               1113: ('bornaradusin', ('fb458e5', '0133-PC5-an-MP4-s-streams-are-listed', 'Wine patch 1004')),
               1114: ('bornaradusin', ('fb458e5', '0138-PC5-a-media-sample-refuses-a-null-buffer')),
               1115: ('bornaradusin', ('fb458e5', '0140-PC5-a-video-without-an-average-frame-rate')),
               1116: ('bornaradusin', ('fb458e5', '0147-PC5-an-ASF-video-keeps-its-frame-rate')),
               1117: ('GloriousEggroll', ('MihawkOS ee6f5304', '2008-fix-video-playback-in-tokyo-necro.patch')),
               1118: ('GloriousEggroll', ('MihawkOS ee6f5304', '2009-fix-atelier-marie-remake-hang-after-intro-cutscene.patch')),
               1119: ('GloriousEggroll', ('MihawkOS ee6f5304', '2022-mf-call-sample-grabber-callback-outside-sink-lock.patch'))}

    def test_provenance(self):
        for n, (author, needles) in self.SOURCES.items():
            text = wine_patch(n)
            self.assertTrue(text.startswith('From 0000000000000000000000000000000000000000 Mon Sep 17 00:00:00 2001'), n)
            self.assertIn(f'Ported to PS5 PC Game Launcher as Wine patch {n}.', text)
            self.assertIn(f'\nFrom: {author} <', text)
            ported = '\n'.join(re.findall(r'(?m)^Ported from .*(?:\n(?!\n).*)*', text))
            for s in needles:
                self.assertIn(s, ported, (n, s))
        self.assertFalse(list((series_tree() / 'wine/patches').glob('*demuxer-s-destroy*')))   # MihawkOS 2087: Wine 11.17 has it

    def test_hunks(self):
        text = wine_patch(1112); p = added(text)
        self.assertEqual(wine_files(text), {'dlls/colorcnv/color_converter.c', 'dlls/msvproc/video_processor.c'})
        self.assertEqual(p.count('    av_opt_set_int(impl->context, "threads", 1, 0);'), 2)
        self.assertEqual(removed(text).count('    av_opt_set_int(impl->context, "threads", 0, 0);'), 2)
        text = wine_patch(1113); p = '\n'.join(added(text))
        self.assertIn('dlls/winegstreamer/media_source.c', wine_files(text))
        for s in ('#include "pw_media_rules.h"', '    UINT32 id_base;', 'static BOOL byte_stream_is_mp4(IMFByteStream *stream)', 'pw_media_is_mp4(header, size)',
                  'pw_media_stream_order(kinds, stream_count, mp4, order)',
                  '            else if (!pw_media_stream_index(id, source->id_base, source->stream_count, &index))',
                  '        if (FAILED(hr = stream_descriptor_create(i + object->id_base, &format, &descriptor)))',
                  'wg_parser_get_stream(object->wg_parser, order[i])'):
            self.assertIn(s, p)
        text = wine_patch(1114); p = added(text)
        self.assertEqual(wine_files(text), {'dlls/mfplat/sample.c'})
        self.assertEqual(p[p.index('    if (!buffer)') + 1], '        return E_POINTER;')
        text = wine_patch(1115); p = added(text)
        self.assertEqual(wine_files(text), {'dlls/winedmo/unix_demuxer.c'})
        for s in ('    AVRational sar = stream->sample_aspect_ratio, fps = stream->avg_frame_rate;', '    if (!fps.num || !fps.den) fps = stream->r_frame_rate;',
                  '    return media_type_from_codec_params( par, &sar, &fps, 0, &params->media_type );'):
            self.assertIn(s, p)
        self.assertNotIn('pw_media_rules.h', text)
        text = wine_patch(1116); p = '\n'.join(added(text))
        self.assertIn('dlls/winegstreamer/ffmpeg_parser.c', wine_files(text))
        self.assertIn('#include "pw_media_rules.h"', p)
        self.assertIn('    pw_media_frame_rate(av->avg_frame_rate.num, av->avg_frame_rate.den, av->r_frame_rate.num, av->r_frame_rate.den,', p)
        self.assertIn('!strcmp(parser->format->iformat->name, "asf"), &fps.num, &fps.den);', p)
        self.assertIn('        fps = (AVRational){0, 1};', removed(text))
        text = wine_patch(1117)
        self.assertEqual(wine_files(text), {'dlls/quartz/filtergraph.c'})
        self.assertIn('    if ((hr = IMediaControl_GetState(control, 100, &state)) != S_OK && hr != VFW_S_STATE_INTERMEDIATE)', added(text))
        text = wine_patch(1118); p = added(text)
        self.assertEqual(wine_files(text), {'dlls/mfreadwrite/reader.c'})
        self.assertEqual(p.count('        return hr == MF_E_SHUTDOWN ? S_OK : hr;'), 2)
        self.assertIn('    if (event_type != MESourceStopped && hr != MF_E_SHUTDOWN)', p)
        self.assertIn('    if (event_type != MEStreamStopped && hr != MF_E_SHUTDOWN)', p)
        text = wine_patch(1119); p = added(text)
        self.assertEqual(wine_files(text), {'dlls/mf/samplegrabber.c'})
        for s in ('    struct scheduled_item *item, *item2, *sample_item = NULL;',
                  '    if (FAILED(hr = sample_grabber_report_sample(grabber, sample_item->u.sample, &sample_delivered)))',
                  '    grabber->samples_queued--;', '    if (!grabber->is_shut_down && grabber->state != SINK_STATE_STOPPED)'):
            self.assertIn(s, p)

    def test_header_build_files_ship_and_host_test(self):
        header = (series_tree() / 'wine/ps5/media/pw_media_rules.h').read_text()
        self.assertTrue(header.startswith('/* SPDX-License-Identifier: LGPL-2.1-or-later */'))
        self.assertIn('PW_MEDIA_GUESS_FPS_MAX = 240', header); self.assertIn('PW_MEDIA_MP4_HEADER_BYTES = 8', header)
        for f in ('is_mp4', 'id_base', 'stream_order', 'stream_index', 'rate_valid', 'rate_plausible', 'frame_rate'):
            self.assertIn(f'pw_media_{f}(', header)
        self.assertNotIn('#include', header)
        script = fork_added('tools/build_wine_ps5.sh')
        self.assertIn('cp "$root/wine/ps5/media/pw_media_rules.h" "$tree/dlls/winegstreamer/pw_media_rules.h"', script)
        self.assertIn('"$root/wine/ps5/media/pw_media_rules.h"', script)
        self.assertIn('test_rule,test_pw_media_rules,tests/test_pw_media_rules.c', fork_added('Makefile'))
        ship = lock()['wine_ps5']['ship']
        for module in ('quartz', 'colorcnv', 'msvproc', 'mfplat', 'mfreadwrite', 'mf', 'winegstreamer'):
            for arch in ('i386', 'x86_64'):
                self.assertIn(f'{arch}-windows/{module}.dll', ship)
        for prx in ('winegstreamer.prx', 'winedmo.prx'):
            self.assertIn(f'x86_64-unix/{prx}', ship)
        run_host(self, [*SAN_CC, 'tests/test_pw_media_rules.c'], series_tree(), 'test_pw_media_rules: ok')


# ---- gpu: fork 0071, Wine 1120-1121, RADV 0011-0012 (items 4, 5) --------------------------------------------------------
GPU_NAME = 'AMD Radeon PlayStation 5 GPU'


class Runtime21Radv(unittest.TestCase):
    def radv(self, n):
        return next((PATCHES / 'radv').glob(f'{n:04d}-*.patch')).read_text()

    def test_wave32_pixel_shaders(self):
        text = self.radv(11)
        self.assertIn('\nFrom: Leonardo Lobato <leo@lobato.org>\n', text)
        for s in ('Ported to PS5 PC Game Launcher as RADV patch 0011 from leolobato/PS5_Mesa', '15f78ec35243', '(MIT, as Mesa)',
                  ' 1 file changed, 8 insertions(+)\n'):
            self.assertIn(s, text)
        self.assertEqual(set(parts(text)), {'src/amd/vulkan/radv_physical_device.c'})
        p = added(text)
        order = [p.index(s) for s in ('#ifdef RADV_PS5', '      if (!debug_get_bool_option("RADV_PS5_PS_WAVE64", false))',
                                      '         pdev->ps_wave_size = 32;', '#endif')]
        self.assertEqual(order, sorted(order))
        hunk = parts(text)['src/amd/vulkan/radv_physical_device.c']
        self.assertLess(hunk.index('if (instance->perftest_flags & RADV_PERFTEST_PS_WAVE_32)'), hunk.index('+#ifdef RADV_PS5'))
        self.assertEqual(removed(text), [])
        for s in ('cs_wave_size', 'ge_wave_size', 'rt_wave_size'):
            self.assertFalse([l for l in p if s in l], s)
        # the title passes RADV_ names to the game (0051, 0057), and the app's editor takes them
        self.assertTrue(any('"RADV_"' in l and 'families[]' in l for n in (51, 57) for l in added(fork_text(n))))
        self.assertIn('"RADV_"', (ROOT / 'src/prospero_env.h').read_text())

    def test_pci_id(self):
        text = self.radv(12)
        self.assertIn('\nFrom: bornaradusin <bornaradusin@users.noreply.github.com>\n', text)
        self.assertIn('Ported to PS5 PC Game Launcher as RADV patch 0012 from PC5', text)
        self.assertIn('patches/radv/0011-radv-ps5-The-GPU-has-a-PCI-ID-games-and-Wine-know.patch', text)
        self.assertEqual(set(parts(text)), {'src/amd/vulkan/winsys/ps5/radv_ps5_winsys.c'})
        self.assertIn('      .device_id = 0,', removed(text)); self.assertIn('      .device_id = 0x73df,', added(text))

    def test_lock(self):
        radv = lock()['wine_ps5']['radv']
        files = sorted(p.name for p in (PATCHES / 'radv').glob('*.patch'))
        self.assertEqual([int(f[:4]) for f in files][:12], list(range(1, 13)))       # .23 appends 0013-0015
        self.assertEqual([p['file'] for p in radv['patches']], [f'radv/{f}' for f in files])
        for entry in radv['patches']:
            self.assertEqual(sha256(PATCHES / entry['file']), entry['sha256'], entry['file'])
        self.assertEqual(radv['patches'][10]['sha256'], '0e69cde23fabecb3516d04892328bcbd9a19e707111c4e25476f5aec99e9e49a')
        self.assertEqual(radv['patches'][11]['sha256'], '6193e8e73792e115692c92bf9be19493348020ddca0073e1b93e9d3385dfe123')
        # current, or previous['0.2.0-ps5steam.22'] once a later release changed RADV (.22 was title-only: same RADV as .21)
        pin = {'patched_revision': 'a13d2e2370ac52af1822d39accbb04a1084d5f1f',
               'archive_sha256': 'd795bad8cd31ce4ebf0f7dbcdc9f137cd2a003b504eefb6ffc7862dae6d0949d'}
        current = {'patched_revision': radv['ps5_mesa']['patched_revision'], 'archive_sha256': radv['archive_sha256']}
        if len(files) == 12:
            self.assertEqual(current, pin)
        else:
            self.assertEqual(radv['previous']['0.2.0-ps5steam.22'], {**pin, 'patches': 12})
        self.assertEqual(radv['previous'][PREVIOUS], {'patched_revision': 'ddb399b44ddef2d61840f65cfd3fcaa818b474e0',
                                                     'archive_sha256': '6326cd45bcd2a10dc9e00ed2ba903938c5304ec11f961cbeb4e9cd2eb5a92340',
                                                     'patches': 10})
        log = ROOT / '.local/radv-title.log'
        if log.is_file() and 'a13d2e2370ac' in log.read_text(errors='replace'):
            self.assertIn('archive sha256: d795bad8cd31ce4ebf0f7dbcdc9f137cd2a003b504eefb6ffc7862dae6d0949d', log.read_text(errors='replace'))


@unittest.skipUnless(HAVE_CC_GIT, NO_CC_GIT)
class Runtime21GpuName(unittest.TestCase):
    def test_wine_1120(self):
        text = wine_patch(1120)
        self.assertIn('Ported to PS5 PC Game Launcher as Wine patch 1120 from PS5_MihawkOS', text)
        self.assertIn('2408-win32u-ps5-the-console-s-gpu-keeps-its-own-name.patch', text); self.assertIn('LGPL-2.1+', text)
        self.assertEqual(wine_files(text), {'dlls/win32u/sysparams.c'}); self.assertEqual(removed(text), [])
        self.assertEqual(len(added(parts(text)['dlls/win32u/sysparams.c'])), 8)
        p = '\n'.join(added(text))
        for s in ('#ifdef __PROSPERO__', f'if (pci_id->vendor == 0x1002 && pci_id->device == 0x73df) name = "{GPU_NAME}";', 'else', '#endif'):
            self.assertIn(s, p)
        after = parts(text)['dlls/win32u/sysparams.c'].split('+#endif\n', 1)[1].split('\n', 1)[0]
        self.assertIn('name = gpu_device_name( pci_id->vendor, pci_id->device, name );', after)
        self.assertNotIn('pw_gpu_identity', '\n'.join(added(text)))          # Mihawk OS's GPL-3.0+ header: only named in the message

    def test_wine_1121(self):
        text = wine_patch(1121)
        self.assertIn('Ported to PS5 PC Game Launcher as Wine patch 1121 from PS5_MihawkOS', text)
        self.assertIn('2409-amd-ags-ps5-the-console-s-gpu-figures-without-libdrm.patch', text)
        self.assertEqual(wine_files(text), {'dlls/amd_ags_x64/amd_ags_x64_main.c'}); self.assertEqual(removed(text), [])
        self.assertEqual(len(added(text)), 24)
        p = '\n'.join(added(text))
        for s in ('static BOOL is_ps5_gpu(const VkPhysicalDeviceProperties *properties)', 'properties->vendorID == 0x1002 && properties->deviceID == 0x73df',
                  'strstr(properties->deviceName, "PlayStation 5 GPU")', 'else if (is_ps5_gpu(vk_properties))',
                  'min(AsicFamily_RDNA2, amd_ags_info[context->version].max_asicFamily)'):
            self.assertIn(s, p)
        for field, value in (('numCUs', '36'), ('numWGPs', '18'), ('numROPs', '64'), ('coreClock', '2230'), ('memoryClock', '1750'),
                             ('memoryBandwidth', '448000'), ('teraFlops', '10.28f')):
            self.assertRegex(p, rf'{field}\b[^\n;]*{re.escape(value)}', field)
        self.assertNotIn('pw_gpu_identity', '\n'.join(added(text)))
        # one identity across RADV 0012, Wine 1120 and AGS 1121
        self.assertIn('PlayStation 5 GPU', GPU_NAME)
        self.assertIn('0x73df', next((PATCHES / 'radv').glob('0012-*.patch')).read_text())

    def test_identity_host_tests(self):
        """The fork's harness (0071): 1120's lines with and without __PROSPERO__ and 1121's is_ps5_gpu, from the patches."""
        out = subprocess.run([sys.executable, 'tests/test_wine_gpu_identity.py'], cwd=series_tree(), capture_output=True, text=True,
                             env={**RUN_ENV, 'CC': 'cc', 'CFLAGS': '-O1 ' + ' '.join(SAN)}, timeout=600)
        self.assertEqual(out.returncode, 0, (out.stdout + out.stderr)[-3000:])
        self.assertEqual(out.stdout.count('test_win32u_gpu_name passed'), 2)
        self.assertIn('test_ags_ps5_gpu passed', out.stdout)
        self.assertIn('wine gpu identity passed', out.stdout)
        self.assertIn('python3 tests/test_wine_gpu_identity.py', fork_added('Makefile'))


# ---- DXVK 0007, VKD3D-Proton 0002 (items 2, 3) --------------------------------------------------------------------------
def checkout_files(repo: Path, commit: str, paths, dest: Path) -> bool:
    """The given files of commit from a local checkout (git archive), or False when it is not here."""
    if not (repo / '.git').exists() or subprocess.run(['git', '-C', str(repo), 'cat-file', '-e', commit + '^{commit}'],
                                                       capture_output=True).returncode:
        return False
    present = subprocess.run(['git', '-C', str(repo), 'ls-tree', '-r', '--name-only', commit, '--', *paths], capture_output=True,
                             text=True, check=True).stdout.split()                  # files the patches create are not there yet
    data = subprocess.run(['git', '-C', str(repo), 'archive', commit, '--', *present], capture_output=True, check=True).stdout
    dest.mkdir(parents=True, exist_ok=True)
    subprocess.run(['tar', '-x', '-C', str(dest)], input=data, check=True)
    return True


class Runtime21Components(unittest.TestCase):
    DXVK7 = PATCHES / 'dxvk/0007-dxvk-A-fence-that-cannot-be-exported-gives-out-no-sh.patch'
    VKD3D2 = PATCHES / 'vkd3d-proton/0002-vkd3d-Shared-resources-without-VK_KHR_external_memory_win32.patch'

    def test_dxvk_0007(self):
        text = self.DXVK7.read_text()
        self.assertTrue(text.startswith('From 0000000000000000000000000000000000000000 Mon Sep 17 00:00:00 2001\nFrom: Leonardo Lobato <leo@lobato.org>\n'))
        self.assertRegex(text, r'Ported from leolobato/dxvk 7337645df57b4d0543459a52a146c922c1a53e7b .*src/dxvk/dxvk_fence\.cpp \(Zlib\)')
        self.assertEqual(set(parts(text)), {'src/dxvk/dxvk_fence.cpp'})
        p = added(text)
        guard = p.index('      if (!device->features().khrExternalSemaphoreWin32)')
        self.assertEqual(p[guard + 1], '        externalFeatures = 0;')
        hunk = parts(text)['src/dxvk/dxvk_fence.cpp']
        self.assertLess(hunk.index('+        externalFeatures = 0;'), hunk.index(' if (externalFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT)'))
        self.assertIn('        m_info.sharedType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_FLAG_BITS_MAX_ENUM;', p)
        self.assertIn('     || !m_vkd->vkGetSemaphoreWin32HandleKHR)', p)
        [self.assertNotIn(term, text.lower()) for term in leak_terms()]

    def test_vkd3d_0002(self):
        text = self.VKD3D2.read_text()
        self.assertEqual(sha256(self.VKD3D2), 'a89570a8c6caad4786668630fa3a0457ce54156575ac4439ba21e5012ba57932')
        self.assertIn('\nFrom: bornaradusin <bornaradusin@users.noreply.github.com>\n', text)
        self.assertIn('Ported from bornaradusin/PC5 fb458e5', text); self.assertIn('Ported from mihawk-99/PS5_MihawkOS ee6f5304', text)
        self.assertEqual(set(parts(text)), {f'libs/vkd3d/{f}.c' for f in ('command', 'd3dkmt', 'device', 'resource')})
        guards = [l for l in added(text) if re.search(r'vk_info\.KHR_external_(memory|semaphore)_win32', l)]
        self.assertEqual(len(guards), 8)
        for s in ("Can't open shared handle %p without Win32 external handles", "Can't share a fence without VK_KHR_external_semaphore_win32"):
            self.assertIn(s, text)

    def test_lock_pins(self):
        c = lock()['components']
        dxvk, vk = dxvk21(), c['vkd3d_proton']
        self.assertEqual(dxvk['build'], '2.6.2-prospero3-ps5steam.2'); self.assertEqual(dxvk['from'], 'dlls/dxvk-2.6.2-prospero3-ps5steam.2')
        self.assertEqual([p['file'] for p in dxvk['patches']], [f'dxvk/{p.name}' for p in sorted((PATCHES / 'dxvk').glob('*.patch'))[:7]])
        self.assertEqual(dxvk['patches'][-1]['sha256'], 'a379849363a96785c09b1eeeec6299370552e98c26bc0475664d3b37487c46ea')
        self.assertIn('7337645df57b4d0543459a52a146c922c1a53e7b', dxvk['patches'][-1]['origin'])
        self.assertEqual(vk['build'], '3.0.1-ps5steam.2'); self.assertEqual(vk['from'], 'dlls/vkd3d-proton-3.0.1-ps5steam.2')
        self.assertEqual([p['file'] for p in vk['patches']], [f'vkd3d-proton/{p.name}' for p in sorted((PATCHES / 'vkd3d-proton').glob('*.patch'))])
        self.assertNotEqual(vk['patches'][0]['origin'], vk['patches'][1]['origin'])                  # each its own origin
        for comp, folder in ((dxvk, 'dxvk'), (vk, 'vkd3d-proton')):
            for entry in comp['patches']:
                self.assertEqual(sha256(PATCHES / entry['file']), entry['sha256'], entry['file'])
            in_repo = {Path(f['path']).name for f in comp['files_in_repo'] if f['path'].startswith(f'third_party/prospero-win/patches/{folder}/')}
            self.assertEqual(in_repo, {Path(p['file']).name for p in comp['patches']})
        self.assertEqual(vk['dlls']['x64/d3d12core.dll'], '179f05e805566ec45c23906a6a139f3b58328ec4bbc7a0ebda86d6b0cb1d19fc')
        self.assertEqual(vk['dlls']['x64/d3d12.dll'], '0bd52e4333d0656ce5d2dea2dfa61b71875e7ffa9d3441c13dacc26a12e625f2')   # unchanged
        self.assertEqual(dxvk['dlls']['x64/d3d11.dll'], 'a73f41365c34efe20d41153f109618cbfee2fc701221dfd4e91f297d8458622e')
        import runtime04_pe
        self.assertEqual(runtime04_pe.DXVK_NAME, c['dxvk']['build']); self.assertEqual(runtime04_pe.VKD3D_NAME, '3.0.1-ps5steam.2')

    def test_built_dlls(self):
        """The staged builds (.local/runtime04/pe/dlls) are the pinned DLLs; d3d12core carries 0002's messages."""
        c = lock()['components']
        base = ROOT / '.local/runtime04/pe'
        found = False
        for comp in (dxvk21(), c['vkd3d_proton']):
            folder = base / comp['from']
            if not folder.is_dir():
                continue
            found = True
            for name, digest in comp['dlls'].items():
                self.assertEqual(sha256(folder / name), digest, name)
        if not found:
            self.skipTest('no staged DXVK/VKD3D-Proton builds here')
        core = base / c['vkd3d_proton']['from']
        if core.is_dir():
            for arch in ('x64', 'x86'):
                data = (core / arch / 'd3d12core.dll').read_bytes()
                self.assertIn(b"Can't open shared handle %p without Win32 external handles", data)
                self.assertIn(b"Can't share a fence without VK_KHR_external_semaphore_win32", data)

    @unittest.skipUnless(shutil.which('git') and shutil.which('tar'), 'no git or tar')
    def test_patches_apply_on_the_pinned_sources(self):
        """DXVK 0001-0007 on 4228f2e and VKD3D-Proton 0001-0002 on 3b10bd7 (git apply of the files they touch, from the local
        checkouts runtime04_pe.py builds from); 0007 also alone on the pin; the D3D11 side turns no handle into E_INVALIDARG."""
        c = lock()['components']
        build = ROOT / '.local/runtime04/pe/build'
        ran = 0
        for comp, repo, folder in ((dxvk21(), build / 'dxvk-src', 'dxvk'), (c['vkd3d_proton'], build / 'vkd3d-proton-src', 'vkd3d-proton')):
            patches = [PATCHES / p['file'] for p in comp['patches']]
            paths = sorted({f for p in patches for f in parts(p.read_text())})
            if folder == 'dxvk':
                paths.append('src/d3d11/d3d11_fence.cpp')
            with self.subTest(component=folder), tempfile.TemporaryDirectory() as tmp:
                if not checkout_files(repo, comp['commit'], paths, Path(tmp)):
                    continue
                ran += 1
                subprocess.run(['git', 'init', '-q'], cwd=tmp, check=True)
                if folder == 'dxvk':
                    subprocess.run(['git', 'apply', '--check', str(patches[-1])], cwd=tmp, check=True, capture_output=True)
                for patch in patches:
                    r = subprocess.run(['git', 'apply', str(patch)], cwd=tmp, capture_output=True, text=True)
                    self.assertEqual(r.returncode, 0, (patch.name, r.stderr))
                if folder == 'dxvk':
                    self.assertIn('!m_vkd->vkGetSemaphoreWin32HandleKHR', (Path(tmp) / 'src/dxvk/dxvk_fence.cpp').read_text())
                    body = (Path(tmp) / 'src/d3d11/d3d11_fence.cpp').read_text()
                    self.assertRegex(body, r'INVALID_HANDLE_VALUE\)?\s*\)?\s*\n?\s*return E_INVALIDARG')
        if not ran:
            self.skipTest('no DXVK/VKD3D-Proton checkouts at the pinned commits here')


# ---- app side of the contract: capabilities, env lines, the fork's LC_ALL rule -------------------------------------------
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


class Runtime21Profile(unittest.TestCase):
    """src/runtime_prospero.c: bits 27/28; LC_ALL only with game_locale and by the same rule as the fork's title (0072): what
    the app accepts, the title of 0001-0072 takes and the title of 0001-0071 refuses; the .21 env names pass both sides."""

    @classmethod
    def setUpClass(cls):
        rp.RuntimeProsperoTests.setUpClass.__func__(cls)
        cls.fork71_contract = Path(cls.tmp.name) / 'fork71-contract'
        rp.build_contract(cls.fork71_contract, rp.fork_parsers(Path(cls.tmp.name), last=71, name='fork-71'))

    def parse_with(self, tool, path):
        out = subprocess.run([str(tool), 'profile', str(path)], capture_output=True, env=rp.ENV, timeout=60)
        self.assertEqual(out.returncode, 0, out.stderr.decode(errors='replace'))
        return json.loads(out.stdout.decode('utf-8', 'replace'))['status']

    def test_capability_bits_of_every_fork_capability(self):
        # Separate flags are checked through the manifest in test_runtime_prospero.
        flags = rp.MANIFEST_FLAGS
        caps = [c for c in lock()['fork']['capabilities'] if c not in flags]
        bits = dict(zip(caps, self.h('capbits', *caps)['bits']))
        self.assertEqual((bits['chromium_memory'], bits['game_locale']), (1 << 27, 1 << 28))
        self.assertNotIn(0, bits.values())                              # the app knows every capability the runtime announces
        self.assertEqual(len(set(bits.values())), len(bits))

    def test_lc_all_rule_is_the_titles(self):
        # (a trailing blank is not tried: the title's line reader strips it, and the app never writes one)
        values = ['pl_PL.UTF-8', 'en_US.UTF-8', 'fil_PH.UTF-8', 'pl', 'pl_PL', 'de_DE.UTF-8', 'PL_pl.UTF-8', 'pl_PL.utf8', 'C', 'POSIX',
                  'pl_PL.UTF-8x', 'p', 'plpl_PL.UTF-8', 'pl_P', 'pl-PL.UTF-8', '', 'pl_PL.ISO-8859-2', 'en_us.UTF-8', 'pl_PL.UTF-8.UTF-8']
        codes = json.loads(subprocess.run([str(self.bin), 'envcheck', '0', *[f'LC_ALL={v}' for v in values]], capture_output=True,
                                          env=rp.ENV, check=True).stdout)
        rc, text, path = self.render(rp.CAP_RETURN | 1 << 28, env='LC_ALL=pl_PL.UTF-8')
        self.assertEqual(rc, 0)
        self.assertEqual(self.parse_with(self.fork_contract, path), rp.PW_OK)
        self.assertNotEqual(self.parse_with(self.fork71_contract, path), rp.PW_OK)        # the .20 title refuses LC_ALL
        accepted = 0
        for value, code in zip(values, codes):
            with self.subTest(value=value):
                path.write_bytes(text.replace(b'env = LC_ALL=pl_PL.UTF-8\n', f'env = LC_ALL={value}\n'.encode()))
                status = self.parse_with(self.fork_contract, path)
                self.assertEqual(status == rp.PW_OK, code == 0, (value, code, status))
                accepted += code == 0
                rc, _, _ = self.render(rp.CAP_RETURN | 1 << 28, env=f'LC_ALL={value}')
                self.assertEqual(rc == 0, code == 0, value)
        self.assertEqual(accepted, 6)
        rc, _, _ = self.render(rp.CAP_RETURN | 1 << 27, env='LC_ALL=pl_PL.UTF-8')
        self.assertEqual(rc, rp.E['ENV'])                                               # chromium_memory alone is no LC_ALL

    def test_env_names_of_the_runtime_21_patches(self):
        """The switches the .21 patches read, written as [debug] env lines: names of the PW_ and RADV_ families, which the
        app's editor, the generator and the title of every version take."""
        for line in ('PW_CHROMIUM_MEMORY=1', 'RADV_PS5_PS_WAVE64=1', 'PW_DATA_RESERVE_MB=0', 'PW_PS5_GPU_REGION=0'):
            with self.subTest(line=line):
                rc, text, path = self.render(rp.CAP_RETURN, env=line)
                self.assertEqual(rc, 0)
                self.assertIn(f'env = {line}\n'.encode(), text)
                self.contract_ok(path)
                self.assertEqual(self.parse_with(self.fork_contract, path), rp.PW_OK)
                self.assertEqual(self.parse_with(self.fork71_contract, path), rp.PW_OK)
        codes = json.loads(subprocess.run([str(self.bin), 'envcheck', '0', 'PW_CHROMIUM_MEMORY=1', 'RADV_PS5_PS_WAVE64=1'],
                                          capture_output=True, env=rp.ENV, check=True).stdout)
        self.assertEqual(codes, [0, 0])


_borrow(Runtime21Profile, rp.RuntimeProsperoTests)


class Runtime21Launch(unittest.TestCase):
    """game_launch with a .21 runtime announcing every capability: an NW.js game gets PW_CHROMIUM_MEMORY=1 and the app
    language's LC_ALL, and the fork's title (0001-0072) takes the profile; a .20 runtime gets neither line."""
    CAPS21 = ('return', 'exit', 'vkd3d', 'memory_guard', 'overlay', 'stall_text', 'url_open', 'chromium_memory', 'game_locale')

    def test_nwjs_game_on_runtime_21(self):
        self.runtime(caps=self.CAPS21, version=VERSION)
        self.install(stub='unity', dll=False, extra=('bin/nw.dll',))
        for ui, locale in (('pl', 'pl_PL.UTF-8'), ('en', 'en_US.UTF-8')):
            with self.subTest(ui=ui):
                r = self.run_launch(ui_lang=ui)
                self.assertEqual(r['prepare']['rc'], 0, r)
                env = [l[6:] for l in self.profile_text().splitlines() if l.startswith('env = ')]
                self.assertIn('PW_CHROMIUM_MEMORY=1', env)
                self.assertEqual([l for l in env if l.startswith('LC_ALL=')], [f'LC_ALL={locale}'])
                self.assertIn('graphics = dxvk\n', self.profile_text())
                self.assertEqual(self.contract('profile', self.work / 'prospero/profiles/steam-220.profile',
                                               self.work / 'prospero/input', fork=True)['status'], gl.PW_OK)

    def test_runtime_20_gets_neither(self):
        self.runtime(caps=self.CAPS21[:-2], version=PREVIOUS)
        self.install(stub='unity', dll=False, extra=('bin/nw.dll',))
        r = self.run_launch(ui_lang='pl')
        self.assertEqual(r['prepare']['rc'], 0, r)
        text = self.profile_text()
        self.assertNotIn('PW_CHROMIUM_MEMORY', text); self.assertNotIn('LC_ALL', text)


_borrow(Runtime21Launch, gl.GameLaunchTests)


# ---- the release package (Package part): template-overlay, package, upload folder ----------------------------------------
OUT = ROOT / '.toolchain/runtime'
TEMPLATE_20 = '8e6f76dcd2fe4e813ce36a6023c59ea2dc12180fdbb87150d1726188ff1bf6ec'
TITLE = 'homebrew/PPSA99995/'
TEMPLATE_CHANGED = {f'drive_c/windows/{arch}/{dll}' for arch in ('system32', 'syswow64')
                    for dll in ('d3d9.dll', 'd3d11.dll', 'dxgi.dll', 'd3d12core.dll', 'winegstreamer.dll')}


def contents(path: Path, strip: str = '') -> dict:
    out = {}
    with zipfile.ZipFile(path) as archive:
        for info in archive.infolist():
            if not info.is_dir():
                name = info.filename[len(strip):] if strip and info.filename.startswith(strip) else info.filename
                out[name] = hashlib.sha256(archive.read(info)).hexdigest()
    return out


def is_current() -> bool:
    return lock()['fork']['runtime_version'] == VERSION


class Runtime21PackageLock(unittest.TestCase):
    def test_version_and_rollback(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        self.assertEqual(fork['previous'][PREVIOUS]['eboot_sha256'][:8], 'b1dfcea0')
        self.assertIn(PREVIOUS, lock()['wine_ps5']['previous_modules_sha256'])

    def test_capabilities_and_app_bits(self):
        import runtime_manifest as rm
        caps = lock()['fork']['capabilities']
        for name in ('chromium_memory', 'game_locale'):
            self.assertIn(name, caps)
            self.assertIn(name, rm.CAPABILITIES)
        header = (ROOT / 'src/runtime_prospero.h').read_text()
        self.assertRegex(header, r'RUNTIME_CAP_CHROMIUM_MEMORY=1u<<27\b')
        self.assertRegex(header, r'RUNTIME_CAP_GAME_LOCALE=1u<<28\b')

    def test_fork_patches_0060_0072_pinned(self):
        listed = {p['file'] if isinstance(p, dict) else p: p for p in lock()['fork']['patches']}
        for n in range(60, 73):
            files = list(PATCHES.glob(f'{n:04d}-*.patch'))
            self.assertEqual(len(files), 1, n)
            entry = listed.get(files[0].name)
            self.assertIsNotNone(entry, files[0].name)
            if isinstance(entry, dict) and entry.get('sha256'):
                self.assertEqual(entry['sha256'], sha256(files[0]), files[0].name)

    def test_template_pin(self):
        spec = lock()['build']['template']
        own = spec['zip_sha256'] if is_current() else spec['previous_zip_sha256'][VERSION]   # .21's template, current or rollback
        self.assertEqual(own, '2d89352ce30f117321e9394a31aee32a2fe0a1a3b2e4662f028db8c3a62154ef')
        self.assertNotEqual(own, TEMPLATE_20)
        self.assertEqual(spec['previous_zip_sha256'][PREVIOUS], TEMPLATE_20)
        self.assertEqual(spec[f'files_{VERSION}'], 1932)
        self.assertIn('two template-overlay runs gave the same zip', spec[f'derivation_{VERSION}'])

    def test_components(self):
        comps = lock()['components']
        self.assertEqual(dxvk21()['build'], '2.6.2-prospero3-ps5steam.2')
        self.assertEqual(len(dxvk21()['patches']), 7)
        self.assertEqual([Path(p['file']).name[:4] for p in comps['vkd3d_proton']['patches']], ['0001', '0002'])


@unittest.skipUnless((OUT / f'template-build/ps5steam-template-{VERSION}.zip').is_file()
                     and (OUT / f'template-build/ps5steam-template-{PREVIOUS}.zip').is_file(), 'templates not built')
class Runtime21Template(unittest.TestCase):
    def test_only_component_dlls_change(self):
        new = OUT / f'template-build/ps5steam-template-{VERSION}.zip'
        if is_current():
            self.assertEqual(sha256(new), lock()['build']['template']['zip_sha256'])
        a = contents(OUT / f'template-build/ps5steam-template-{PREVIOUS}.zip', f'ps5steam/runtime/template/{PREVIOUS}/')
        b = contents(new, f'ps5steam/runtime/template/{VERSION}/')
        self.assertEqual(set(a), set(b))
        self.assertEqual({k for k in b if a[k] != b[k]}, TEMPLATE_CHANGED | {'template.json'})
        flat = json.dumps(dxvk21()['dlls'])
        for name in ('d3d9.dll', 'd3d11.dll', 'dxgi.dll'):
            self.assertIn(b[f'drive_c/windows/system32/{name}'], flat, name)


PACKAGE = OUT / f'package/{VERSION}'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.21 not built')
class Runtime21Package(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.meta = json.loads((PACKAGE / 'package.json').read_text())
        cls.zip = PACKAGE / cls.meta['zip']
        cls.files = contents(cls.zip)
        cls.lock = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text()) \
            if (PACKAGE / f'UPSTREAM-{VERSION}.json').is_file() else lock()

    def test_package_matches_lock(self):
        self.assertEqual(sha256(self.zip), self.meta['zip_sha256'])
        self.assertEqual(self.meta['version'], VERSION)
        self.assertEqual(self.meta['template_version'], VERSION)
        self.assertEqual(self.meta['capabilities'], self.lock['fork']['capabilities'])
        self.assertEqual(self.files[TITLE + 'eboot.bin'], self.lock['fork']['eboot_sha256'])
        manifest = json.loads(zipfile.ZipFile(self.zip).read(TITLE + 'ps5steam-runtime.json'))
        self.assertEqual(manifest['version'], VERSION)
        self.assertIn('chromium_memory', manifest['capabilities'])
        self.assertIn('game_locale', manifest['capabilities'])

    def test_wine_modules_as_locked(self):
        w = self.lock['wine_ps5']
        for rel in w['ship']:
            name = TITLE + 'win/wine/lib/wine/' + rel
            self.assertEqual(self.files.get(name), w['modules_sha256'][rel], rel)
        for rel in ('d3dx9_24.dll', 'd3dx9_43.dll', 'iphlpapi.dll', 'dbghelp.dll', 'msvcp90.dll', 'mfplat.dll', 'quartz.dll'):
            for arch in ('i386-windows', 'x86_64-windows'):
                self.assertIn(f'{arch}/{rel}', w['ship'])

    def test_sources_shipped(self):
        src = TITLE + 'ps5steam-source/'
        for n in range(60, 73):
            self.assertTrue(any(k.startswith(f'{src}{n:04d}-') for k in self.files), n)
        self.assertTrue(any(k.startswith(src + 'dxvk/0007-') for k in self.files))
        self.assertTrue(any(k.startswith(src + 'vkd3d-proton/0002-') for k in self.files))
        text = zipfile.ZipFile(self.zip).read(src + 'SOURCE.txt').decode()
        self.assertIn('vkd3d-proton/0001-0002:', text)
        self.assertIn('dxvk/0001-0007:', text)

    def test_nothing_of_20_dropped(self):
        old = OUT / f'package/{PREVIOUS}/ps5steam-runtime-{PREVIOUS}.zip'
        if not old.is_file():
            self.skipTest('package 0.2.0-ps5steam.20 not built')
        with zipfile.ZipFile(old) as archive:
            names = {i.filename for i in archive.infolist() if not i.is_dir()}
        self.assertEqual(names - set(self.files), set())

    def test_upload_folder(self):
        plan_file = ROOT / 'dist/console-upload-runtime21/upload.json'
        if not plan_file.is_file():
            self.skipTest('no dist/console-upload-runtime21')
        plan = json.loads(plan_file.read_text())
        self.assertEqual((plan['version'], plan['since']), (VERSION, PREVIOUS))
        self.assertEqual(plan['package_zip_sha256'], self.meta['zip_sha256'])
        self.assertEqual(plan['remove'], [])
        self.assertEqual(plan['rename'][0]['to'], f'/data/ps5pcgamelauncher-runtime/runtime/template/{VERSION}')
        names = [f['remote'].rsplit('/', 1)[1] for f in plan['upload']]
        self.assertEqual(names[-2:], ['ps5steam-runtime.json', 'template.json'])
        for f in plan['upload']:
            local = plan_file.parent / f['remote'].lstrip('/')
            self.assertEqual(local.stat().st_size, f['size'], f['remote'])
        self.assertTrue(all(f['exec'] == bool(re.search(r'(eboot\.bin|\.prx)$', f['remote'])) for f in plan['upload']))


# ---------------------------------------------------------------------------------------------------------------------
# Docs (Release stage): contract, trials and the morning page in both languages carry the release's pins
class Runtime21Docs(unittest.TestCase):
    def test_contract_trials_and_morning_in_both_languages(self):
        lock = json.loads(LOCK.read_text())
        for lang in ('', 'en/'):
            doc = (ROOT / f'docs/{lang}RUNTIME_21.md').read_text()
            for word in ('chromium_memory', 'game_locale', 'PW_CHROMIUM_MEMORY', 'RADV_PS5_PS_WAVE64', 'PW_DATA_RESERVE_MB',
                         'PW_PS5_GPU_REGION', 'LC_ALL', '73DF', 'UPSTREAM-0.2.0-ps5steam.20.json',
                         'cad701e727ca11c4c26cd5909c5d0b510218f8069f50d92885b2a93ca92dc934',
                         lock['build']['template']['previous_zip_sha256'].get(VERSION, lock['build']['template']['zip_sha256'])):
                self.assertIn(word, doc, (lang, word))
            if not (ROOT / f'docs/{lang}RUNTIME_21_VERIFICATION.md').exists(): continue  # acceptance docs are local-only (docs/RELEASE.md)
            ver = (ROOT / f'docs/{lang}RUNTIME_21_VERIFICATION.md').read_text()
            for trial in ('R1', 'R12', 'P1', 'P19', 'Q1', 'Q5', 'W1', 'W2'):
                self.assertIn(f'| {trial} |', ver, (lang, trial))
            morning = (ROOT / f'docs/{lang}MORNING_2026-11-16_PEERS.md').read_text()
            for word in ('1.1.8', 'dist/known-good/79499882a1b8/', 'dist/console-upload-runtime21', '/usr/bin/python3 scripts/native_app.py update',
                         'UPSTREAM-0.2.0-ps5steam.20.json', 'RUNTIME_21_VERIFICATION.md'):
                self.assertIn(word, morning, (lang, word))
        # .21 came with app 1.1.8 (chromium_memory, game_locale); a later app keeps reading them.
        self.assertGreaterEqual(tuple(int(x) for x in (ROOT / 'VERSION').read_text().strip().split('.')), (1, 1, 8))


if __name__ == '__main__':
    unittest.main()
