"""Steam CDN client: HTTP/1.1 keep-alive over the production TLS transport against a local fake
CDN (test-only public trust), framing limits, reconnects, interruptions, end-to-end chunk download.
The client runs in an ASan/UBSan harness executable; the managed memory counter must return to 0."""
import hashlib
import json
import os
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

from tests.test_steam_chunk import FIX,STEAMKIT

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps  # noqa: E402

SOURCES=['steam_cdn.c','steam_crypto.c','steam_lzma.c','steam_zstd.c','steam_inflate.c','steam_transport.c',
         'steam_wire.c','memory_budget.c','net_platform.c','tls_platform.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
OK,ERROR,CANCELLED,CERTIFICATE,TIMEOUT,PROTOCOL,LIMIT=0,-1,-2,-3,-5,-6,-7
PATH='/depot/1004/chunk/b4e70afde4693284936da1a67758c897a492e1fc'


def response(status=200,body=b'',headers=None,length=True,reason='OK'):
    h=['HTTP/1.1 %d %s'%(status,reason)]+list(headers or [])
    if length: h.append('Content-Length: %d'%len(body))
    return ('\r\n'.join(h)+'\r\n\r\n').encode()+body


def chunked(body,parts=3,ext=';name=value',trailer='X-Trailer: 1'):
    size=max(1,len(body)//parts);out=b''
    for i in range(0,len(body),size): piece=body[i:i+size];out+=b'%x%s\r\n'%(len(piece),ext.encode())+piece+b'\r\n'
    return out+b'0\r\n'+(trailer.encode()+b'\r\n' if trailer else b'')+b'\r\n'


class FakeCdn:
    """TLS server; handler(server, tls, request, conn_no, req_no) -> False closes the connection."""
    def __init__(self,handler,cert='server'):
        self.handler=handler;self.connections=0;self.requests=[];self.errors=[];self.lock=threading.Lock();self.stop=False
        self.ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);self.ctx.load_cert_chain(ROOT/'.local/service'/f'{cert}.pem',ROOT/'.local/service'/f'{cert}.key')
        # Backlog 32 (was 8): up to 16 fetchers connect at once after a restart; an overflowing queue made the client
        # reconnect and the keep-alive count of test_crash_mid_download_resumes_from_the_journal fail (2026-12-12).
        self.sock=socket.socket();self.sock.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1);self.sock.bind(('127.0.0.1',0));self.sock.listen(32);self.sock.settimeout(0.1)
        self.port=self.sock.getsockname()[1];self.threads=[];self.acceptor=threading.Thread(target=self.accept,daemon=True);self.acceptor.start()

    def accept(self):
        while not self.stop:
            try: conn,_=self.sock.accept()
            except socket.timeout: continue
            except OSError: return
            with self.lock: self.connections+=1;number=self.connections
            t=threading.Thread(target=self.serve,args=(conn,number),daemon=True);t.start();self.threads.append(t)

    def serve(self,conn,number):
        try:
            conn.settimeout(5)
            with conn,self.ctx.wrap_socket(conn,server_side=True) as tls:
                while True:
                    data=b''
                    while not data.endswith(b'\r\n\r\n'):
                        part=tls.recv(1)
                        if not part: return
                        data+=part
                    with self.lock: self.requests.append(data);index=len(self.requests)
                    if self.handler(self,tls,data,number,index) is False: return
        except (OSError,ssl.SSLError): pass
        except Exception as e: self.errors.append(e)

    def close(self):
        self.stop=True;self.acceptor.join(3)
        for t in self.threads: t.join(6)
        self.sock.close();assert not self.errors,self.errors


class CdnTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();work=Path(cls.tmp.name);source,archive=network_deps.build(host=True)
        trust=work/'trust.c'  # public test CA only, compiled into this temporary harness
        trust.write_text('#include <stddef.h>\nstatic const unsigned char pem[]='+json.dumps((ROOT/'config/server-ca.pem').read_text())+';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        cls.exe=work/'cdn_asan'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
                        '-DSTEAM_TRANSPORT_TEST=1','-DSTEAM_CDN_TEST=1','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(trust),str(ROOT/'tests/steam_cdn_harness.c'),*[str(ROOT/'src'/f) for f in SOURCES],str(archive),'-o',str(cls.exe)],check=True)
        cls.work=work

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def run_ops(self,server,*ops,timeouts=(2000,2000,3000),vhost='127.0.0.1'):
        port=server.port if server else 9
        r=subprocess.run([str(self.exe),vhost,str(port),*map(str,timeouts),*ops],capture_output=True,text=True,env=ENV,timeout=120)
        if server: server.close()
        self.assertEqual(r.returncode,0,r.stdout+r.stderr[-6000:])
        lines=[json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1],{'memory_current':0})
        return lines[:-2],lines[-2]

    def test_keep_alive_serves_many_requests_on_one_connection(self):
        bodies={'/depot/1/chunk/%040x'%i:os.urandom(1000*i+1) for i in range(1,7)}
        server=FakeCdn(lambda s,t,req,c,i:t.sendall(response(body=bodies[req.split(b' ')[1].decode()])))
        ops=[('get:1000000:' if i%2 else 'into:1000000:')+p for i,p in enumerate(bodies)]
        results,stats=self.run_ops(server,*ops)
        for r,(p,b) in zip(results,bodies.items()):
            self.assertEqual((r['rc'],r['status'],r['size'],r['sha']),(OK,200,len(b),hashlib.sha1(b).hexdigest()))
        self.assertEqual(stats,{'connections':1,'requests':6,'reconnects':0,'body_bytes':sum(map(len,bodies.values()))})
        self.assertEqual(server.connections,1)
        first=server.requests[0].decode().split('\r\n')
        self.assertEqual(first[0],'GET %s HTTP/1.1'%list(bodies)[0])
        self.assertEqual(sorted(first[1:-2]),sorted(['Host: 127.0.0.1','User-Agent: PS5PCGameLauncher/1','Accept: */*','Accept-Encoding: identity','Connection: keep-alive']))

    def test_chunked_empty_and_no_content_bodies(self):
        body=os.urandom(5000)
        def handler(s,t,req,c,i):
            if i==1: t.sendall(response(body=chunked(body),headers=['Transfer-Encoding: chunked'],length=False))
            elif i==2: t.sendall(response(body=b''))
            elif i==3: t.sendall(response(status=204,length=False,reason='No Content'))
            else: t.sendall(response(body=chunked(body,parts=1,ext='',trailer=''),headers=['Transfer-Encoding: Chunked'],length=False))
        results,stats=self.run_ops(FakeCdn(handler),'get:8000:'+PATH,'get:10:'+PATH,'get:10:'+PATH,'into:5000:'+PATH)
        self.assertEqual([(r['rc'],r['status'],r['size']) for r in results],[(OK,200,5000),(OK,200,0),(OK,204,0),(OK,200,5000)])
        self.assertEqual(results[0]['sha'],hashlib.sha1(body).hexdigest());self.assertEqual(results[1]['null_body'],0)
        self.assertEqual(stats['connections'],1)

    def test_server_closing_an_idle_connection_is_replaced(self):
        def handler(s,t,req,c,i):
            t.sendall(response(body=b'abc'))
            return c!=1  # first connection closed right after its response
        results,stats=self.run_ops(FakeCdn(handler),'get:10:'+PATH,'get:10:'+PATH,'get:10:'+PATH)
        self.assertEqual([r['rc'] for r in results],[OK,OK,OK])
        self.assertEqual(stats['connections'],2)

    def test_reused_connection_closed_before_the_answer_is_retried_once(self):
        def handler(s,t,req,c,i):
            if c==1 and i==2: return False  # request read, connection dropped without a response
            t.sendall(response(body=b'xyz'))
        server=FakeCdn(handler)
        results,stats=self.run_ops(server,'get:10:'+PATH,'get:10:'+PATH)
        self.assertEqual([(r['rc'],r['sha']) for r in results],[(OK,hashlib.sha1(b'xyz').hexdigest())]*2)
        self.assertEqual((stats['connections'],stats['reconnects'],server.connections),(2,1,2))

    def test_fresh_connection_closed_before_the_answer_is_not_retried(self):
        server=FakeCdn(lambda s,t,req,c,i:False)
        results,stats=self.run_ops(server,'get:10:'+PATH)
        self.assertEqual((results[0]['rc'],results[0]['status'],results[0]['null_body']),(ERROR,0,1))
        self.assertEqual((stats['connections'],stats['reconnects'],server.connections),(1,0,1))

    def test_close_in_the_middle_of_a_body_fails_and_the_next_request_reconnects(self):
        def handler(s,t,req,c,i):
            if i==1: t.sendall(response(body=b'x'*1000)[:-500]);return False
            if i==2: t.sendall(b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n10\r\nabc');return False
            t.sendall(response(body=b'ok'))
        results,stats=self.run_ops(FakeCdn(handler),'get:2000:'+PATH,'into:2000:'+PATH,'get:2000:'+PATH)
        self.assertEqual([r['rc'] for r in results],[ERROR,ERROR,OK])
        self.assertEqual(results[0]['null_body'],1);self.assertEqual(stats['connections'],3)

    def test_error_statuses_are_reported_and_small_error_bodies_keep_the_connection(self):
        def handler(s,t,req,c,i):
            if i==1: t.sendall(response(status=404,body=b'not found here',reason='Not Found'))
            elif i==2: t.sendall(response(status=503,body=b'',headers=['Retry-After: 7'],reason='Busy'))
            elif i==3: t.sendall(response(status=429,body=chunked(b'slow down'),headers=['Transfer-Encoding: chunked','Retry-After: 99999'],length=False))
            elif i==4: t.sendall(response(status=500,body=b'e'*100000,reason='Error'))
            elif i==5: t.sendall(response(status=403,body=b'',length=False,reason='Forbidden'));return False
            else: t.sendall(response(body=b'fine'))
        results,stats=self.run_ops(FakeCdn(handler),*['get:100:'+PATH]*6)
        self.assertEqual([(r['rc'],r['status'],r['size'],r['null_body']) for r in results],
                         [(OK,404,0,1),(OK,503,0,1),(OK,429,0,1),(OK,500,0,1),(OK,403,0,1),(OK,200,4,0)])
        self.assertEqual([r['retry_after'] for r in results],[0,7,3600,0,0,0])
        self.assertEqual(stats['connections'],3)  # dropped after the large 500 body and after 403 without framing

    def test_framing_violations_are_rejected(self):
        bad=[
         (b'HTTP/1.1 200 OK\r\n\r\nbody',PROTOCOL),                                             # no Content-Length / chunked
         (b'HTTP/1.1 200 OK\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nContent-Length: 4\r\nContent-Length: 5\r\n\r\nbody',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: 4\r\n\r\nbody',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nContent-Length: 4x\r\n\r\nbody',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nContent-Length: 99999999999999999999999\r\n\r\n',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nX-A: 1\r\n folded\r\nContent-Length: 4\r\n\r\nbody',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nBad Header: 1\r\nContent-Length: 4\r\n\r\nbody',PROTOCOL),
         (b'HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nbody',PROTOCOL),
         (b'HTTP/2.0 200 OK\r\nContent-Length: 4\r\n\r\nbody',PROTOCOL),
         (b'HTTP/1.1 2000 OK\r\nContent-Length: 4\r\n\r\nbody',PROTOCOL),
         (b'ICY 200 OK\r\nContent-Length: 4\r\n\r\nbody',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nX-Nul: a\x00b\r\nContent-Length: 4\r\n\r\nbody',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\nab\r\n0\r\n\r\n',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nabXX0\r\n\r\n',PROTOCOL),
         (b'HTTP/1.1 200 OK\r\nX-Big: '+b'a'*9000+b'\r\n\r\n',LIMIT),
         (b'HTTP/1.1 200 OK\r\n'+b''.join(b'X-%d: 1\r\n'%i for i in range(70))+b'Content-Length: 0\r\n\r\n',LIMIT),
        ]
        def handler(s,t,req,c,i):t.sendall(bad[i-1][0]);return False
        results,stats=self.run_ops(FakeCdn(handler),*['get:100:'+PATH]*len(bad))
        self.assertEqual([r['rc'] for r in results],[rc for _,rc in bad])
        for r in results: self.assertEqual((r['status'],r['size'],r['null_body']),(0,0,1))
        self.assertEqual(stats['connections'],len(bad))

    def test_body_limits_are_enforced_before_reading(self):
        def handler(s,t,req,c,i):
            n=int(req.split(b' ')[1].rsplit(b'/',1)[1][-2:],16)
            if i==5: t.sendall(response(body=chunked(b'q'*n),headers=['Transfer-Encoding: chunked'],length=False))
            else: t.sendall(response(body=b'q'*n))
        paths=['/depot/7/chunk/%040x'%n for n in (10,11,11,10,11)]
        results,_=self.run_ops(FakeCdn(handler),'get:10:'+paths[0],'get:10:'+paths[1],'into:10:'+paths[2],'into:10:'+paths[3],'get:10:'+paths[4])
        self.assertEqual([(r['rc'],r['size']) for r in results],[(OK,10),(LIMIT,0),(LIMIT,0),(OK,10),(LIMIT,0)])

    def test_header_and_body_timeouts(self):
        def handler(s,t,req,c,i):
            if i==1: time.sleep(1.2);return False
            if i==2: t.sendall(b'HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nabc');time.sleep(1.2);return False
            t.sendall(response(body=b'ok'))
        results,_=self.run_ops(FakeCdn(handler),'get:200:'+PATH,'get:200:'+PATH,'get:200:'+PATH,timeouts=(2000,300,300))
        self.assertEqual([r['rc'] for r in results],[TIMEOUT,TIMEOUT,OK])
        self.assertLess(results[0]['ms'],1000);self.assertLess(results[1]['ms'],1000)

    def test_cancellation_before_and_during_a_request(self):
        def handler(s,t,req,c,i):
            if i==1: time.sleep(1.0);return False
            t.sendall(response(body=b'ok'))
        results,stats=self.run_ops(FakeCdn(handler),'cancel:150','get:10:'+PATH,'cancel:0','get:10:'+PATH,'reset','get:10:'+PATH)
        self.assertEqual([r['rc'] for r in results],[CANCELLED,CANCELLED,OK])
        self.assertLess(results[0]['ms'],900);self.assertEqual(stats['requests'],2)  # pre-cancelled request never starts

    def test_untrusted_certificate_is_refused(self):
        server=FakeCdn(lambda s,t,req,c,i:t.sendall(response(body=b'x')),cert='untrusted')
        results,stats=self.run_ops(server,'get:10:'+PATH)
        self.assertEqual(results[0]['rc'],CERTIFICATE);self.assertEqual(server.requests,[])

    def test_paths_requests_and_server_validation(self):
        results,stats=self.run_ops(None,'paths','get:10:/manifest/1','get:10:/depot/1/chunk/a b','get:10:/depot/1/chunk/a\r\nX: y',
                                   'get:0:'+PATH,'get:10:/depot/','create::','create:Cache1-FRA1.SteamContent.com:','create:bad_host:',
                                   'create:cache.example:'+'a'*130,'create:x:-bad.example','create:bad host:good.example')
        p=results[0]
        self.assertEqual((p['manifest'],p['manifest_rc']),('/depot/440/manifest/1118032470228587934/5/18446744073709551615',0))
        self.assertEqual((p['plain'],p['plain_rc']),('/depot/440/manifest/1118032470228587934/5',0))
        self.assertEqual((p['chunk'],p['chunk_rc']),('/depot/4294967295/chunk/010e1b2835424f5c697683909daab7c4d1deebf8',0))
        self.assertEqual((p['short_rc'],p['short_errno'],p['short']),(-1,1,''));self.assertEqual(p['invalid'],[-1,-1,-1])
        self.assertEqual([r['rc'] for r in results[1:6]],[PROTOCOL]*5)
        self.assertEqual([r['created'] for r in results[6:]],[0,1,0,0,0,1])
        self.assertEqual((stats['connections'],stats['requests']),(0,0))

    def test_vhost_is_used_for_tls_name_and_host_header(self):
        server=FakeCdn(lambda s,t,req,c,i:t.sendall(response(body=b'x')))
        results,_=self.run_ops(server,'get:10:'+PATH,vhost='127.0.0.1')
        self.assertIn(b'\r\nHost: 127.0.0.1\r\n',server.requests[0]);self.assertEqual(results[0]['rc'],OK)

    def test_cdn_auth_token_query_is_sent_verbatim(self):
        """Verifier: research section 3.1 - WP-D appends ?<cdn_auth_token> to the path after a 403."""
        token='?token=exp%3D1761400000~acl%3D%2Fdepot%2F1004%2F*~hmac%3Dabcdef0123456789'
        server=FakeCdn(lambda s,t,req,c,i:t.sendall(response(body=b'tok')))
        results,_=self.run_ops(server,'get:10:'+PATH+token)
        self.assertEqual((results[0]['rc'],results[0]['status']),(OK,200))
        self.assertEqual(server.requests[0].split(b'\r\n')[0],('GET %s%s HTTP/1.1'%(PATH,token)).encode())

    def test_end_to_end_chunk_download_and_corrupt_copy(self):
        name,key,checksum,comp,orig,_=STEAMKIT[3];data=(FIX/name).read_bytes();sha=bytes.fromhex(name.split('_chunk_')[1][:40])
        case=self.work/'e2e.case';case.write_bytes(bytes.fromhex(key)+sha+struct.pack('<III',checksum,orig,comp)+data)
        bad=bytearray(data);bad[len(bad)//2]^=0x55
        def handler(s,t,req,c,i):t.sendall(response(body=data if i!=2 else bytes(bad)))
        results,stats=self.run_ops(FakeCdn(handler),'chunk:%s:%s'%(case,PATH),'chunk:%s:%s'%(case,PATH),'chunk:%s:%s'%(case,PATH))
        self.assertEqual([(r['rc'],r['status'],r['chunk']) for r in results],[(OK,200,0),(OK,200,PROTOCOL),(OK,200,0)])
        self.assertEqual(results[0]['sha'],sha.hex());self.assertEqual(stats['connections'],1)


if __name__=='__main__':
    unittest.main()
