"""Custom cover choices (src/cover_choice.c, docs/GAME_COVERS.md "Własna okładka"): file codec, validation of
Steam asset paths and pinned SteamGridDB grid URLs, the private 0600 store, reload, damaged files, logout clear,
table limit; ASan/UBSan, managed memory back to 0."""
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

SOURCES = ['cover_choice.c', 'steam_vdf.c', 'steamgriddb.c', 'steam_transport.c', 'steam_wire.c', 'memory_budget.c', 'net_platform.c',
           'tls_platform.c', 'private_store.c', 'settings_platform.c', 'contract_json.c']


class CoverChoiceTests(unittest.TestCase):
    def test_codec_validation_store_reload_damage_logout_and_limit(self):
        with tempfile.TemporaryDirectory() as d:
            work = Path(d); source, archive = network_deps.build(host=True)
            program = work / 'cover_choice'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'),
                            '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                            str(ROOT / 'tests/cover_choice_harness.c'), *[str(ROOT / 'src' / f) for f in SOURCES], str(archive),
                            '-o', str(program)], check=True)
            store = work / 'store'; store.mkdir(mode=0o700)
            r = subprocess.run([str(program), str(store)], capture_output=True, text=True, timeout=120,
                               env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(json.loads(r.stdout), {'cover_choice': True})
            self.assertNotIn('runtime error', r.stderr)


if __name__ == '__main__':
    unittest.main()
