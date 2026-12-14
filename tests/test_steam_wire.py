import ctypes as C
import gzip
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent
class Slice(C.Structure):_fields_=[('data',C.c_void_p),('size',C.c_size_t)]
class Writer(C.Structure):_fields_=[('data',C.c_void_p),('size',C.c_size_t),('capacity',C.c_size_t),('error',C.c_int)]
class SteamWireTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();path=Path(cls.tmp.name)/'wire.dylib'
  subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-dynamiclib','-I',str(ROOT/'src'),str(ROOT/'src/steam_wire.c'),str(ROOT/'src/steam_inflate.c'),str(ROOT/'src/memory_budget.c'),'-o',str(path)],check=True)
  cls.lib=C.CDLL(str(path));l=cls.lib;l.sr_valid.argtypes=[Slice];l.sr_u64.argtypes=[Slice,C.c_uint,C.POINTER(C.c_uint64)];l.sr_string.argtypes=[Slice,C.c_uint,C.c_void_p,C.c_size_t]
  l.sw_init.argtypes=[C.POINTER(Writer),C.c_void_p,C.c_size_t];l.sw_var.argtypes=[C.POINTER(Writer),C.c_uint,C.c_uint64];l.sw_fixed.argtypes=l.sw_var.argtypes;l.sw_bytes.argtypes=[C.POINTER(Writer),C.c_uint,C.c_void_p,C.c_size_t]
  l.steam_gunzip.argtypes=[C.c_void_p,C.c_size_t,C.c_void_p,C.c_size_t]
 @classmethod
 def tearDownClass(cls):cls.tmp.cleanup()
 def slice(self,b):p=C.create_string_buffer(b);return p,Slice(C.cast(p,C.c_void_p),len(b))
 @staticmethod
 def var(n):
  out=bytearray()
  while n>127:out.append((n&127)|128);n>>=7
  out.append(n);return bytes(out)
 def test_wire_roundtrip_matches_independent_encoding_boundaries_and_unknown_fields(self):
  rng=random.Random(32)
  for n in [0,1,127,128,2**32-1,2**63,2**64-1]+[rng.randrange(2**64) for _ in range(100)]:
   data=C.create_string_buffer(40);w=Writer();self.lib.sw_init(C.byref(w),data,40);self.lib.sw_var(C.byref(w),108,n);self.lib.sw_fixed(C.byref(w),10,n)
   expected=self.var(108*8)+self.var(n)+self.var(10*8+1)+struct.pack('<Q',n);self.assertEqual(data.raw[:w.size],expected);self.assertFalse(w.error)
   keep,s=self.slice(expected);value=C.c_uint64();self.assertEqual(self.lib.sr_u64(s,108,C.byref(value)),1);self.assertEqual(value.value,n);self.assertEqual(self.lib.sr_valid(s),1)
 def test_malformed_duplicate_overflow_truncation_and_unsupported_wire_fail_closed(self):
  for b in [b'\0',b'\x08'+b'\xff'*10,b'\x08'+b'\xff'*9+b'\x02',b'\x09\x01',b'\x12\xff\xff\xff\xff\x7f',b'\x0b',b'\x0e',self.var((2**29)*8)]:
   keep,s=self.slice(b);self.assertEqual(self.lib.sr_valid(s),0,b)
  keep,s=self.slice(b'\x08\x01\x08\x02');v=C.c_uint64(123);self.assertEqual(self.lib.sr_u64(s,1,C.byref(v)),-1);self.assertEqual(v.value,123)
  for b in [b'\x0a\x03a\0b',b'\x0a\x04abcd',b'\x0a\x01x\x0a\x01y']:
   keep,s=self.slice(b);out=C.create_string_buffer(b'keep',5);self.assertEqual(self.lib.sr_string(s,1,out,4),-1);self.assertEqual(out.value,b'keep')
 def test_bounded_writer_never_overwrites_guard_and_oversize_is_sticky(self):
  data=C.create_string_buffer(b'G'*34,34);w=Writer();self.lib.sw_init(C.byref(w),C.byref(data,1),16);self.lib.sw_var(C.byref(w),1,1);payload=C.create_string_buffer(b'x'*32);self.lib.sw_bytes(C.byref(w),2,payload,32)
  self.assertTrue(w.error);self.lib.sw_var(C.byref(w),1,2);self.assertEqual(data.raw[0],ord('G'));self.assertEqual(data.raw[17:],b'G'*17)
 def test_gzip_checks_size_crc_headers_truncation_and_decompression_limit(self):
  for data in [b'hello',b'abc'*100000,bytes(range(256))*1024]:
   packed=gzip.compress(data,mtime=0);out=C.create_string_buffer(len(data)+16);C.memset(out,0x5a,len(out));self.assertEqual(self.lib.steam_gunzip(packed,len(packed),out,len(data)),0);self.assertEqual(out.raw[:len(data)],data);self.assertEqual(out.raw[len(data):],b'Z'*16)
   broken=bytearray(packed);broken[-8]^=1
   for invalid,expected in [(bytes(broken),len(data)),(packed[:-1],len(data)),(packed,len(data)-1),(packed,8*1024*1024+1)]:self.assertEqual(self.lib.steam_gunzip(invalid,len(invalid),out,expected),-1)
   self.assertEqual(out.raw[len(data):],b'Z'*16)
