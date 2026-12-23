# SPDX-License-Identifier: GPL-3.0-or-later
"""Fork 0148 and 0158: the exported query walker, the RADV allocation wrappers and the guard's measure."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.beamng_patches import replay_beamng


class BeamNGDirect(unittest.TestCase):
    def test_driver_and_guard(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            subprocess.run(['git', 'init', '-q'], cwd=work, check=True)
            replay_beamng(work, 'src/pw_memory_guard.c', 'src/pw_memory_guard.h', 'wine/ps5/pw_direct_meter.h',
                          'wine/ps5/pw_direct_ranges.h', 'wine/ps5/pw_radv_direct.c',
                          'tests/test_pw_direct_ranges.c', last='0158')
            subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                            'tests/test_pw_direct_ranges.c', 'src/pw_memory_guard.c',
                            'wine/ps5/pw_radv_direct.c', '-o', 'model'], cwd=work, check=True)
            output = subprocess.check_output([work / 'model'], text=True, timeout=20)
            self.assertIn('placement=0 total_free=296 largest=124 MiB', output)
            self.assertIn('placement=1 total_free=296 largest=270 MiB', output)
            self.assertIn('direct ranges: ok', output)
