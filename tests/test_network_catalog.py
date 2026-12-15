"""NetworkClient catalog API for UI 2.0 (integration, docs/UI_2.md section 5):
network_catalog_set_filter (with the "not games" filter), network_catalog_window,
network_catalog_find and network_catalog_lookup on a 20 000-entry catalog,
compared with the legacy 8-row page cursor; not-ready states; memory budget
back to zero. ASan + UBSan, no network."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps

NETWORK = ['network_client.c', 'tls_platform.c', 'library_index.c','library_merge.c', 'memory_budget.c', 'metadata_cache.c', 'library_search.c',
           'library_sort.c','i18n.c', 'i18n_plural.c', 'game_details.c', 'playtime_display.c', 'cover_image.c', 'performance.c', 'net_platform.c',
           'contract.c', 'contract_json.c', 'pairing_store.c', 'settings_platform.c', 'qr_code.c', 'app_paths.c']


class NetworkCatalogTests(unittest.TestCase):
    def test_window_find_lookup_and_not_games_filter_on_20000_entries(self):
        with tempfile.TemporaryDirectory() as d:
            work = Path(d)
            source, archive = network_deps.build(host=True)
            config = {'SERVICE_HOST': '127.0.0.1', 'TLS_NAME': '127.0.0.1', 'DNS_PROBE': 'localhost',
                      'SERVICE_CA': (ROOT / 'config/server-ca.pem').read_text(), 'SERVICE_PORT': 9, 'UNTRUSTED_PORT': 9,
                      'SLOW_PORT': 9, 'CONNECT_TIMEOUT_MS': 500, 'REQUEST_TIMEOUT_MS': 1000}
            (work / 'network_config.h').write_text('\n'.join('#define PS5PCGL_' + k + ' ' + (json.dumps(v) if isinstance(v, str) else str(v))
                                                             for k, v in config.items()) + '\n')
            program = work / 'catalog'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-g', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-DNETWORK_CLIENT_TEST',
                            '-I', str(work), '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                            str(ROOT / 'tests/network_catalog_harness.c'), *[str(ROOT / 'src' / n) for n in NETWORK], str(archive),
                            '-o', str(program)], check=True)
            store = work / 'store'
            store.mkdir(mode=0o700)
            result = subprocess.run([str(program), str(store)], capture_output=True, text=True, timeout=300,
                                    env={'ASAN_OPTIONS': 'detect_leaks=0'})
            self.assertEqual(result.returncode, 0, result.stderr[-4000:])
            report = json.loads(result.stdout.strip().splitlines()[-1])
            self.assertTrue(report['catalog'])
            self.assertEqual(report['entries'], 20000)
            print(f"\n  catalog API: lookup {report['lookup_us_per_call']} us, 64-row window {report['window64_us_per_call']} us (ASan)",
                  file=sys.stderr)

    def _view_program(self, work, sanitize):
        source, archive = network_deps.build(host=True)
        self._config(work)
        program = work / ('view_asan' if sanitize else 'view_o2')
        flags = ['-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined'] if sanitize else ['-O2']
        subprocess.run(['/usr/bin/clang', '-std=c11', '-g', *flags, '-Wall', '-Wextra', '-Werror', '-pthread', '-DNETWORK_CLIENT_TEST',
                        '-I', str(work), '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(ROOT / 'tests/network_catalog_view_harness.c'), *[str(ROOT / 'src' / n) for n in NETWORK], str(archive),
                        '-o', str(program)], check=True)
        stores = []
        for name in ('a', 'b', 'c'):
            store = work / ('store-' + program.name + '-' + name)
            store.mkdir(mode=0o700)
            stores.append(str(store))
        return program, stores

    @staticmethod
    def _config(work):
        config = {'SERVICE_HOST': '127.0.0.1', 'TLS_NAME': '127.0.0.1', 'DNS_PROBE': 'localhost',
                  'SERVICE_CA': (ROOT / 'config/server-ca.pem').read_text(), 'SERVICE_PORT': 9, 'UNTRUSTED_PORT': 9,
                  'SLOW_PORT': 9, 'CONNECT_TIMEOUT_MS': 500, 'REQUEST_TIMEOUT_MS': 1000}
        (work / 'network_config.h').write_text('\n'.join('#define PS5PCGL_' + k + ' ' + (json.dumps(v) if isinstance(v, str) else str(v))
                                                         for k, v in config.items()) + '\n')

    def test_o14_filter_and_providers_in_one_step_equal_the_two_step_path_with_one_recompute(self):
        """O14: network_catalog_set_view vs set_filter + set_providers on a 20 000-entry, four-platform catalog:
        identical views/windows/positions/sort rows over every filter x mask and random query/sort/page walks;
        one selection pass instead of two for a tab change. Micro-benchmark (-O2) printed."""
        with tempfile.TemporaryDirectory() as d:
            work = Path(d)
            program, stores = self._view_program(work, True)
            result = subprocess.run([str(program), *stores], capture_output=True, text=True, timeout=600,
                                    env={'ASAN_OPTIONS': 'detect_leaks=0'})
            self.assertEqual(result.returncode, 0, result.stderr[-4000:])
            report = json.loads(result.stdout.strip().splitlines()[-1])
            self.assertTrue(report['view'])
            self.assertEqual(report['entries'], 20000)
            self.assertGreater(report['transitions'], 3000)
            self.assertGreater(report['both_changed'], 1000)
            self.assertEqual((report['old_views_per_switch'], report['new_views_per_switch']), (2.0, 1.0))
            program, stores = self._view_program(work, False)
            result = subprocess.run([str(program), *stores, 'bench'], capture_output=True, text=True, timeout=300)
            self.assertEqual(result.returncode, 0, result.stderr[-4000:])
            bench = json.loads(result.stdout.strip().splitlines()[-1])
            print(f"\n  O14: {report['transitions']} transitions ({report['both_changed']} with both changed) identical; "
                  f"tab switch on 20 000 entries (-O2): {bench['old_us_per_switch']} us -> {bench['new_us_per_switch']} us, "
                  f"selection passes {bench['old_views_per_switch']} -> {bench['new_views_per_switch']}", file=sys.stderr)


if __name__ == '__main__':
    unittest.main()
