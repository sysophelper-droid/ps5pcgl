"""Production TLS/framing against local TLS peers with test-only public trust."""
import base64
import ctypes as C
import hashlib
import json
from pathlib import Path
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from tests.test_steam_catalog import Stats
ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps
class Peer:
 def __init__(self,handler,cert='server'):
  self.sock=socket.socket();self.sock.bind(('127.0.0.1',0));self.sock.listen();self.sock.settimeout(3);self.port=self.sock.getsockname()[1];self.error=None
  self.ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);self.ctx.load_cert_chain(ROOT/'.local/service'/f'{cert}.pem',ROOT/'.local/service'/f'{cert}.key')
  def run():
   try:
    conn,_=self.sock.accept();conn.settimeout(2)
    with conn,self.ctx.wrap_socket(conn,server_side=True) as tls:handler(tls)
   except (OSError,ssl.SSLError):pass
   except Exception as e:self.error=e
   finally:self.sock.close()
  self.thread=threading.Thread(target=run,daemon=True);self.thread.start()
 def close(self):self.thread.join(4);self.sock.close();assert not self.thread.is_alive();assert self.error is None,self.error

def headers(tls):
 data=b''
 while not data.endswith(b'\r\n\r\n'):
  part=tls.recv(1)
  if not part:raise OSError('EOF')
  data+=part
 return data

def upgrade(tls,bad=False):
 request=headers(tls);key=[line.split(b': ',1)[1] for line in request.split(b'\r\n') if line.startswith(b'Sec-WebSocket-Key: ')][0]
 accept=base64.b64encode(hashlib.sha1(key+b'258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest())
 tls.sendall(b'HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Accept: '+(b'bad' if bad else accept)+b'\r\n\r\n')
def exact(tls,n):
 data=b''
 while len(data)<n:
  part=tls.recv(n-len(data))
  if not part:raise OSError('EOF')
  data+=part
 return data
class NativeTransportTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();work=Path(cls.tmp.name);source,archive=network_deps.build(host=True)
  # Root is public trust data. It exists only in this temporary test library.
  helper=work/'trust.c';helper.write_text('#include <stddef.h>\nstatic const unsigned char pem[]='+json.dumps((ROOT/'config/server-ca.pem').read_text())+';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
  out=work/'transport.dylib';subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-dynamiclib','-DSTEAM_TRANSPORT_TEST=1','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',str(helper),*[str(ROOT/'src'/f) for f in ['steam_transport.c','steam_wire.c','memory_budget.c','net_platform.c','tls_platform.c']],str(archive),'-o',str(out)],check=True)
  l=cls.lib=C.CDLL(str(out));l.steam_tls_create.argtypes=[C.POINTER(C.c_int)];l.steam_tls_create.restype=C.c_void_p;l.np_milliseconds.restype=C.c_uint64;l.steam_tls_open.argtypes=[C.c_void_p,C.c_char_p,C.c_uint,C.c_uint64];l.steam_tls_destroy.argtypes=[C.c_void_p];l.steam_ws_upgrade.argtypes=[C.c_void_p,C.c_char_p,C.c_uint,C.c_uint64];l.steam_ws_receive.argtypes=[C.c_void_p,C.POINTER(C.c_void_p),C.POINTER(C.c_size_t),C.c_uint64];l.steam_ws_send.argtypes=[C.c_void_p,C.c_uint,C.c_void_p,C.c_size_t,C.c_uint64];l.steam_test_http_get.argtypes=[C.c_char_p,C.c_uint,C.c_char_p,C.c_size_t,C.POINTER(C.c_int),C.POINTER(C.c_void_p),C.POINTER(C.c_size_t),C.POINTER(C.c_int)];l.memory_free.argtypes=[C.c_void_p]
 @classmethod
 def tearDownClass(cls):cls.tmp.cleanup()
 def setUp(self):self.cancel=C.c_int(0);self.tls=self.lib.steam_tls_create(C.byref(self.cancel))
 def tearDown(self):
  self.lib.steam_tls_destroy(self.tls);s=Stats();self.lib.memory_stats(C.byref(s));self.assertEqual(s.current,0)
 def deadline(self,ms=2000):return self.lib.np_milliseconds()+ms
 def connect(self,peer):return self.lib.steam_tls_open(self.tls,b'127.0.0.1',peer.port,self.deadline())
 def receive(self):
  out=C.c_void_p();size=C.c_size_t();rc=self.lib.steam_ws_receive(self.tls,C.byref(out),C.byref(size),self.deadline());data=C.string_at(out,size.value) if out else b'';self.lib.memory_free(out);return rc,data
 def test_TLS_trust_is_required_and_cancelled_connection_fails_promptly(self):
  peer=Peer(lambda t:None,cert='untrusted');self.assertEqual(self.connect(peer),-3);peer.close();self.cancel.value=1;self.assertEqual(self.lib.steam_tls_open(self.tls,b'127.0.0.1',1,self.deadline()),-2)
 def test_refused_TCP_connection_fails_promptly_instead_of_waiting_for_the_deadline(self):
  probe=socket.socket();probe.bind(('127.0.0.1',0));port=probe.getsockname()[1];probe.close()
  start=time.monotonic();rc=self.lib.steam_tls_open(self.tls,b'127.0.0.1',port,self.deadline(5000));elapsed=time.monotonic()-start
  self.assertEqual(rc,-1);self.assertLess(elapsed,1.0)
 def test_websocket_fragmentation_with_ping_returns_complete_binary_and_masked_pong(self):
  received=[]
  def handler(t):
   upgrade(t);t.sendall(b'\x02\x02ab\x89\x01!\x80\x02cd');h=exact(t,2);self.assertEqual(h,b'\x8a\x81');mask=exact(t,4);received.append(bytes([exact(t,1)[0]^mask[0]]))
  peer=Peer(handler);self.assertEqual(self.connect(peer),0);self.assertEqual(self.lib.steam_ws_upgrade(self.tls,b'127.0.0.1',peer.port,self.deadline()),0);self.assertEqual(self.receive(),(0,b'abcd'));peer.close();self.assertEqual(received,[b'!'])
 def test_bad_upgrade_nonce_is_rejected(self):
  peer=Peer(lambda t:upgrade(t,True));self.assertEqual(self.connect(peer),0);self.assertEqual(self.lib.steam_ws_upgrade(self.tls,b'127.0.0.1',peer.port,self.deadline()),-6);peer.close()
 def test_masked_reserved_noncanonical_and_oversized_frames_are_rejected(self):
  for frame in [b'\x82\x80',b'\xc2\x00',b'\x82\x7e\0\1',b'\x82\x7f'+struct.pack('>Q',8*1024*1024+1),b'\x01\0',b'\x09\0']:
   # Use a separate TLS object per independent stream.
   self.lib.steam_tls_destroy(self.tls);self.tls=self.lib.steam_tls_create(C.byref(self.cancel));peer=Peer(lambda t:(upgrade(t),t.sendall(frame)));self.assertEqual(self.connect(peer),0);self.assertEqual(self.lib.steam_ws_upgrade(self.tls,b'127.0.0.1',peer.port,self.deadline()),0);self.assertEqual(self.receive(),(-6,b''));peer.close()
 def test_client_binary_frames_are_masked_across_extended_lengths(self):
  for length in [0,125,126,65536]:
   received=[];payload=bytes(i%251 for i in range(length))
   def handler(t):
    upgrade(t);h=exact(t,2);self.assertEqual(h[0],0x82);self.assertTrue(h[1]&128);n=h[1]&127
    if n==126:n=struct.unpack('>H',exact(t,2))[0]
    elif n==127:n=struct.unpack('>Q',exact(t,8))[0]
    mask=exact(t,4);raw=exact(t,n);received.append(bytes(v^mask[i%4] for i,v in enumerate(raw)))
   self.lib.steam_tls_destroy(self.tls);self.tls=self.lib.steam_tls_create(C.byref(self.cancel));peer=Peer(handler);self.assertEqual(self.connect(peer),0);self.assertEqual(self.lib.steam_ws_upgrade(self.tls,b'127.0.0.1',peer.port,self.deadline()),0);self.assertEqual(self.lib.steam_ws_send(self.tls,2,payload,len(payload),self.deadline()),0);peer.close();self.assertEqual(received,[payload])
 def test_http_chunks_and_bounded_framing(self):
  for response,good in [(b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nab\r\n2\r\ncd\r\n0\r\n\r\n',True),(b'HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nabcd',True),(b'HTTP/1.1 200 OK\r\nContent-Length: 4\r\nContent-Length: 4\r\n\r\nabcd',False),(b'HTTP/1.1 200 OK\r\nContent-Length: 99999\r\n\r\n',False),(b'HTTP/1.1 200 OK\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n',False)]:
   peer=Peer(lambda t:(headers(t),t.sendall(response)));out=C.c_void_p();n=C.c_size_t();status=C.c_int();rc=self.lib.steam_test_http_get(b'127.0.0.1',peer.port,b'/',8,C.byref(self.cancel),C.byref(out),C.byref(n),C.byref(status));self.assertEqual(rc==0,good)
   if good:self.assertEqual((status.value,C.string_at(out,n.value)),(200,b'abcd'))
   else:self.assertFalse(out)
   self.lib.memory_free(out);peer.close()
if __name__=='__main__':unittest.main()
