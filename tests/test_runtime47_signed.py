# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent offline Authenticode vectors from the locked Wine tests. Never execute the PE."""
import hashlib
from pathlib import Path
import re
import shutil
import struct
import sys
import subprocess
import tempfile
import unittest

from tests.test_runtime47 import LOCK, OFFLINE, PATCHES, ROOT, function


def run(*args, data=b'', good=True):
    result = subprocess.run(['openssl', *args], input=data, capture_output=True, timeout=10)
    if (result.returncode == 0) != good:
        raise AssertionError((args, result.stderr, result.stdout))
    return result.stdout


@unittest.skipUnless(shutil.which('openssl'), 'needs local openssl')
class SignedPE(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name)
        repo = ROOT / '.toolchain/runtime/src/wine'
        if not (repo / '.git').exists():
            raise unittest.SkipTest('needs local Wine source cache')
        path = LOCK['build']['wine']['revision'] + ':dlls/wintrust/tests/softpub.c'
        source = subprocess.check_output(['git', 'show', path], cwd=repo, text=True, env=OFFLINE)
        fixture = source.split('static const BYTE self_signed_3certs[] =')[1].split('};')[0]
        cls.pe = bytes(int(h, 16) for h in re.findall(r'0x([0-9a-fA-F]{2})', fixture))
        # Fixed offsets below are for this one signtool fixture only.
        if hashlib.sha256(cls.pe).hexdigest() != 'd804f82815f012b624cc10ff9c2b907fe5fb9d5bbef902766dd1f118a0536d2d':
            raise AssertionError('unexpected signed Wine PE fixture')
        cls.cms = cls.pe[1032:]
        cls.certs = []
        for i, (start, end) in enumerate([(141, 914), (914, 2339), (2339, 4053), (4053, 5785)]):
            target = cls.work / f'{i}.pem'
            target.write_bytes(run('x509', '-inform', 'DER', data=cls.cms[start:end]))
            cls.certs.append(target)
        patch = next(PATCHES.glob('0186-*')).read_text()
        cls.src = '\n'.join(line[2:] for line in patch.splitlines() if line.startswith('++'))
        roots = re.findall(r'static const BYTE codesign_root\d\[\] = \{([^}]+)', cls.src)
        cls.anchors = cls.work / 'private.pem'
        cls.anchors.write_bytes(b''.join(run('x509', '-inform', 'DER',
                                             data=bytes(int(h, 16) for h in re.findall('0x([a-f0-9]+)', body)))
                                          for body in roots))
        if len(roots) != 9:
            raise AssertionError('missing roots')

    def test_signed_image(self):
        # Reproduce the three signed ranges of SOFTPUB_HashPEFile on the host.
        opt = struct.unpack_from('<I', self.pe, 60)[0] + 24
        self.assertEqual(struct.unpack_from('<H', self.pe, opt)[0], 0x10b)
        sec = opt + 96 + 8 * 4
        self.assertEqual(struct.unpack_from('<II', self.pe, sec), (1024, len(self.pe) - 1024))

        def digest(pe):
            return hashlib.sha256(pe[:opt+64] + pe[opt+68:sec] + pe[sec+8:1024]).digest()

        self.assertEqual(digest(self.pe), self.cms[105:137])
        tampered = bytearray(self.pe)
        tampered[512] ^= 1
        self.assertNotEqual(digest(tampered), self.cms[105:137])
        # Both signed attribute sets are genuine. The signer is still
        # untrusted under the nine anchors, even with a valid timestamp.
        for cert, start, end, stop in [(self.certs[0], 5851, 5947, 6222), (self.certs[3], 6388, 6495, 7026)]:
            key, sig = self.work / 'key.pem', self.work / 'sig.bin'
            key.write_bytes(run('x509', '-in', cert, '-noout', '-pubkey'))
            sig.write_bytes(self.cms[end+19:stop])
            attrs = b'\x31' + self.cms[start+1:end]  # DER SET OF
            args = ('dgst', '-sha256', '-verify', key, '-signature', sig)
            run(*args, data=attrs)
            run(*args, data=attrs[:-1] + bytes([attrs[-1] ^ 1]), good=False)
        self.assertIn(b'220930175343Z', self.cms[6388:6495])
        run('verify', '-partial_chain', '-trusted', self.certs[1], '-untrusted', self.certs[2],
            '-attime', '1664560423', self.certs[3])
        why = subprocess.run(['openssl', 'verify', '-trusted', self.anchors, '-attime', '1664560423',
                              self.certs[0]], capture_output=True, timeout=10)
        self.assertNotEqual(why.returncode, 0)
        self.assertIn(b'unable to get local issuer', why.stdout + why.stderr)

    def test_authenticode_bindings(self):
        # Execute the Wine patch's actual DER length and digest checks on
        # signtool data. Only the Win32 calls are adapted to the host.
        src = function(self.src, 'static BOOL matches_digest(') + function(self.src, 'static BOOL codesign_digest(')
        (self.work / 'bindings.inc').write_text(src)
        subprocess.run(['clang', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=all', '-I', self.work, ROOT / 'tests/runtime47_signed.c',
                        '-o', 'signed'] + ([] if sys.platform == 'darwin' else ['-lcrypto']),
                       check=True, cwd=self.work)
        subprocess.run([self.work / 'signed'], cwd=self.work, input=self.cms, check=True, timeout=10)
