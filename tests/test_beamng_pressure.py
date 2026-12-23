# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the isolated pressure candidate on its pinned .43 base."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.beamng_patches import replay_beamng


class BeamNGPressure(unittest.TestCase):
    def test_candidate(self):
        paths = ('native/pw_children_ps5.c', 'wine/ps5/children/pw_children_dmem.h',
                 'wine/ps5/children/pw_children_budget.h', 'src/pw_memory_guard.h', 'src/pw_memory_guard.c')
        fixture = Path(__file__).parent / 'fixtures/runtime_build/beamng_pressure.c'
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            subprocess.run(['git', 'init', '-q'], cwd=work, check=True)
            replay_beamng(work, *paths, last='0145')
            body = (work / paths[0]).read_text()
            start = body.index('enum { DMEM_ALIGN')
            end = body.index('/* ---- the start ----', start)
            (work / 'reserve.h').write_text(body[start:end])
            exe = work / 'pressure'
            subprocess.run(['clang', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', tmp,
                            str(fixture), str(work / 'src/pw_memory_guard.c'), '-o', str(exe)], check=True)
            self.assertIn('estimates: ok', subprocess.check_output([exe], text=True, timeout=15))
