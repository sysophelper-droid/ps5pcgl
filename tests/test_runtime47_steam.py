# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the actual 0185 log writer and the title's input paths offline."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.test_runtime47 import LOCK, ROOT, TITLE, fork_patches, function, replay


class SteamLogs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name).resolve()
        replay(cls.work, ROOT / '.local/fork', LOCK['revision'], [], fork_patches(186))
        cls.flags = ['clang', '-std=gnu11', '-O2', '-pthread', '-Wall', '-Wextra', '-Werror',
                     '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-Inative', '-Isrc', '-I.']

    def test_writer_and_capture(self):
        title = (self.work / TITLE).read_text()
        child = (self.work / 'native/pw_children_ps5.c').read_text()
        online = (self.work / 'native/pw_online.c').read_text()
        glue = ''.join([online[online.index('static int trace;'):],
                        function(child, 'static void log_op('),
                        function(title, 'static void log_fragment('),
                        function(title, 'static void wine_output_sink('),
                        title[title.index('typedef struct PwFdForward'):title.index('/* Close fd first:')]])
        (self.work / 'capture.inc').write_text(glue)
        subprocess.run([*self.flags, ROOT / 'tests/runtime47_steam.c', '-o', 'steam'], cwd=self.work, check=True)
        subprocess.run(['./steam'], cwd=self.work, check=True, timeout=20)

    def test_title_compiles(self):
        sdk = list((ROOT / '.toolchain').glob('payload-sdk-*/ps5-payload-sdk/target/include'))
        if not sdk:
            self.skipTest('needs local payload SDK headers')
        for mode in ('0', '1'):
            subprocess.run(['clang', '-fsyntax-only', '-target', 'x86_64-unknown-freebsd11', '-isystem', sdk[0],
                            '-D__PROSPERO__', '-DPW_IN_TITLE=' + mode, '-Iinclude', '-Isrc', '-Inative', '-Inative/ps5log',
                            '-std=c11', '-Wall', '-Wextra', '-Werror', TITLE, 'native/pw_diagnostics.c',
                            'native/pw_children_run.c'], cwd=self.work, check=True)
