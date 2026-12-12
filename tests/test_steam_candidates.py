"""Task 39 preflight driver: output whitelist, SteamID guard and Polish matrix rendering (no network)."""
import copy
import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('steam_candidates', ROOT / 'scripts/steam_candidates.py')
candidates = importlib.util.module_from_spec(spec); spec.loader.exec_module(candidates)

DEPOT = {'depot': 11, 'size': 3 << 20, 'download': 1 << 20, 'arch': 64, 'language': '', 'dlc': 0, 'from_app': 0, 'owns_package': 1, 'key_rc': 0, 'key_eresult': 1,
         'code_rc': 0, 'code_eresult': 1, 'http': 200, 'attempts': 1, 'manifest_rc': 0, 'manifest_ok': True, 'manifest_bytes': 900, 'fetch_ms': 12, 'files': 7,
         'dirs': 1, 'symlinks': 0, 'case_collisions': 0, 'max_path': 20, 'bytes': 3 << 20, 'chunks': 4, 'max_chunk': 1 << 20, 'max_chunk_compressed': 1 << 20,
         'hints': ['steam_api64', 'Unity', 'EasyAntiCheat'], 'top_exes': ['Gra.exe']}
GAME = {'appid': 10, 'name': 'Gra Testowa', 'appinfo_rc': 0, 'windows_size': 3 << 20, 'windows_download': 1 << 20, 'single_player': 1, 'multi_player': 0, 'controller': 2,
        'deck': 3, 'launch_windows': 1, 'launch_exe': 'Gra.exe', 'drm_hint': '', 'cloud': 1, 'cloud_rules': 2,
        'launch_options': [{'exe': 'Gra.exe', 'args': '-x', 'windows': 1, 'other': 0, 'arch': 64, 'default': 1, 'beta': ''}], 'depots': [DEPOT]}
RESULT = {'login': 0, 'catalog': 0, 'apps': 3, 'games': 1, 'scan_rc': 0, 'scan_batches': 1, 'appinfo_parsed': 1, 'games_with_windows_depots': 1, 'single_player': 1,
          'cell_known': True, 'candidates': [GAME], 'servers_rc': 0, 'servers': 4, 'https_servers': 4,
          'unowned_probe': {'appid': 20, 'depot': 21, 'owns_package': 0, 'key_rc': -6, 'eresult': 15, 'key_buffer_zero': True},
          'depot_failed_stage': 5, 'depot_failed_error': 15, 'managed_end': 0}


class CandidatesScriptTests(unittest.TestCase):
    def test_whitelist_accepts_harness_shape_and_rejects_extras(self):
        candidates.validate(copy.deepcopy(RESULT))
        for path in [('token',), ('candidates', 0, 'steamid'), ('candidates', 0, 'depots', 0, 'key'), ('candidates', 0, 'launch_options', 0, 'url')]:
            with self.subTest(path=path):
                r = copy.deepcopy(RESULT); node = r
                for p in path[:-1]: node = node[p]
                node[path[-1]] = 'x'
                with self.assertRaises(ValueError): candidates.validate(r)
        saved = dict(copy.deepcopy(RESULT), date='2026-10-25', exit_code=0, sanitizers_clean=True, source_sha256={'a.c': '7656119' + '0' * 10})
        with self.assertRaises(ValueError): candidates.validate(saved)
        candidates.validate(saved, saved=True)

    def test_steamid_shaped_numbers_are_refused_anywhere(self):
        r = copy.deepcopy(RESULT); r['candidates'][0]['name'] = 'Gra 76561198000000001'
        with self.assertRaises(ValueError): candidates.validate(r)

    def test_matrix_separates_file_availability_from_launch_compatibility(self):
        doc = candidates.render(dict(copy.deepcopy(RESULT), date='2026-10-25'))
        row = [l for l in doc.splitlines() if l.startswith('| Gra Testowa (10)')][0]
        self.assertIn('dostępne (klucz + manifest)', row); self.assertIn('nieznana', row); self.assertIn('anti-cheat', row)
        self.assertIn('steam_api64', row); self.assertIn('Unity', row); self.assertIn('3.0 MiB', row); self.assertIn('x64', row)
        self.assertIn('**odrzucone**', doc); self.assertIn('EResult 15', doc)
        refused = copy.deepcopy(RESULT); refused['candidates'][0]['depots'][0].update(key_rc=-6, key_eresult=15, manifest_ok=False)
        self.assertIn('odmowa klucza depotu', candidates.render(refused))
        big = copy.deepcopy(RESULT); big['candidates'][0]['depots'][0].update(manifest_ok=False, manifest_rc=-7)
        self.assertIn('do uzupełnienia (WP-C)', candidates.render(big))


if __name__ == '__main__':
    unittest.main()
