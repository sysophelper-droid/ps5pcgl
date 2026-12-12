"""Steam depot symmetric crypto and checksum helpers against independent references."""
import ctypes as C
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent

def adler_seed0(data):
    a=b=0
    for x in data:a=(a+x)%65521;b=(b+a)%65521
    return (b<<16)|a

def openssl(args,data):
    return subprocess.run(['/usr/bin/openssl',*args],input=data,capture_output=True,check=True).stdout

def steam_encrypt(key,iv,plain):
    enc_iv=openssl(['enc','-aes-256-ecb','-nopad','-K',key.hex()],iv)
    return enc_iv+openssl(['enc','-aes-256-cbc','-K',key.hex(),'-iv',iv.hex()],plain)

class SteamCryptoTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();out=Path(cls.tmp.name)/'crypto.dylib'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-dynamiclib',
                        '-I',str(ROOT/'src'),'-I',str(ROOT/'.toolchain/mbedtls-3.6.7/include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(ROOT/'src/steam_crypto.c'),str(ROOT/'.toolchain/tls/host/libmbedtls.a'),'-o',str(out)],check=True)
        cls.lib=C.CDLL(str(out));l=cls.lib
        l.steam_symm_decrypt.argtypes=[C.c_char_p,C.c_char_p,C.c_size_t,C.c_void_p,C.c_size_t,C.POINTER(C.c_size_t)]
        l.steam_adler32.argtypes=[C.c_char_p,C.c_size_t];l.steam_adler32.restype=C.c_uint32
        l.steam_sha1.argtypes=[C.c_char_p,C.c_size_t,C.c_char_p]
    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()
    def decrypt(self,key,data,capacity=None):
        out=C.create_string_buffer(capacity if capacity is not None else max(1,len(data)));size=C.c_size_t()
        rc=self.lib.steam_symm_decrypt(key,data,len(data),out,len(out),C.byref(size));return rc,out.raw[:size.value]
    def test_symmetric_decrypt_matches_openssl_ecb_iv_then_cbc_pkcs7(self):
        key=os.urandom(32)
        for plain in [b'',b'a',b'x'*15,b'y'*16,os.urandom(1000),b'dir\\file.exe\0']:
            with self.subTest(n=len(plain)):
                data=steam_encrypt(key,os.urandom(16),plain);rc,out=self.decrypt(key,data);self.assertEqual((rc,out),(0,plain))
    def test_wrong_key_truncation_and_bad_padding_are_rejected(self):
        key=os.urandom(32);data=steam_encrypt(key,os.urandom(16),b'hello world')
        self.assertEqual(self.decrypt(os.urandom(32),data)[0],-1)
        for bad in [data[:16],data[:31],data[:-1],b'']:self.assertEqual(self.decrypt(key,bad)[0],-1)
        self.assertEqual(self.decrypt(key,data,capacity=8)[0],-1)
    def test_adler_uses_seed_zero_and_sha1_matches_hashlib(self):
        for data in [b'',b'a',b'Wikipedia',os.urandom(70000)]:
            self.assertEqual(self.lib.steam_adler32(data,len(data)),adler_seed0(data))
            digest=C.create_string_buffer(20);self.assertEqual(self.lib.steam_sha1(data,len(data),digest),0);self.assertEqual(digest.raw,hashlib.sha1(data).digest())
if __name__=='__main__':unittest.main()
