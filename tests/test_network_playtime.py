"""B1 + B3 (docs/BACKLOG.md, docs/PLAYTIME.md "Czas gry po sesji"): the native NetworkClient over the fake SteamNative -
Steam persona name in NetworkStatus (RAM only, gone on sign-out) and the playtime read after a Steam session
(network_playtime_after_session): due timing, only the returned entries change, metadata.bin saved, catalog_revision,
one retry, errors, replacement, offline expiry. ASan + UBSan; managed memory back to zero."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

FILES = ['steam_artwork.c', 'steam_vdf.c', 'steam_wire.c', 'network_client.c', 'steam_transport.c', 'tls_platform.c', 'library_index.c', 'library_merge.c',
         'memory_budget.c', 'metadata_cache.c', 'cover_cache.c', 'private_store.c', 'library_search.c', 'library_sort.c','i18n.c', 'i18n_plural.c', 'game_details.c',
         'playtime_display.c', 'cover_image.c', 'performance.c', 'net_platform.c', 'contract.c', 'contract_json.c', 'pairing_store.c',
         'settings_platform.c', 'app_paths.c', 'qr_code.c', 'cover_choice.c','sgdb_match.c', 'provider.c', 'provider_steam.c']


class NetworkPlaytimeTests(unittest.TestCase):
    def test_persona_name_and_playtime_read_after_a_steam_session(self):
        with tempfile.TemporaryDirectory() as d:
            work = Path(d)
            store = work / 'store'
            store.mkdir(mode=0o700)
            source, archive = network_deps.build(host=True)
            config = {'BACKEND_NATIVE': 1, 'SERVICE_HOST': '127.0.0.1', 'TLS_NAME': '127.0.0.1', 'DNS_PROBE': 'localhost', 'SERVICE_CA': 'unused',
                      'SERVICE_PORT': 1, 'UNTRUSTED_PORT': 1, 'SLOW_PORT': 1, 'CONNECT_TIMEOUT_MS': 500, 'REQUEST_TIMEOUT_MS': 1000,
                      'COVER_DELAY_MS': 0}
            (work / 'network_config.h').write_text('\n'.join('#define PS5PCGL_' + k + ' ' + json.dumps(v) for k, v in config.items()) + '\n')
            program = work / 'playtime'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=undefined', '-DPS5PCGL_MAPPED_BUFFERS=1', '-DNETWORK_CLIENT_TEST', '-pthread',
                            '-DPS5PCGL_PLAYTIME_FIRST_MS=150u', '-DPS5PCGL_PLAYTIME_RETRY_MS=300u', '-DPS5PCGL_PLAYTIME_DEADLINE_MS=1500u',
                            '-I', str(work), '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                            str(ROOT / 'tests/native_adapter_fake.c'), str(ROOT / 'tests/sgdb_fake.c'), str(ROOT / 'tests/network_playtime_harness.c'),
                            *[str(ROOT / 'src' / f) for f in FILES], str(archive), '-o', str(program)], check=True)
            result = subprocess.run([str(program), str(store)], capture_output=True, text=True, timeout=120,
                                    env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
            self.assertEqual(result.returncode, 0, result.stderr[-4000:])
            self.assertNotIn('runtime error', result.stderr)
            self.assertEqual(json.loads(result.stdout), {'persona': True, 'playtime_after_session': True})

    def test_persona_name_and_playtime_values_never_reach_diagnostics(self):
        """Secrets/names rule (CLAUDE.md): the persona is never passed to diag_emit; B3 diagnostics are fixed codes and counts."""
        native = (ROOT / 'src/steam_native.c').read_text()
        line = next(l for l in native.splitlines() if 'kind==768' in l)
        self.assertIn('diag_emit(DIAG_STEAM_STAGE,ok?16:17,0)', line)
        for path in ['src/steam_native.c', 'src/provider_steam.c', 'src/steam_backend.h', 'src/network_client.c', 'src/ui_bridge.c', 'src/app_shell.c']:
            for l in (ROOT / path).read_text().splitlines():
                if 'diag_emit' in l:
                    for secret in ['persona', 'display_name', 'steam_name', 'auth_display_name']:
                        self.assertNotIn(secret, l.split('diag_emit', 1)[1].split(';')[0], path)


if __name__ == '__main__':
    unittest.main()
