from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parent.parent
class StoragePlatformTests(unittest.TestCase):
    def test_native_space_api_import_guard_units_initialization_and_errors(self):
        with tempfile.TemporaryDirectory() as directory:
            program=Path(directory)/'platform'
            subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror',
                '-DPS5PCGL_NATIVE_APP=1','-DSETTINGS_PLATFORM_TEST','-I',str(ROOT/'src'),str(ROOT/'src/settings_platform.c'),
                str(ROOT/'tests/storage_platform_harness.c'),'-o',str(program)],check=True)
            for mode in [0,2,3,4,5,6,7,8]:
                with self.subTest(mode=mode):subprocess.run([program,str(mode)],check=True,timeout=5)
