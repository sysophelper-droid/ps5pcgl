"""SteamGridDB client (src/steamgriddb.c): pure parser/validators, private key store and the live protocol against
a local fake TLS SteamGridDB (throwaway CA + leaf for the pinned hosts, injected as test-only trust; connections are
redirected to 127.0.0.1 while SNI and hostname verification keep the pinned names). The C runs in an ASan/UBSan
harness executable; the managed memory counter must return to 0 after every operation."""
import json
import os
from pathlib import Path
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zlib

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps  # noqa: E402

SOURCES=['steamgriddb.c','sgdb_match.c','steam_transport.c','steam_wire.c','memory_budget.c','net_platform.c','tls_platform.c',
         'private_store.c','settings_platform.c','contract_json.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
OK,ERROR,CANCELLED,CERTIFICATE,PROTOCOL,LIMIT,NOT_FOUND,E_KEY,E_RESPONSE=0,-1,-2,-3,-6,-7,-8,-20,-21
KEY='0123456789abcdef0123456789ABCDEF'
QUERY='?dimensions=600x900,342x482,660x930&types=static&mimes=image/png,image/jpeg&nsfw=false&humor=false'
H1,H2,H3='fe80a3e914e35e5ba0157e1a85a3d14f','0123456789abcdef0123456789abcdef','ffffffffffffffffffffffffffffffff'


def grid_url(h=H1,ext='jpg',kind='grid'):return 'https://cdn2.steamgriddb.com/%s/%s.%s'%(kind,h,ext)


def entry(**over):
    e={'id':318178,'score':0,'style':'alternate','width':600,'height':900,'nsfw':False,'humor':False,'notes':None,
       'language':'en','url':grid_url(),'thumb':grid_url(kind='thumb'),'lock':False,'epilepsy':False,'upvotes':0,
       'downvotes':0,'mime':'image/jpeg','author':{'name':'x','steam64':'1','avatar':'https://x/a.jpg'}}
    e.update(over);return {k:v for k,v in e.items() if v is not Ellipsis}


def listing(entries,success=True):
    # The real API escapes '/' as '\/'; the parser must accept it.
    return json.dumps({'success':success,'data':entries}).replace('/','\\/').encode()


def response(status=200,body=b'',headers=(),length=True,reason='OK'):
    h=['HTTP/1.1 %d %s'%(status,reason)]+list(headers)
    if length:h.append('Content-Length: %d'%len(body))
    return ('\r\n'.join(h)+'\r\n\r\n').encode()+body


def png_bytes(animated=False,truncated=False):
    def chunk(t,d):return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d))
    out=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',1,1,8,0,0,0,0))
    if animated:out+=chunk(b'acTL',struct.pack('>II',2,0))
    idat=chunk(b'IDAT',zlib.compress(b'\0\0'))
    return out+(idat[:6] if truncated else idat+chunk(b'IEND',b''))


JPEG=b'\xff\xd8\xff\xe0\x00\x10JFIF\x00'+bytes(range(200))+b'\xff\xd9'


def read_request(tls):
    data=b''
    while not data.endswith(b'\r\n\r\n'):
        part=tls.recv(1)
        if not part:raise OSError('EOF')
        data+=part
        if len(data)>16384:raise OSError('request too long')
    return data


class FakeSgdb:
    """Sequential TLS connections on 127.0.0.1; each uses the next handler(tls, request) and is then closed."""
    def __init__(self,certs,handlers,leaf='leaf'):
        self.sock=socket.socket();self.sock.bind(('127.0.0.1',0));self.sock.listen(8);self.sock.settimeout(0.2)
        self.port=self.sock.getsockname()[1];self.requests=[];self.sni=[];self.errors=[];self.handlers=list(handlers);self.stop=False
        self.ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);self.ctx.load_cert_chain(certs/(leaf+'.pem'),certs/(leaf+'.key'))
        self.ctx.sni_callback=lambda s,name,c:self.sni.append(name)
        self.thread=threading.Thread(target=self.run,daemon=True);self.thread.start()

    def run(self):
        while self.handlers and not self.stop:
            try:conn,_=self.sock.accept()
            except socket.timeout:continue
            except OSError:return
            handler=self.handlers.pop(0)
            try:
                conn.settimeout(5)
                with conn,self.ctx.wrap_socket(conn,server_side=True) as tls:
                    request=read_request(tls);self.requests.append(request);handler(tls,request)
            except (OSError,ssl.SSLError):pass
            except Exception as e:self.errors.append(e)

    def close(self):
        self.stop=True;self.thread.join(8);self.sock.close();assert not self.thread.is_alive();assert not self.errors,self.errors


def reply(data):return lambda tls,req:tls.sendall(data)


def make_certs(work):
    openssl=shutil.which('openssl') or '/usr/bin/openssl'
    def run(*a):subprocess.run([openssl,*a],check=True,capture_output=True,cwd=work)
    run('ecparam','-name','prime256v1','-genkey','-noout','-out','ca.key')
    (work/'ca.ext').write_text('basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n')
    run('req','-new','-key','ca.key','-subj','/CN=PS5Steam SteamGridDB test CA','-out','ca.csr')
    run('x509','-req','-in','ca.csr','-signkey','ca.key','-days','30','-sha256','-extfile','ca.ext','-out','ca.pem')
    for name,sans in [('leaf','DNS:www.steamgriddb.com,DNS:cdn2.steamgriddb.com'),('wrong','DNS:www.example.org,DNS:steamgriddb.com')]:
        run('ecparam','-name','prime256v1','-genkey','-noout','-out',name+'.key')
        (work/(name+'.ext')).write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName='+sans+'\n')
        run('req','-new','-key',name+'.key','-subj','/CN='+sans.split(',')[0][4:],'-out',name+'.csr')
        run('x509','-req','-in',name+'.csr','-CA','ca.pem','-CAkey','ca.key','-set_serial',str(1000+len(name)),'-days','30','-sha256','-extfile',name+'.ext','-out',name+'.pem')


class SteamGridDbTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();work=cls.work=Path(cls.tmp.name);source,archive=network_deps.build(host=True)
        cls.certs=work/'certs';cls.certs.mkdir();make_certs(cls.certs)
        trust=work/'trust.c'  # throwaway test CA only, compiled into this temporary harness
        trust.write_text('#include <stddef.h>\nstatic const unsigned char pem[]='+json.dumps((cls.certs/'ca.pem').read_text())+';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        cls.exe=work/'sgdb_asan'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
                        '-DSTEAM_TRANSPORT_TEST=1','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(trust),str(ROOT/'tests/steamgriddb_harness.c'),*[str(ROOT/'src'/f) for f in SOURCES],str(archive),'-o',str(cls.exe)],check=True)

    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()

    def harness(self,*ops,server=None,port=None):
        if server or port:ops=('connect',str(server.port if server else port),*ops)
        r=subprocess.run([str(self.exe),*map(str,ops)],capture_output=True,text=True,env=ENV,timeout=120)
        if server:server.close()
        self.assertEqual(r.returncode,0,r.stdout+r.stderr[-6000:])
        lines=[json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1],{'memory_current':0})
        for line in lines[:-1]:
            if 'mem' in line:self.assertEqual(line['mem'],0,line)
        return [x for x in lines[:-1] if x['op'] not in ('connect','cancel','reset','cancelafter','nullcancel')]

    def parse(self,body,capacity=24):
        path=self.work/('listing%d.json'%time.monotonic_ns());path.write_bytes(body)
        return self.harness('parse',path,capacity)[0]

    def server(self,*handlers,leaf='leaf'):return FakeSgdb(self.certs,handlers,leaf)

    def closed_port(self):
        s=socket.socket();s.bind(('127.0.0.1',0));port=s.getsockname()[1];s.close();return port

    # ---- pure parser ----
    def test_parser_keeps_valid_static_portrait_entries_with_unescaped_urls(self):
        r=self.parse(listing([entry(),entry(id=2,mime='image/png',url=grid_url(H2,'png'),thumb=grid_url(H2,'png','thumb'),width=342,height=482),
                              entry(id=3,url=grid_url(H3,'jpeg'),width=660,height=930)]))
        self.assertEqual((r['rc'],r['count']),(OK,3))
        self.assertEqual(r['grids'][0],{'id':318178,'score':0,'width':600,'height':900,'png':0,'url':grid_url(),'thumb':grid_url(kind='thumb')})
        self.assertEqual([(g['id'],g['png']) for g in r['grids']],[(318178,0),(2,1),(3,0)])
        self.assertEqual(r['grids'][2]['url'],grid_url(H3,'jpeg'))

    def test_parser_filters_unsafe_and_foreign_entries(self):
        bad=[entry(mime='image/webp',url=grid_url(ext='webp')),entry(mime='image/webp'),entry(animated=True),entry(animated=1),
             entry(nsfw=True),entry(humor=True),entry(epilepsy=True),entry(nsfw=Ellipsis),entry(humor=Ellipsis),entry(epilepsy=Ellipsis),entry(nsfw=0),
             entry(mime='image/gif'),entry(mime=Ellipsis),entry(mime='IMAGE/JPEG'),entry(mime='image/png'),entry(mime='image/jpeg',url=grid_url(ext='png')),
             entry(url='https://cdn2.steamgriddb.com.evil.org/grid/%s.jpg'%H1),entry(url='https://cdn.steamgriddb.com/grid/%s.jpg'%H1),
             entry(url='https://www.steamgriddb.com/grid/%s.jpg'%H1),entry(url='http://cdn2.steamgriddb.com/grid/%s.jpg'%H1),
             entry(url='https://cdn2.steamgriddb.com/thumb/%s.jpg'%H1),entry(url='https://cdn2.steamgriddb.com/hero/%s.jpg'%H1),
             entry(url='https://cdn2.steamgriddb.com/grid/%s.jpg'%('g'*32)),entry(url='https://cdn2.steamgriddb.com/grid/%s.jpg'%H1.upper()),
             entry(url='https://cdn2.steamgriddb.com/grid/../%s.jpg'%H1[:29]),entry(url=grid_url()+'?x=1'),entry(url=grid_url()+'#f'),
             entry(url='https://u@cdn2.steamgriddb.com/grid/%s.jpg'%H1),entry(url='https://cdn2.steamgriddb.com:443/grid/%s.jpg'%H1),
             entry(url=Ellipsis),entry(url=None),entry(url=7),entry(thumb=Ellipsis),entry(thumb=grid_url()),entry(thumb=grid_url(kind='thumb',ext='webm')),
             entry(width=900,height=600),entry(width=99,height=150),entry(width=600,height=4001),entry(width=600.5),entry(width='600'),entry(height=Ellipsis),
             entry(id=0),entry(id=-5),entry(id=4294967296),entry(id=1.5),entry(id='318178'),entry(id=Ellipsis),'string',7,None,[entry()]]
        r=self.parse(listing(bad+[entry(id=77)]))
        self.assertEqual((r['rc'],r['count'],[g['id'] for g in r['grids']]),(OK,1,[77]))

    def test_parser_accepts_square_and_boundary_sizes_and_drops_duplicate_ids(self):
        r=self.parse(listing([entry(id=1,width=512,height=512),entry(id=2,width=100,height=4000),entry(id=1,width=600,height=900),entry(id=4294967295)]))
        self.assertEqual([g['id'] for g in r['grids']],[1,2,4294967295])

    def test_parser_caps_entries_at_capacity_and_global_maximum(self):
        many=[entry(id=i+1) for i in range(40)]
        self.assertEqual([g['id'] for g in self.parse(listing(many),5)['grids']],[1,2,3,4,5])
        r=self.parse(listing(many),64);self.assertEqual((r['count'],r['grids'][-1]['id']),(24,24))
        r=self.parse(listing(many),0);self.assertEqual((r['rc'],r['count']),(OK,0))

    def test_parser_rejects_malformed_and_unsuccessful_documents(self):
        for body in [listing([entry()],success=False),b'{"success":"true","data":[]}',b'{"data":[]}',b'{"success":true}',b'{"success":true,"data":{}}',
                     b'{"success":true,"data":null}',b'[]',b'true',b'{"success":true,"data":[]',b'{"success":true,"data":[]} x',b'not json',b'',
                     b'{"success":true,"data":[]}\0',b'\xff\xfe']:
            r=self.parse(body);self.assertEqual((r['rc'],r['count']),(E_RESPONSE,0),body)
        self.assertEqual(self.parse(b' {"success":true,"data":[]}\r\n ')['rc'],OK)
        self.assertEqual(self.parse(b'{"success":true,"data":[]'+b' '*(512*1024))['rc'],E_RESPONSE)

    def test_parser_survives_huge_numbers_and_deep_nesting(self):
        body=listing([entry(id=123456789),entry(id=1,width=1e308,height=1e308),entry(id=2,score=1e308,upvotes=-1e308),entry(id=3,width=-1e308)])
        r=self.parse(body.replace(b'"id": 123456789',b'"id": 1e999'));self.assertEqual([g['id'] for g in r['grids']],[2])
        r=self.parse(b'{"success":true,"data":[{"id":5,"author":'+b'['*5000+b']'*5000+b'}]}');self.assertEqual(r['rc'],E_RESPONSE)
        r=self.parse(b'{"success":true,"data":[{"id":99999999999999999999999999999999999}]}');self.assertEqual((r['rc'],r['count']),(OK,0))

    # ---- validators ----
    def test_url_validator_pins_host_path_and_name(self):
        good=[(0,grid_url()),(0,grid_url(ext='png')),(0,grid_url(ext='jpeg')),(1,grid_url(kind='thumb')),(1,grid_url(kind='thumb',ext='png'))]
        bad=[(1,grid_url()),(0,grid_url(kind='thumb')),(1,grid_url(kind='thumb',ext='jpeg')),(0,grid_url(ext='webp')),(0,grid_url(ext='gif')),
             (0,grid_url(ext='JPG')),(0,grid_url(H1[:31])),(0,grid_url(H1+'0')),(0,grid_url(H1.upper())),(0,grid_url()+'/'),(0,grid_url()+'?'),
             (0,grid_url()+'#'),(0,grid_url()+'.jpg'),(0,'http://cdn2.steamgriddb.com/grid/%s.jpg'%H1),(0,'HTTPS://cdn2.steamgriddb.com/grid/%s.jpg'%H1),
             (0,'https://cdn2.steamgriddb.com//grid/%s.jpg'%H1),(0,'https://cdn2.steamgriddb.com/grid/%s/../%s.jpg'%(H1,H2)),
             (0,'https://cdn2.steamgriddb.com/grid/%s%%2e.jpg'%H1),(0,'https://cdn2.steamgriddb.com:8443/grid/%s.jpg'%H1),
             (0,'https://a:b@cdn2.steamgriddb.com/grid/%s.jpg'%H1),(0,'https://www.steamgriddb.com/grid/%s.jpg'%H1),(0,' '+grid_url()),(0,''),
             (0,'https://cdn2.steamgriddb.com/grid/'),(0,'https://cdn2.steamgriddb.com/grid/'+'a'*200+'.jpg')]
        out=self.harness(*[x for t,u in good+bad for x in ('url',t,u)])
        self.assertEqual([o['valid'] for o in out],[1]*len(good)+[0]*len(bad))

    def test_key_validator(self):
        cases=[(KEY,1),('a'*16,1),('Z9'*32,1),('a'*15,0),('a'*65,0),('',0),(KEY[:-1]+'-',0),(KEY+' ',0),(' '+KEY,0),(KEY[:16]+'é'+KEY[16:],0),('a'*20+'/'+'a'*20,0)]
        out=self.harness(*[x for k,_ in cases for x in ('key',k)])
        self.assertEqual([o['valid'] for o in out],[v for _,v in cases])

    # ---- private key store ----
    def store(self):
        d=Path(tempfile.mkdtemp(dir=self.work));os.chmod(d,0o700);return d

    def test_key_store_round_trip_permissions_and_remove(self):
        d=self.store()
        out=self.harness('keyload',d,'keysave',d,KEY,'keyload',d,'keysave',d,'b'*64,'keyload',d,'keyremove',d,'keyload',d,'keyremove',d)
        self.assertEqual([(o['op'],o['rc']) for o in out],[('keyload',1),('keysave',0),('keyload',0),('keysave',0),('keyload',0),('keyremove',0),('keyload',1),('keyremove',0)])
        self.assertEqual((out[2]['key'],out[4]['key']),(KEY,'b'*64));self.assertTrue(out[0]['zeroed'] and out[6]['zeroed'])
        self.harness('keysave',d,KEY);f=d/'steamgriddb-key.bin'
        self.assertEqual(os.stat(f).st_mode&0o777,0o600);data=f.read_bytes();self.assertEqual(len(data),76)
        self.assertEqual((data[:4],data[4],data[5],data[8:8+32]),(b'SGDK',1,32,KEY.encode()));self.assertEqual(data[40:72],bytes(32))
        self.assertEqual(struct.unpack('<I',data[72:])[0],zlib.crc32(data[:72]))
        self.assertEqual(sorted(p.name for p in d.iterdir()),['steamgriddb-key.bin','steamgriddb-key.lock'])

    def test_key_store_rejects_invalid_keys_and_corrupt_records(self):
        d=self.store();out=self.harness('keysave',d,'short','keysave',d,KEY+'!','keysave',d,'')
        self.assertEqual([(o['rc'],o['errno']) for o in out],[(-1,22)]*3);self.assertFalse((d/'steamgriddb-key.bin').exists())
        self.harness('keysave',d,KEY);f=d/'steamgriddb-key.bin';good=f.read_bytes()
        def record(b):
            body=bytearray(b[:72]);return bytes(body)+struct.pack('<I',zlib.crc32(bytes(body)))
        variants=[good[:75],good+b'\0',b'',bytes([good[0]^1])+good[1:],good[:72]+bytes([good[72]^1])+good[73:],good[:20]+bytes([good[20]^1])+good[21:],
                  record(b'SGDX'+good[4:]),record(good[:4]+b'\2'+good[5:]),record(good[:5]+b'\x0f'+good[6:]),record(good[:5]+b'\x41'+good[6:]),
                  record(good[:6]+b'\1'+good[7:]),record(good[:50]+b'x'+good[51:]),record(good[:8]+b'-'+good[9:])]
        for v in variants:
            with open(f,'r+b') as h:h.truncate(0);h.write(v)
            o=self.harness('keyload',d)[0];self.assertEqual((o['rc'],o['errno'],o['key'],o['zeroed']),(-1,22,'',1),v)
        with open(f,'r+b') as h:h.truncate(0);h.write(good)
        self.assertEqual(self.harness('keyload',d)[0]['key'],KEY)
        os.chmod(f,0o644);self.assertEqual(self.harness('keyload',d)[0]['rc'],-1);os.chmod(f,0o600)
        os.chmod(d,0o755);o=self.harness('keyload',d,'keysave',d,KEY,'keyremove',d);os.chmod(d,0o700)
        self.assertEqual([x['rc'] for x in o],[-1,-1,-1])
        f.unlink();os.symlink(self.work/'elsewhere',f);self.assertEqual(self.harness('keyload',d)[0]['rc'],-1)

    # ---- live protocol against the fake TLS SteamGridDB ----
    def test_listing_request_carries_exact_headers_and_parses_grids(self):
        body=listing([entry(),entry(id=5,mime='image/webp',url=grid_url(H2,'webp'))])
        server=self.server(reply(response(200,body,['Content-Type: application/json'])))
        r=self.harness('grids',KEY,570,24,server=server)[0]
        self.assertEqual((r['rc'],r['count'],r['grids'][0]['id']),(OK,1,318178))
        self.assertEqual(server.requests,[('GET /api/v2/grids/steam/570'+QUERY+' HTTP/1.1\r\nHost: www.steamgriddb.com\r\nUser-Agent: PS5PCGameLauncher/1\r\n'
                                           'Accept: application/json\r\nAccept-Encoding: identity\r\nConnection: close\r\nAuthorization: Bearer '+KEY+'\r\n\r\n').encode()])
        self.assertEqual(server.sni,['www.steamgriddb.com'])

    def test_listing_framings_and_statuses(self):
        body=listing([entry(id=9)]);chunks=b''.join(b'%x\r\n%s\r\n'%(len(body[i:i+100]),body[i:i+100]) for i in range(0,len(body),100))+b'0\r\n\r\n'
        server=self.server(reply(response(200,chunks,['Transfer-Encoding: chunked'],length=False)),reply(response(200,body,length=False)),
                           reply(response(401,b'{"success":false,"errors":["Authentication Required"]}',['www-authenticate: Bearer'])),
                           reply(response(403,b'{}')),reply(response(404,b'{"success":false,"errors":["Game not found"]}')),
                           reply(response(500,b'oops')),reply(response(429,b'')),reply(response(200,listing([entry()],success=False))),
                           reply(response(200,b'<html>')),reply(response(200,b'')),reply(response(301,b'',['Location: https://evil.example/'])))
        out=self.harness(*['grids',KEY,1,8]*11,server=server)
        self.assertEqual([(o['rc'],o['count']) for o in out],[(OK,1),(OK,1),(E_KEY,0),(E_KEY,0),(OK,0),(E_RESPONSE,0),(E_RESPONSE,0),(E_RESPONSE,0),(E_RESPONSE,0),(E_RESPONSE,0),(E_RESPONSE,0)])
        self.assertEqual(len(server.requests),11)

    def test_oversized_listing_is_refused_by_the_transport_limit(self):
        big=b'{"success":true,"data":['+b' '*(512*1024)+b']}'
        server=self.server(reply(response(200,big)),reply(response(200,big,length=False)),
                           reply(response(200,b'%x\r\n%s\r\n0\r\n\r\n'%(len(big),big),['Transfer-Encoding: chunked'],length=False)))
        out=self.harness(*['grids',KEY,1,8]*3,server=server)
        self.assertEqual([(o['rc'],o['count']) for o in out],[(LIMIT,0)]*3)

    def test_invalid_key_or_appid_never_touches_the_network(self):
        out=self.harness('grids','short',570,8,'grids',KEY+'\r\nX: y',570,8,'grids',KEY,0,8,port=self.closed_port())
        self.assertEqual([o['rc'] for o in out],[E_KEY,E_KEY,PROTOCOL])

    def test_wrong_certificate_host_and_untrusted_peer_are_rejected(self):
        server=self.server(lambda t,r:None,lambda t,r:None,leaf='wrong')
        out=self.harness('grids',KEY,570,8,'fetch',4096,grid_url(),server=server)
        self.assertEqual([o['rc'] for o in out],[CERTIFICATE,CERTIFICATE]);self.assertEqual(server.requests,[])

    def test_cancel_flag_is_honoured_before_and_during_requests(self):
        out=self.harness('cancel','grids',KEY,570,8,'fetch',4096,grid_url(),port=self.closed_port())
        self.assertEqual([o['rc'] for o in out],[CANCELLED,CANCELLED])
        stall=lambda t,r:time.sleep(4)
        server=self.server(stall,stall);start=time.monotonic()
        out=self.harness('cancelafter',300,'grids',KEY,570,8,'reset','cancelafter',300,'fetch',4096,grid_url(),server=server)
        self.assertEqual([o['rc'] for o in out],[CANCELLED,CANCELLED]);self.assertLess(time.monotonic()-start,8.5)
        server=self.server(reply(response(200,listing([entry()]))))
        self.assertEqual(self.harness('nullcancel','grids',KEY,570,8,server=server)[0]['count'],1)

    def test_image_fetch_sends_no_credentials_and_checks_signatures(self):
        png=png_bytes()
        server=self.server(reply(response(200,JPEG,['Content-Type: image/jpeg'])),reply(response(200,png,['Content-Type: image/png'])),
                           reply(response(200,JPEG,length=False)))
        out=self.harness('fetch',4096,grid_url(),'fetch',4096,grid_url(H2,'png',kind='thumb'),'nullcancel','fetch',len(JPEG),grid_url(ext='jpeg'),server=server)
        self.assertEqual([(o['rc'],o['size'],o['head'],o['terminated']) for o in out],[(OK,len(JPEG),JPEG[:8].hex(),1),(OK,len(png),png[:8].hex(),1),(OK,len(JPEG),JPEG[:8].hex(),1)])
        self.assertEqual(server.requests[0],('GET /grid/%s.jpg HTTP/1.1\r\nHost: cdn2.steamgriddb.com\r\nUser-Agent: PS5PCGameLauncher/1\r\nAccept: image/jpeg, image/png\r\n'
                                             'Accept-Encoding: identity\r\nConnection: close\r\n\r\n'%H1).encode())
        self.assertEqual(server.requests[1].split(b'\r\n')[0],('GET /thumb/%s.png HTTP/1.1'%H2).encode())
        self.assertTrue(all(b'authorization' not in r.lower() for r in server.requests));self.assertEqual(server.sni,['cdn2.steamgriddb.com']*3)

    def test_image_fetch_rejects_wrong_formats_sizes_and_statuses(self):
        bodies=[b'GIF89a'+bytes(100),b'RIFF\x10\0\0\0WEBPVP8 '+bytes(100),png_bytes(animated=True),png_bytes(truncated=True),b'\x89PNG\r\n\x1a\n',b'\xff\xd8',b'',b'<html>']
        server=self.server(*[reply(response(200,b)) for b in bodies],reply(response(200,JPEG)),reply(response(200,JPEG,length=False)),
                           reply(response(404,b'nope')),reply(response(410,b'')),reply(response(500,b'')),reply(response(403,b'')),reply(response(302,b'',['Location: http://x/'])))
        ops=[x for _ in bodies for x in ('fetch',4096,grid_url())]+['fetch',100,grid_url(),'fetch',100,grid_url()]+[x for _ in range(5) for x in ('fetch',4096,grid_url())]
        out=self.harness(*ops,server=server)
        self.assertEqual([o['rc'] for o in out],[PROTOCOL]*len(bodies)+[LIMIT,LIMIT,NOT_FOUND,NOT_FOUND,ERROR,PROTOCOL,PROTOCOL])
        self.assertTrue(all(o['null'] and o['size']==0 for o in out))

    def test_fetch_refuses_unpinned_urls_and_bad_limits_without_network(self):
        urls=['http://cdn2.steamgriddb.com/grid/%s.jpg'%H1,'https://www.steamgriddb.com/grid/%s.jpg'%H1,'https://evil.example/grid/%s.jpg'%H1,
              grid_url()+'?a','https://cdn2.steamgriddb.com/grid/%s.webp'%H1,'https://user@cdn2.steamgriddb.com/grid/%s.jpg'%H1,'']
        ops=[x for u in urls for x in ('fetch',4096,u)]+['fetch',0,grid_url(),'fetch',4*1024*1024+1,grid_url()]
        out=self.harness(*ops,port=self.closed_port())
        self.assertEqual([o['rc'] for o in out],[PROTOCOL]*(len(urls)+2));self.assertTrue(all(o['null'] for o in out))

    def test_full_size_limit_is_accepted(self):
        body=b'\xff\xd8\xff'+bytes(4*1024*1024-3)
        server=self.server(reply(response(200,body)))
        o=self.harness('fetch',4*1024*1024,grid_url(),server=server)[0];self.assertEqual((o['rc'],o['size']),(OK,4*1024*1024))


    # ---- 2026-10-29: SteamGridDB for games outside Steam (title search, src/sgdb_match.c) ----
    def test_parser_reads_scores_for_the_top_rated_grid(self):
        r=self.parse(listing([entry(id=1,score=7),entry(id=2,score=1e308),entry(id=3,score='x'),entry(id=4,score=Ellipsis),entry(id=5,score=2.7),entry(id=6,score=-3e9)]))
        self.assertEqual([(g['id'],g['score']) for g in r['grids']],[(1,7),(2,1000000),(3,0),(4,0),(5,2),(6,-1000000)])
        out=self.harness('top','1','5','5','2','--','top','--','top','-4','-9','--')
        self.assertEqual([o['at'] for o in out],[1,0,0])

    def psearch(self,body,capacity=16):
        path=self.work/('search%d.json'%time.monotonic_ns());path.write_bytes(body)
        return self.harness('psearch',path,capacity)[0]

    def test_search_parser_keeps_named_games_and_cuts_names_safely(self):
        long='Ż'*100   # 200 bytes: cut to 127 bytes on a character boundary (126)
        body=json.dumps({'success':True,'data':[{'id':1,'name':'The Witcher 3','types':['steam'],'verified':True},{'id':2,'name':'A\tB\u0001C'},
                         {'id':1,'name':'dup'},{'id':0,'name':'zero'},{'id':3,'name':''},{'id':4},{'id':'5','name':'x'},{'id':6.5,'name':'x'},
                         {'id':7,'name':7},'x',None,{'id':8,'name':long}]}).encode()
        r=self.psearch(body)
        self.assertEqual((r['rc'],[g['id'] for g in r['games']]),(OK,[1,2,8]))
        self.assertEqual(r['games'][1]['name'],'A B C');self.assertEqual(r['games'][2]['name'],'Ż'*63)
        many=json.dumps({'success':True,'data':[{'id':i+1,'name':'g%d'%i} for i in range(30)]}).encode()
        self.assertEqual(self.psearch(many)['count'],16);self.assertEqual(self.psearch(many,3)['count'],3)
        for bad in [b'{"success":false,"data":[]}',b'{"success":true}',b'{"success":true,"data":{}}',b'[]',b'',b'{"success":true,"data":[]} x',
                    b'{"success":true,"data":['+b' '*(256*1024)+b']}']:
            self.assertEqual((self.psearch(bad)['rc'],self.psearch(bad)['count']),(E_RESPONSE,0),bad[:40])

    def test_search_request_is_percent_encoded_with_the_key_and_parses_results(self):
        body=json.dumps({'success':True,'data':[{'id':4321,'name':'The Witcher® 3: Wild Hunt'}]}).encode()
        server=self.server(reply(response(200,body,['Content-Type: application/json'])))
        r=self.harness('search',KEY,'  The Witcher® 3: Wild Hunt ',16,server=server)[0]
        self.assertEqual((r['rc'],r['count'],r['retry'],r['games'][0]['id']),(OK,1,0,4321))
        self.assertEqual(server.requests,[('GET /api/v2/search/autocomplete/The%20Witcher%C2%AE%203%3A%20Wild%20Hunt HTTP/1.1\r\nHost: www.steamgriddb.com\r\n'
                                           'User-Agent: PS5PCGameLauncher/1\r\nAccept: application/json\r\nAccept-Encoding: identity\r\nConnection: close\r\n'
                                           'Authorization: Bearer '+KEY+'\r\n\r\n').encode()])
        self.assertEqual(server.sni,['www.steamgriddb.com'])

    def test_search_statuses_rate_limit_and_limits(self):
        ok=json.dumps({'success':True,'data':[]}).encode()
        server=self.server(reply(response(200,ok)),reply(response(401,b'{}')),reply(response(403,b'{}')),reply(response(404,b'{}')),
                           reply(response(429,b'',['Retry-After: 7'])),reply(response(429,b'',['Retry-After: 0'])),
                           reply(response(429,b'',['Retry-After: Sun, 06 Nov 1994 08:49:37 GMT'])),reply(response(429,b'')),
                           reply(response(429,b'',['Retry-After: 99999'])),reply(response(500,b'')),reply(response(200,b'<html>')),
                           reply(response(200,b'{"success":true,"data":['+b' '*(256*1024)+b']}')))
        out=self.harness(*['search',KEY,'Portal',4]*12,server=server)
        self.assertEqual([(o['rc'],o['retry']) for o in out],[(OK,0),(E_KEY,0),(E_KEY,0),(OK,0),(-22,7),(-22,1),(-22,1),(-22,0),
                                                            (-22,3600),(E_RESPONSE,0),(E_RESPONSE,0),(LIMIT,0)])

    def test_search_refuses_bad_queries_and_keys_without_network(self):
        out=self.harness('search',KEY,'',4,'search',KEY,'   ',4,'search',KEY,'a'*101,4,'search',KEY,'a\x01b',4,'search',KEY,'a\nb',4,
                         'search','short','Portal',4,'search',KEY,' '+'a'*100+' ',4,port=self.closed_port())
        self.assertEqual([o['rc'] for o in out],[PROTOCOL]*5+[E_KEY,ERROR])   # 100 bytes after trimming: allowed (the closed port fails)

    def test_game_grids_request_and_rate_limit(self):
        server=self.server(reply(response(200,listing([entry(id=9,score=3)]))),reply(response(429,b'',['Retry-After: 2'])),reply(response(404,b'')))
        out=self.harness('gridsgame',KEY,4321,8,'gridsgame',KEY,4321,8,'gridsgame',KEY,4321,8,'gridsgame',KEY,0,8,server=server)
        self.assertEqual([(o['rc'],o['count'],o['retry']) for o in out],[(OK,1,0),(-22,0,2),(OK,0,0),(PROTOCOL,0,0)])
        self.assertEqual(out[0]['grids'][0]['score'],3)
        self.assertEqual(server.requests[0].split(b'\r\n')[0],('GET /api/v2/grids/game/4321'+QUERY+' HTTP/1.1').encode())

    def test_normalize_and_pick_rules(self):
        cases=[('The Witcher® 3: Wild Hunt','thewitcher3wildhunt'),('Tom Clancy’s Rainbow Six® Siege','tomclancysrainbowsixsiege'),
               ("Tom Clancy's Rainbow Six Siege",'tomclancysrainbowsixsiege'),('Ori & the Blind Forest','oriandtheblindforest'),
               ('ŻÓŁW – gra™','ŻÓŁwgra'),('  ',''),('Gra\xa0Jedna','grajedna'),('abâ!','abâ')]   # non-ASCII letters are kept as they are
        out=self.harness(*[x for t,_ in cases for x in ('norm',t)])
        self.assertEqual([o['out'] for o in out],[w for _,w in cases])
        picks=self.harness('pick',1,'Gra Jedna','Gra Jedna™','Inna','--','pick',1,'Gra Dwie','Gra Dwie','GRA: dwie','--','pick',1,'Gra','Gra 2','--',
                           'pick',1,'Gra','--','pick',0,'Gra','Inna','GRA','gra!','--','pick',0,'Gra','Inna','Druga','--','pick',0,'Gra','--')
        self.assertEqual([(o['at'],o['outcome']) for o in picks],[(0,0),(-1,3),(-1,4),(-1,2),(1,0),(0,1),(-1,2)])

    def test_find_matches_then_lists_the_games_grids_throttled(self):
        def search(*names):return json.dumps({'success':True,'data':[{'id':100+i,'name':n} for i,n in enumerate(names)]}).encode()
        grids=listing([entry(id=1,score=1),entry(id=2,score=9,url=grid_url(H2,'png'),mime='image/png',thumb=grid_url(H2,'png','thumb'))])
        server=self.server(reply(response(200,search('Other','Gra Jedna™'))),reply(response(200,grids)),        # exact (second result)
                           reply(response(200,search('Gra Dwie','GRA: dwie'))),                                   # strict: ambiguous, no grids request
                           reply(response(200,search('Inna'))),reply(response(200,grids)),                         # manual: the first result
                           reply(response(200,search())),                                                         # none
                           reply(response(429,b'',['Retry-After: 1'])))                                          # rate limited
        out=self.harness('gatereset','find',KEY,'Gra Jedna',1,24,5000,'find',KEY,'Gra Dwie',1,24,5000,'find',KEY,'Gra',0,24,5000,
                         'find',KEY,'Nic',0,24,5000,'find',KEY,'Nic',0,24,5000,'gate',200,'gatereset',server=server)
        a,b,c,d,e,g=[o for o in out if o['op'] in ('find','gate')]
        self.assertEqual((a['rc'],a['outcome'],a['game'][0]['id'],a['count'],sgdb_top([x['score'] for x in a['grids']])),(OK,0,101,2,1))
        self.assertGreaterEqual(a['ms'],300)   # two requests, PS5PCGL_SGDB_GAP_MS apart
        self.assertEqual((b['rc'],b['outcome'],b['count'],b['game'][0]['id']),(OK,3,0,0))
        self.assertEqual((c['rc'],c['outcome'],c['game'][0]['name'],c['count']),(OK,1,'Inna',2))
        self.assertEqual((d['rc'],d['outcome'],d['count']),(OK,2,0))
        self.assertEqual((e['rc'],e['count']),(-22,0))
        self.assertEqual(g['rc'],-22);self.assertLess(g['ms'],150)   # back-off longer than the wait: refused at once
        self.assertEqual([r.split(b' ')[1].split(b'?')[0] for r in server.requests],
                         [b'/api/v2/search/autocomplete/Gra%20Jedna',b'/api/v2/grids/game/101',b'/api/v2/search/autocomplete/Gra%20Dwie',
                          b'/api/v2/search/autocomplete/Gra',b'/api/v2/grids/game/100',b'/api/v2/search/autocomplete/Nic',b'/api/v2/search/autocomplete/Nic'])

    def test_gate_keeps_one_request_at_a_time_and_backs_off(self):
        out=self.harness('gatereset','gate',100,'gate',100,'leave',0,0,'gate',1000,'leave',-22,1,'gate',500,'gate',2000,'leave',0,0,'gatereset','gate',10,'cancel','gate',1000)
        g=[o for o in out if o['op']=='gate']
        self.assertEqual([x['rc'] for x in g],[OK,-22,OK,-22,OK,OK,CANCELLED])
        self.assertGreaterEqual(g[1]['ms'],95)                          # busy: waited for the turn, then gave up
        self.assertGreaterEqual(g[2]['ms'],250)                         # the 300 ms gap after the previous request
        self.assertLess(g[3]['ms'],100)                                 # a 1 s back-off is longer than 500 ms: refused at once
        self.assertGreaterEqual(g[4]['ms'],800)                         # the back-off ends

    # ---- automatic matches: file codec and store ----
    def test_match_store_round_trip_eviction_and_clear(self):
        d=self.store();now=int(time.time());old=now-8*24*3600
        out=self.harness('mget',d,7,'mput',d,7,1,3,4321,now,grid_url(H2,'png'),'mput',d,8,2,0,0,now,'-','mput',d,9,2,0,0,old,'-',
                         'mput',d,10,1,0,0,now,grid_url(),'mput',d,11,2,1,0,now,'-','mput',d,12,1,4,5,now,grid_url(),
                         'mreset','mget',d,7,'mget',d,8,'mget',d,9,'mput',d,7,1,1,4321,now,grid_url(H2,'png'),'mreset','mget',d,7)
        self.assertEqual([o['rc'] for o in out if o['op'] in ('mget','mput')],[1,0,0,0,-1,-1,-1,0,0,0,0,0])
        gets=[o for o in out if o['op']=='mget']
        self.assertEqual(gets[1]['match'],{'id':7,'game':4321,'checked':now,'state':1,'applied':3,'url':grid_url(H2,'png')})
        self.assertEqual((gets[1]['fresh'],gets[2]['fresh'],gets[3]['fresh']),(1,1,0))   # negative older than 7 days: searched again
        self.assertEqual(gets[4]['match']['applied'],1)
        f=d/'sgdb-matches.bin';self.assertEqual(os.stat(f).st_mode&0o777,0o600);data=f.read_bytes()
        self.assertEqual((data[:5],len(data)),(b'SGDM\x01',12+3*32+4));self.assertEqual(struct.unpack('<I',data[-4:])[0],zlib.crc32(data[:-4]))
        self.assertNotIn(b'cdn2',data)   # the URL is kept as its hash only
        # full table: the decision checked longest ago goes
        e=self.store();out=self.harness('mfill',e,1000,2048,1000,'mput',e,5,2,0,0,now,'-','mreset','mget',e,1000,'mget',e,1001,'mget',e,5)
        self.assertEqual([o['rc'] for o in out if o['op'] in ('mfill','mput','mget')],[0,0,1,0,0])
        self.assertEqual(len((e/'sgdb-matches.bin').read_bytes()),12+2048*32+4)
        self.assertEqual([o['rc'] for o in self.harness('mclear',d,'mget',d,7)],[0,1]);self.assertFalse(f.exists())

    def test_match_file_corruption_is_refused_and_replaced(self):
        d=self.store();now=int(time.time())
        self.harness('mput',d,7,1,1,4321,now,grid_url(),'mput',d,9,2,0,0,now,'-');f=d/'sgdb-matches.bin';good=f.read_bytes()
        o=self.harness('mcodec',f,self.work/'again.bin')[0];self.assertEqual((o['rc'],o['count'],o['enc']),(0,2,0))
        self.assertEqual((self.work/'again.bin').read_bytes(),good)
        def crc(b):return b[:-4]+struct.pack('<I',zlib.crc32(b[:-4]))
        rec=lambda i,b:good[:12+32*i]+b+good[12+32*(i+1):]
        variants=[good[:-1],good+b'\0',b'',bytes([good[0]^1])+good[1:],good[:-4]+bytes(4),crc(good[:4]+b'\x02'+good[5:]),crc(good[:5]+b'\x01'+good[6:]),
                  crc(good[:8]+struct.pack('<I',3)+good[12:]),crc(good[:12]+good[44:76]+good[12:44]+good[76:]),          # unsorted
                  crc(rec(1,good[44:48]+struct.pack('<I',5)+good[52:76])),                                             # MISSING with a game
                  crc(rec(0,good[12:24]+b'\x03'+good[25:44])),crc(rec(0,good[12:24]+b'\x01\x04'+good[26:44])),           # bad state / applied
                  crc(rec(0,good[12:26]+b'\x03'+good[27:44])),crc(rec(0,good[12:27]+b'\x01'+good[28:44])),               # bad ext / padding
                  crc(rec(0,bytes(4)+good[16:44]))]                                                                    # id 0
        for v in variants:
            p=self.work/('bad%d.bin'%time.monotonic_ns());p.write_bytes(v)
            o=self.harness('mcodec',p,self.work/'x.bin')[0];self.assertEqual((o['rc'],o['errno']),(-1,22),v[:16])
        f.write_bytes(variants[4])
        out=self.harness('mget',d,7,'mput',d,8,2,0,0,now,'-','mreset','mget',d,8,'mget',d,7)   # damaged: empty, replaced by the next write
        self.assertEqual([o['rc'] for o in out if o['op'] in ('mget','mput')],[1,0,0,1])


def sgdb_top(scores):return max(range(len(scores)),key=lambda i:(scores[i],-i)) if scores else 0


if __name__=='__main__':unittest.main()
