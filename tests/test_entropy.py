from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parent.parent

class EntropyTests(unittest.TestCase):
    def test_native_entropy_chunks_short_reads_and_failures(self):
        with tempfile.TemporaryDirectory() as directory:
            program=Path(directory)/'entropy'
            subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror',
                '-DPS5PCGL_NATIVE_APP=1','-DKERN_ARND=37','-Dsysctl=test_sysctl',
                '-I',str(ROOT/'src'),str(ROOT/'tests/entropy_harness.c'),
                str(ROOT/'src/net_platform.c'),'-Wl,-dead_strip','-o',str(program)],check=True)
            subprocess.run([program],check=True,timeout=5)
