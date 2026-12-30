# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual Authenticode retry and both target compilers without executing a game."""
import base64
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
import zipfile

from scripts import runtime47 as rc
from tests.test_runtime47 import LOCK, OFFLINE, PATCHES, ROOT, fork_patches, function, replay


class Roots(unittest.TestCase):
    def test_tls_bundle(self):
        path = rc.build.DOWNLOADS / LOCK['release']['file']
        if not path.is_file():
            self.skipTest('needs local prospero-win release ZIP')
        with zipfile.ZipFile(path) as archive:
            bundle = archive.read(rc.build.TITLE_ID + '/' + rc.TLS_BUNDLE)
        self.assertEqual(hashlib.sha256(bundle).hexdigest(), rc.TLS_SHA256)
        pem = re.findall(b'-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----', bundle, re.S)
        self.assertEqual(len(pem), 121)
        self.assertTrue(set(rc.root_certificates()).isdisjoint(base64.b64decode(item) for item in pem))

    def test_pins(self):
        roots = rc.root_certificates()
        self.assertEqual(len(roots), 9)
        self.assertEqual(sum(map(len, roots)), 8147)
        for doc in ['docs/RUNTIME_47.md', 'docs/en/RUNTIME_47.md']:
            text = (ROOT / doc).read_text().lower()
            for der in roots:
                self.assertIn(hashlib.sha256(der).hexdigest(), text)
                self.assertIn(hashlib.sha1(der).hexdigest(), text)

    def test_originals(self):
        folder = ROOT / '.local/deathloop/certs'
        if not folder.is_dir():
            self.skipTest('needs local copies of Playden 1051 and PC5 0257')
        a, b = next(folder.glob('1051-*')), folder / 'pc5-0257.patch'
        self.assertEqual(rc.output(a), 'becec30c653f7d0d4374ab04122efc8499012b09deab9461d3fd17c924d29f62')
        self.assertEqual(rc.output(b), '63757e24572f92b17994facc8bf401df84b03adf549e1a686fda9686a516d4ba')
        playden = a.read_text()
        pc5 = '\n'.join(line[1:] for line in b.read_text().splitlines() if line.startswith('+'))
        for source in (playden, pc5):
            arrays = re.findall(r'\+static const BYTE codesign_root\d+\[\] = \{([^}]+)', source)
            self.assertEqual([bytes(int(h, 16) for h in re.findall(r'0x([\da-f]{2})', data))
                              for data in arrays], rc.root_certificates())
        self.assertIn(playden[playden.index('+/* The chain'):playden.index(' HRESULT WINAPI SoftpubDefCertInit')], pc5)
        self.assertIn('+    info->hChainEngine = get_codesign_engine();', pc5)

    @unittest.skipUnless(shutil.which('openssl'), 'needs openssl')
    def test_expired_anchors(self):
        with tempfile.TemporaryDirectory() as work:
            for i, der in enumerate(rc.root_certificates()):
                path = Path(work) / 'anchor.pem'
                path.write_bytes(subprocess.check_output(['openssl', 'x509', '-inform', 'der'], input=der))
                for year, timestamp in [(2015, 1420070400), (2026, 1767225600)]:
                    result = subprocess.run(['openssl', 'verify', '-trusted', path, '-attime', str(timestamp), path],
                                            capture_output=True)
                    if year == 2026 and i in (6, 8):
                        self.assertNotEqual(result.returncode, 0)
                        self.assertIn(b'expired', result.stdout + result.stderr)
                    else:
                        self.assertEqual(result.returncode, 0, result.stderr)


class Wintrust(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name).resolve()
        fork, wine = cls.work / 'fork', cls.work / 'wine'
        fork.mkdir()
        wine.mkdir()
        cls.wine = wine
        replay(fork, ROOT / '.local/fork', LOCK['revision'], [], [
            *(PATCHES.parent / 'upstream-patches' / p['file'] for p in LOCK['wine_ps5']['upstream_patches']),
            *fork_patches(186)])
        ordered = subprocess.check_output(['sh', 'tools/build_wine_ps5.sh', '--check-patches'], cwd=fork,
                                          env=OFFLINE, text=True).splitlines()
        series = [fork / 'wine/patches' / name for name in ordered]
        if len(series) != 323 or hashlib.sha256(b''.join(p.read_bytes() for p in series)).hexdigest() != rc.SERIES:
            raise AssertionError('wrong Wine series')
        paths = ['include', 'dlls/wintrust', 'dlls/winhttp', 'dlls/crypt32', 'dlls/secur32', 'dlls/schannel']
        replay(wine, ROOT / '.toolchain/runtime/src/wine', LOCK['build']['wine']['revision'], paths,
               ['--include=' + p + '/*' for p in paths] + series[:-1])
        cls.tls = {p: hashlib.sha256(p.read_bytes()).digest() for path in paths[2:]
                   for p in (wine / path).rglob('*') if p.is_file()}
        cls.src = wine / 'dlls/wintrust/softpub.c'
        cls.old = cls.src.read_text()
        subprocess.run(['git', 'apply', '--whitespace=error', series[-1]], cwd=wine,
                       env=dict(OFFLINE, GIT_CEILING_DIRECTORIES=str(cls.work)), check=True)
        cls.patch = series[-1].read_text()

    def test_tls_and_verification(self):
        self.assertEqual(re.findall(r'^\+\+\+ b/(.+)$', self.patch, re.M),
                         ['dlls/wintrust/codesign_roots.h', 'dlls/wintrust/softpub.c'])
        for path, digest in self.tls.items():
            self.assertEqual(hashlib.sha256(path.read_bytes()).digest(), digest, path)
        self.assertTrue(any('schannel' in p.name for p in self.tls))
        src = self.src.read_text()
        for signature in ['static DWORD SOFTPUB_VerifyImageHash(', 'static DWORD WINTRUST_VerifySigner(',
                          'static void WINTRUST_CreateChainPolicyCreateInfo(', 'HRESULT WINAPI SoftpubAuthenticode(',
                          'HRESULT WINAPI GenericChainCertificateTrust(']:
            self.assertEqual(function(self.old, signature), function(src, signature))
        self.assertIn('CertGetCertificateChain( NULL, cert, NULL, store', (self.wine / 'dlls/winhttp/net.c').read_text())
        chain = (self.wine / 'dlls/crypt32/chain.c').read_text()
        self.assertIn('root = CertDuplicateStore(config->hExclusiveRoot)', chain)
        self.assertIn('CertVerifyTimeValidity(time,', chain)
        self.assertNotIn('CERT_CHAIN_POLICY_IGNORE_NOT_TIME_VALID_FLAG', self.patch)
        self.assertNotIn('CERT_CHAIN_POLICY_ALLOW_UNKNOWN_CA_FLAG', self.patch)

    def test_both_pe_architectures(self):
        for arch, name in [('i686', 'i386'), ('x86_64', 'x86_64')]:
            obj = self.work / (arch + '.obj')
            subprocess.run(['clang', '-target', arch + '-w64-mingw32', '-D__WINESRC__', '-O2', '-Werror',
                            '-Iinclude/msvcrt', '-Iinclude', '-c', self.src, '-o', obj], cwd=self.wine, check=True)
            data = obj.read_bytes()
            self.assertEqual(data[:2], b'\x4c\x01' if name == 'i386' else b'\x64\x86')
            for root in rc.root_certificates():
                self.assertIn(root, data)

    def test_private_engine(self):
        src = self.src.read_text()
        # Real Wine types, checks and call sites. Substitute the host OS for
        # Win32 calls. Independent signed data tests exercise the digest code.
        (self.work / 'engine.inc').write_text(''.join(function(src, sig) for sig in [
            'static HCERTCHAINENGINE create_codesign_engine(', 'static DWORD WINTRUST_TrustStatusToError(',
            'static BOOL codesign_file(', 'static BOOL valid_timestamp(', 'static FILETIME codesign_time(',
            'static DWORD retry_codesign(',
            'static DWORD WINTRUST_CreateChainForSigner(']))
        subprocess.run(['clang', '-std=gnu11', '-O2', '-fshort-wchar', '-fms-extensions', '-D__WINESRC__',
                        '-Iinclude', '-Idlls/wintrust', '-I..', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', ROOT / 'tests/runtime47_wintrust.c', '-o', 'engine'],
                       cwd=self.wine, check=True)
        subprocess.run(['./engine'], cwd=self.wine, check=True, timeout=15)
