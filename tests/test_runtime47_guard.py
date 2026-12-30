# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline replay of 0184, including the actual title tick and the pre-change BeamNG policy."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.beamng_patches import replay_beamng
from tests.test_runtime47 import LOCK, OFFLINE, PATCHES, ROOT, TITLE, ctest, fork_patches, function, replay


class Guard(unittest.TestCase):
    def tree(self, version):
        # These files were all introduced in exported patches.
        work = Path(self.enterContext(tempfile.TemporaryDirectory()))
        subprocess.run(['git', 'init', '-q'], cwd=work, env=OFFLINE, check=True)
        replay_beamng(work, 'src/pw_memory_guard.c', 'src/pw_memory_guard.h', 'native/pw_guard_direct.h',
                      'wine/ps5/pw_direct_ranges.h', 'tests/test_pw_memory_guard.c', last=version)
        return work

    def test_without_source_cache(self):
        work = self.tree('0184')
        ctest(f'#include "{work}/src/pw_memory_guard.c"\n#include "{work}/tests/test_pw_memory_guard.c"\n')

    def test_ranges_against_46(self):
        # Compile the published decision and its level checks alongside 0184.
        # Both can use the extended PwGuard struct, each with its own state.
        old = (self.tree('0180') / 'src/pw_memory_guard.c').read_text()
        decision = old[old.index('static int level_used('):]
        decision = decision.replace('level_', 'old_level_').replace('pw_guard_sample(', 'pw_guard_sample46(')
        work = self.tree('0184')
        ctest(f'#include "{work}/src/pw_memory_guard.c"\n#include "{work}/native/pw_guard_direct.h"\n' +
              decision + (ROOT / 'tests/runtime47_ranges.c').read_text())


class Title(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name).resolve()
        replay(cls.work, ROOT / '.local/fork', LOCK['revision'], [], fork_patches(183))
        for version in (183, 184):
            if version == 184:
                subprocess.run(['git', 'apply', '--whitespace=error', next(PATCHES.glob('0184-*'))], cwd=cls.work,
                               env=dict(OFFLINE, GIT_CEILING_DIRECTORIES=str(cls.work.parent)), check=True)
            title = (cls.work / TITLE).read_text()
            guard = title[title.index('static PwGuard guard;'):title.index('/* The game ended for reason:')]
            (cls.work / 'tick.inc').write_text(guard + function(title, 'static int set_env('))
            if version == 184:
                close = title[title.index('        const uint64_t close_wait_ms ='):title.index(
                    '            PS5LOG_LOG("PW_WINE64 close timeout:')]
                (cls.work / 'timeout.inc').write_text(close + 'return 1; } return 0;\n')
                cls.title = title
            subprocess.run(['clang', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I.', '-Isrc', '-Inative',
                            f'-DVERSION={version}', ROOT / 'tests/runtime47_guard.c', 'src/pw_memory_guard.c',
                            '-o', str(version)], cwd=cls.work, check=True)

    def simulate(self, version, scenario):
        return subprocess.check_output([self.work / str(version), scenario], cwd=self.work, text=True,
                                       timeout=15, env=OFFLINE)

    def test_unchanged(self):
        for scenario in ('beam', 'beam-off', 'tavern-off', 'deathloop-off', 'old', 'no-bit', 'missing', 'off', 'unknown', 'failed',
                         'moved', 'truncated', 'slow'):
            with self.subTest(scenario=scenario):
                self.assertEqual(self.simulate(183, scenario), self.simulate(184, scenario))

    def test_titles(self):
        for scenario in ('tavern', 'deathloop', 'remedy', 'helpers', 'logging', 'profiles'):
            with self.subTest(scenario=scenario):
                self.simulate(184, scenario)

    def test_loads_and_exhaustion(self):
        for scenario in ('fast-300', 'fast-200', 'fast-140', 'fast-100', 'slow-100', 'critical', 'low', 'contiguous'):
            with self.subTest(scenario=scenario):
                self.simulate(184, scenario)

    def test_title_sources(self):
        self.assertIn('if (status == PW_OK && !cef_budget)\n            guard_wine =', self.title)
        self.assertIn('pw_prx_lookup(start.descriptor, "__wine_ps5_try_memory_stats")', self.title)
        self.assertLess(self.title.index('status = pw_wine_start_environment('), self.title.index('guard_start(game);'))
        tick = function(self.title, 'static void guard_tick(')
        for word in ('malloc(', 'calloc(', 'pw_prx_lookup(', 'dlsym(', 'pthread_mutex_lock('):
            self.assertNotIn(word, tick)
        sdk = list((ROOT / '.toolchain').glob('payload-sdk-*/ps5-payload-sdk/target/include'))
        if not sdk:
            self.skipTest('needs local payload SDK headers')
        for mode in ('0', '1'):
            subprocess.run(['clang', '-fsyntax-only', '-target', 'x86_64-unknown-freebsd11', '-isystem', sdk[0],
                            '-D__PROSPERO__', '-DPW_IN_TITLE=' + mode, '-Iinclude', '-Isrc', '-Inative', '-Inative/ps5log',
                            '-std=c11', '-Wall', '-Wextra', '-Werror', TITLE, 'src/pw_memory_guard.c'],
                           cwd=self.work, check=True)
