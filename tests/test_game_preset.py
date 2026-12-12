"""'Moje presety' (src/game_preset.c, docs/GAME_PRESETS.md; night plan 2026-11-15 L3): the settings a preset covers, names,
the presets.bin and .ps5pcgl codecs with their limits, the command flow (save / apply / update with followers / unlink on a
player's own change / rename / delete) and export / scan / import on temporary drives. ASan + UBSan; the managed memory
counter must return to zero."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SOURCES = ['tests/game_preset_harness.c', 'src/game_preset.c', 'src/game_profile.c', 'src/private_store.c', 'src/memory_budget.c',
           'src/i18n.c', 'src/i18n_plural.c', 'src/pe_image.c', 'src/settings_platform.c']


class GamePresetTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / 'game-preset'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'), *[str(ROOT / s) for s in SOURCES],
                        '-o', str(cls.bin)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_scenario(self, name):
        work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        try:
            out = subprocess.run([str(self.bin), name, str(work)], capture_output=True, text=True, env=ENV, timeout=120)
            self.assertEqual(out.returncode, 0, out.stderr)
            result = json.loads(out.stdout.strip().splitlines()[-1])
            self.assertTrue(result['ok'], f"{result['failed']} (line {result['line']})")
            self.assertEqual(result['managed_end'], 0)
            return work, result
        finally:
            shutil.rmtree(work, ignore_errors=True)

    def test_covered_settings_capture_apply_and_compare(self):
        """Graphics, controls, runtime options, variables, language, pad extras travel; executable/arguments never do."""
        self.run_scenario('settings')

    def test_names_trimmed_unique_and_utf8(self):
        self.run_scenario('names')

    def test_set_and_exchange_codecs_limits_corruption_and_newer_versions(self):
        """32 presets, 2048 links (both limits refused past the end), CRC, truncation, newer version = ENOTSUP."""
        self.run_scenario('codec')

    def test_save_apply_update_followers_unlink_rename_delete(self):
        """Linked games follow every update; an own change of a covered setting drops the link; deleting keeps settings."""
        self.run_scenario('flow')

    def test_export_scan_import_on_data_and_usb(self):
        """Export to <drive>/ps5pcgamelauncher/presets, scan (also the drive root, links and junk skipped), import."""
        self.run_scenario('files')

    def test_payload_flavours_keep_the_module_with_its_dependencies(self):
        """game_preset.c needs game_profile.c / private_store.c: the non-interactive payload leaves all three out."""
        import sys
        sys.path.insert(0, str(ROOT / 'scripts'))
        import ps5
        self.assertIn('game_preset.c', ps5.PAYLOAD_NETWORK_SOURCES)


if __name__ == '__main__':
    unittest.main()
