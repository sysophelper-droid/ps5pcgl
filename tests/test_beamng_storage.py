# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the anonymous counters of the 0149 Wine snapshot from its exported patch."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.beamng_patches import replay_beamng


class BeamNGStorage(unittest.TestCase):
    def test_storage_observer(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            subprocess.run(['git', 'init', '-q'], cwd=work, check=True)
            replay_beamng(work, 'wine/patches/1300-*', last='0150')
            inner, = (work / 'wine/patches').glob('1300-*.patch')
            body = '\n'.join(line[1:] for line in inner.read_text().splitlines() if line.startswith('+'))

            self.assertIn('__atomic_add_fetch( &vm_stats[VM_STAT_LIVE_VIEWS], 1, __ATOMIC_RELEASE )', body)

            def function(name):
                start = body.rindex('static BOOL ' + name + '(')
                return body[start:body.index('\n}', start) + 2] + '\n'

            (work / 'images.h').write_text(''.join(function(name) for name in
                ('ps5_dll_name_equal', 'ps5_cef_name', 'ps5_image_totals')))
            fixture = Path(__file__).parent / 'fixtures/runtime_build/beamng_storage.c'
            subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', tmp,
                            str(fixture), '-o', 'storage'], cwd=work, check=True)
            output = subprocess.check_output([work / 'storage'], text=True, timeout=10)
            self.assertIn('Storage observer: ok', output)
