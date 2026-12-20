# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the Wine functions from the exported patches on a host."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / 'third_party/prospero-win/patches'


class BeamNGSSD(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        for number in ('0135', '0141'):
            patch, = PATCHES.glob(number + '-*.patch')
            subprocess.run(['git', 'apply', '--whitespace=nowarn', '--include=wine/patches/*', str(patch)],
                           cwd=self.work, check=True)

    def patch(self, number):
        patch, = (self.work / 'wine/patches').glob(number + '-*.patch')
        return patch

    def run_c(self, src):
        exe = self.work / 'check'
        subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread', '-DSSD_TEST',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', str(self.work),
                        str(ROOT / 'tests/fixtures' / src), '-o', str(exe)], check=True)
        return subprocess.check_output([exe], cwd=self.work, text=True, timeout=30)

    def test_graphics_presentation(self):
        diff = self.patch('1297').read_text()
        body = '\n'.join(line[1:] for line in diff.splitlines() if line.startswith((' ', '+')))
        start = body.index('#ifdef WINE_PS5_USER_DRIVER')
        end = body.index('static VkResult win32u_vkCreateInstance', start)
        win = body.index('static VkBool32 win32u_vkGetPhysicalDeviceWin32PresentationSupportKHR')
        header = body[start:end] + body[win:body.index('\n}', win)+2]
        (self.work / 'present.h').write_text(header + '\n')
        self.assertIn('ps5_filter_presentation( &instance->obj );', body)
        self.assertIn('BeamNG present: ok', self.run_c('runtime_build/beamng_present.c'))

    def test_internal_watch(self):
        # Reconstruct the contexts carried by 1294, then apply the actual follow-up.
        lines = []
        for hunk in self.patch('1294').read_text().split('\n@@ -')[1:]:
            first = int(re.search(r'\+(\d+),', hunk)[1])
            lines.extend([''] * (first - 1 - len(lines)))
            lines.extend(line[1:] for line in hunk.splitlines()[1:] if line.startswith((' ', '+')))
        source = self.work / 'server/change.c'
        source.parent.mkdir()
        source.write_text('\n'.join(lines) + '\n')
        subprocess.run(['git', 'apply', str(self.patch('1296'))], cwd=self.work, check=True)
        body = source.read_text()
        header = (body[body.index('struct poll_slice\n'):body.index('struct poll_watch\n')] +
                  body[body.index('#define PS5_SLICE_ENTRIES'):body.index('static long long poll_budget_us(')])
        (self.work / 'watch-slice.h').write_text(header)
        tree = self.work / 'tree'
        (tree / 'nested').mkdir(parents=True)
        (tree / 'top').touch()
        for i in range(513):
            (tree / 'nested' / f'n{i:04d}').touch()
        self.assertIn('watch slices OK', self.run_c('beamng_watch/slices.c'))
