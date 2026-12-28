import ctypes as C
import gzip
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from tests.test_steam_catalog import v,b,Slice,Stats
ROOT=Path(__file__).resolve().parent.parent
def packet(kind,body,header=b''):return struct.pack('<II',kind|0x80000000,len(header))+header+body
def legacy(kind,body):return struct.pack('<IBHQQBQI',kind,36,2,2**64-1,2**64-1,239,0,0)+body
def multi(messages):
 raw=b''.join(struct.pack('<I',len(x))+x for x in messages);return packet(1,v(1,len(raw))+b(2,gzip.compress(raw,mtime=0)))
class CMTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();out=Path(cls.tmp.name)/'cm.dylib';subprocess.run(['/usr/bin/clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-dynamiclib','-I',str(ROOT/'src'),*[str(ROOT/p) for p in ['tests/steam_cm_fake.c','src/steam_cm.c','src/steam_wire.c','src/steam_inflate.c','src/memory_budget.c','src/contract_json.c']],'-o',str(out)],check=True)
  l=cls.lib=C.CDLL(str(out));l.steam_cm_create.argtypes=[C.POINTER(C.c_int),C.c_void_p,C.c_void_p];l.steam_cm_create.restype=C.c_void_p;l.steam_cm_connect.argtypes=[C.c_void_p];l.steam_cm_poll.argtypes=[C.c_void_p];l.steam_cm_destroy.argtypes=[C.c_void_p];l.cm_fake_queue.argtypes=[C.c_void_p,C.c_size_t];l.steam_cm_request.argtypes=[C.c_void_p,C.c_uint,Slice,C.c_char_p,C.c_uint,C.POINTER(Slice),C.POINTER(C.c_int)]
 @classmethod
 def tearDownClass(cls):cls.tmp.cleanup()
 def setUp(self):self.lib.cm_fake_reset();self.cancel=C.c_int();self.cm=self.lib.steam_cm_create(C.byref(self.cancel),None,None);self.assertEqual(self.lib.steam_cm_connect(self.cm),0);self.assertEqual(C.c_uint.in_dll(self.lib,'cm_fake_port').value,27023)
 def tearDown(self):self.lib.steam_cm_destroy(self.cm);self.lib.cm_fake_reset();s=Stats();self.lib.memory_stats(C.byref(s));self.assertEqual(s.current,0)
 def queue(self,data):self.lib.cm_fake_queue(data,len(data))
 def test_legacy_binary_notifications_in_compressed_multi_do_not_block_protobuf_job(self):
  header=bytes([89])+struct.pack('<Q',2);self.queue(multi([legacy(782,b'\0'*4),packet(850,b'\0'*8),packet(8906,b(3,v(1,20)+v(2,123)),header)]));reply=Slice();result=C.c_int();self.assertEqual(self.lib.steam_cm_request(self.cm,8905,Slice(None,0),None,100,C.byref(reply),C.byref(result)),0);self.assertEqual(C.string_at(reply.data,reply.size),b(3,v(1,20)+v(2,123)))
 def test_family_timeout_discards_stream_and_new_cm_accepts_jobs(self):
  l=self.lib;l.steam_cm_broken.argtypes=[C.c_void_p]
  def request():return l.steam_cm_request(self.cm,151,Slice(None,0),b'FamilyGroups.GetFamilyGroupForUser#1',10000,C.byref(Slice()),C.byref(C.c_int()))
  self.assertEqual(request(),-5);self.assertEqual(l.steam_cm_broken(self.cm),1)
  l.steam_cm_destroy(self.cm)
  self.cm=l.steam_cm_create(C.byref(self.cancel),None,None)
  self.assertEqual(l.steam_cm_connect(self.cm),0)
  self.queue(packet(147,v(2,1),bytes([89])+struct.pack('<Q',2)+v(13,1)))
  self.assertEqual(request(),0);self.assertEqual(l.steam_cm_broken(self.cm),0)
 def test_unified_result_cannot_wrap_to_success(self):
  header=bytes([89])+struct.pack('<Q',2)+v(13,(1<<32)+1)
  self.queue(packet(147,v(1,1),header));reply=Slice();result=C.c_int()
  self.assertEqual(self.lib.steam_cm_request(self.cm,151,Slice(None,0),b'FamilyGroups.GetFamilyGroupForUser#1',100,C.byref(reply),C.byref(result)),-6)
 def test_non_protobuf_downgrade_of_required_authentication_message_is_rejected(self):self.queue(legacy(751,b'\0'*4));self.assertEqual(self.lib.steam_cm_poll(self.cm),-6)
 def test_bad_legacy_header_and_bad_protobuf_header_fail_closed(self):
  data=bytearray(legacy(782,b'\0'*4));data[23]=0;self.queue(bytes(data));self.assertEqual(self.lib.steam_cm_poll(self.cm),-6);self.queue(packet(850,b'\0'*4,b'\0'));self.assertEqual(self.lib.steam_cm_poll(self.cm),-6)
if __name__=='__main__':unittest.main()
