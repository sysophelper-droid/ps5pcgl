"""PICS package framing checked against the independent installed Node parser.

SteamKit SteamApps/Callbacks.cs explicitly reads the leading uint32 marker.
These are public protocol fixtures, not captures of anyone's account.
"""
import base64
import ctypes as C
import json
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import unittest
from tests.test_steam_catalog import Slice
ROOT=Path(__file__).resolve().parent.parent

def package_buffer(package,ids):
 return struct.pack('<I',1)+b'\0'+str(package).encode()+b'\0\0appids\0'+b''.join(b'\x02'+str(i).encode()+b'\0'+struct.pack('<I',id) for i,id in enumerate(ids))+b'\x08\x08\x08'
class PICSFormatTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();out=Path(cls.tmp.name)/'vdf.dylib'
  subprocess.run(['/usr/bin/clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-dynamiclib','-I',str(ROOT/'src'),str(ROOT/'src/steam_wire.c'),str(ROOT/'src/steam_vdf.c'),'-o',str(out)],check=True)
  cls.lib=C.CDLL(str(out));cls.lib.steam_kv_package.argtypes=[Slice,C.c_uint32,C.POINTER(C.c_uint32),C.c_size_t,C.POINTER(C.c_size_t)]
 @classmethod
 def tearDownClass(cls):cls.tmp.cleanup()
 def parse(self,data,package,cap=20000):
  buf=C.create_string_buffer(data);ids=(C.c_uint32*cap)();count=C.c_size_t(777);rc=self.lib.steam_kv_package(Slice(C.cast(buf,C.c_void_p),len(data)),package,ids,cap,C.byref(count));return rc,list(ids[:count.value]) if not rc else count.value
 def test_versioned_PICS_binary_package_matches_independent_Node_parser_for_100_cases(self):
  rng=random.Random(20261024);cases=[]
  for i in range(100):
   package=[0,1,2**32-1][i%3] if i<3 else rng.randrange(2**32);ids=[rng.randrange(1,2**31) for _ in range(rng.randrange(50))];cases.append((package,ids,package_buffer(package,ids)))
  node="const fs=require('fs'),kv=require('./service/node_modules/binarykvparser');const cases=JSON.parse(fs.readFileSync(0,'utf8'));process.stdout.write(JSON.stringify(cases.map(c=>Object.values(kv.parse(Buffer.from(c.data,'base64'))[c.package].appids||{}))));"
  reference=json.loads(subprocess.run(['node','-e',node],input=json.dumps([{'package':p,'data':base64.b64encode(data).decode()} for p,ids,data in cases]),text=True,capture_output=True,check=True,cwd=ROOT).stdout)
  for (p,ids,data),expected in zip(cases,reference):self.assertEqual(expected,ids);self.assertEqual(self.parse(data,p),(0,expected))
 def test_rejects_unknown_or_truncated_version_wrong_root_and_wrong_app_value_type(self):
  good=package_buffer(10,[20,30]);bad_type=good.replace(b'\x020\0',b'\x010\0',1)
  for data,p in [(good[:3],10),(struct.pack('<I',2)+good[4:],10),(good[4:],10),(good,99),(bad_type,10),(good[:-3],10)]:self.assertEqual(self.parse(data,p),(-1,777))
 def test_empty_full_capacity_and_overflow_are_explicit(self):
  self.assertEqual(self.parse(package_buffer(10,[]),10),(0,[]));self.assertEqual(self.parse(package_buffer(10,[20,30]),10,2),(0,[20,30]));self.assertEqual(self.parse(package_buffer(10,[20,30,40]),10,2),(-1,777))
if __name__=='__main__':unittest.main()
