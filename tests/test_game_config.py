"""Game configuration files, including the native checked-path fallback, without a network or console."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent


class GameConfigTests(unittest.TestCase):
    def test_game_files_and_private_copies(self):
        for flags in ([], ['-DLAN_FS_TEST_PATHS']):
            with self.subTest(flags=flags), tempfile.TemporaryDirectory() as tmp:
                directory = Path(tmp).resolve()
                program = directory / 'editor'
                sources = ['game_config.c', 'lan_fs.c', 'memory_budget.c', 'storage_targets.c', 'i18n.c', 'i18n_plural.c']
                subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                                '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', *flags, '-I', ROOT / 'src',
                                ROOT / 'tests/game_config_harness.c', *[ROOT / 'src' / f for f in sources], '-o', program], check=True)
                subprocess.run([program, directory], check=True, timeout=30, env={'ASAN_OPTIONS': 'detect_leaks=0'})
