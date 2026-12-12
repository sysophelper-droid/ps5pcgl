"""EOS overlay (src/epic_overlay.c, docs/EPIC_LAUNCH.md "Nakładka EOS"): Legendary's eos-overlay app installed with the
launcher token through the Epic installer engine, reused for a day without network, updated when the API names a newer
build, failures keep a usable old install. Fake Epic assets API + CDN of tests/test_epic_install.py (local TLS fake)."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.test_epic_install import Build, FakeEpic, make_certs, payload, LAUNCHER
from tests.test_epic_cloud import TOKEN
from tests.test_download_manager import config_text

ROOT = Path(__file__).resolve().parent.parent
import sys
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

APP = '98bc04bc842e4906993fd6d6644ffb8d'
SOURCES = ['epic_overlay.c', 'epic_install.c', 'epic_store.c', 'epic_manifest.c', 'epic_chunk.c', 'install_store.c', 'storage_targets.c', 'i18n.c', 'i18n_plural.c',
           'steam_cdn.c', 'steam_crypto.c', 'steam_transport.c', 'steam_wire.c', 'net_platform.c', 'tls_platform.c', 'memory_budget.c',
           'app_paths.c', 'steam_inflate.c', 'steam_lzma.c', 'steam_zstd.c', 'private_store.c', 'settings_platform.c', 'contract_json.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}


class EpicOverlayTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        work = Path(cls.tmp.name)
        source, archive = network_deps.build(host=True)
        build = work / 'build'; build.mkdir(); config_text(build)
        cls.certs = work / 'certs'; cls.certs.mkdir(); make_certs(cls.certs)
        trust = build / 'trust.c'
        trust.write_text('#include <stddef.h>\nstatic const unsigned char pem[]=' + json.dumps((cls.certs / 'ca.pem').read_text()) +
                         ';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        cls.exe = build / 'overlay_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-pthread', '-I', str(build), '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-DSTEAM_TRANSPORT_TEST=1', '-DSTEAM_CDN_TEST=1', '-DEPIC_INSTALL_TEST=1',
                        str(trust), str(ROOT / 'tests/epic_overlay_harness.c'), *[str(ROOT / 'src' / f) for f in SOURCES], str(archive),
                        '-o', str(cls.exe)], check=True)
        cls.v1 = Build(APP, [('EOSOVH-Win64-Shipping.dll', payload(90 * 1024, 'ovh64')), ('EOSOVH-Win32-Shipping.dll', payload(70 * 1024, 'ovh32')),
                             ('EOSOverlayRenderer-Win64-Shipping.exe', payload(40 * 1024, 'renderer'))], version='1.0.0-overlay', exe='', seed=11)
        cls.v2 = Build(APP, [('EOSOVH-Win64-Shipping.dll', payload(90 * 1024, 'ovh64-new')), ('EOSOVH-Win32-Shipping.dll', payload(70 * 1024, 'ovh32')),
                             ('EOSOverlayRenderer-Win64-Shipping.exe', payload(40 * 1024, 'renderer'))], version='2.0.0-overlay', exe='', seed=12)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        self.dir = self.work / 'private/epic-overlay'
        (self.work / 'private').mkdir()
        self.srv = FakeEpic(self.certs)

    def tearDown(self):
        self.srv.close()

    def run_h(self, *args):
        r = subprocess.run([str(self.exe), 'connect', str(self.srv.port), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(r.stderr.strip().splitlines()[-1])['managed_end'], 0)
        return [json.loads(l) for l in r.stdout.splitlines()][1:]

    def launcher_calls(self):
        return [p for h, m, p, q, a in self.srv.requests if h == LAUNCHER]

    def test_install_reuse_update_and_failures(self):
        # No build on the API (404) and nothing installed: no usable overlay.
        out = self.run_h('ensure', self.dir, TOKEN, 'installed', self.dir)
        self.assertEqual((out[0]['rc'] < 0, out[1]['rc']), (True, 0))
        # Install, with the launcher token, at the overlay's namespace/catalog/app.
        self.srv.builds[APP] = self.v1
        out = self.run_h('ensure', self.dir, TOKEN, 'installed', self.dir)
        self.assertEqual((out[0]['rc'], out[1]['rc'], out[1]['build']), (0, 1, '1.0.0-overlay'))
        self.assertEqual((self.dir / 'EOSOVH-Win64-Shipping.dll').read_bytes(), self.v1.files['EOSOVH-Win64-Shipping.dll'])
        self.assertIn('/namespace/302e5ede476149b1bc3e4fe6ae45e50e/catalogItem/cc15684f44d849e89e9bf4cec0508b68/app/%s/label/Live' % APP,
                      self.launcher_calls()[-1])
        # Within a day: no network at all.
        n = len(self.srv.requests)
        self.assertEqual(self.run_h('ensure', self.dir, TOKEN)[0]['rc'], 0)
        self.assertEqual(len(self.srv.requests), n)
        # Check due, same build: one API call, no download.
        self.run_h('age', self.dir); n = len(self.srv.requests)
        self.assertEqual(self.run_h('ensure', self.dir, TOKEN)[0]['rc'], 0)
        self.assertEqual([r for r in self.srv.requests[n:] if '/Chunks' in r[2] or r[2].endswith('.manifest')], [])
        # A newer build: updated in place.
        self.srv.builds[APP] = self.v2; self.srv.old.append(self.v1); self.run_h('age', self.dir)
        out = self.run_h('ensure', self.dir, TOKEN, 'installed', self.dir)
        self.assertEqual((out[0]['rc'], out[1]['build']), (0, '2.0.0-overlay'))
        self.assertEqual((self.dir / 'EOSOVH-Win64-Shipping.dll').read_bytes(), self.v2.files['EOSOVH-Win64-Shipping.dll'])
        # API refuses (403) while installed: 1 = the installed build stays usable.
        self.srv.refuse.add(APP); self.run_h('age', self.dir)
        out = self.run_h('ensure', self.dir, TOKEN, 'installed', self.dir)
        self.assertEqual((out[0]['rc'], out[1]['rc'], out[1]['build']), (1, 1, '2.0.0-overlay'))
        # Bad arguments: nothing sent.
        n = len(self.srv.requests)
        self.assertLess(self.run_h('ensure', self.dir, '')[0]['rc'], 0)
        self.assertEqual(len(self.srv.requests), n)


if __name__ == '__main__':
    unittest.main()
