"""Epic library client (src/epic_library.c): pure parsers (library items page, assets, catalog bulk, entitlements),
the appName <-> game id registry (PrivateStore) and the live protocol against a local fake TLS Epic (throwaway CA +
leaf for the pinned hosts; connections redirected to 127.0.0.1 while SNI and hostname verification keep the pinned
names). The C runs in an ASan/UBSan harness; the managed memory counter must return to 0 at the end."""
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
from urllib.parse import urlsplit,parse_qs
import zlib

ROOT=Path(__file__).resolve().parent.parent
FIX=ROOT/'tests/fixtures/epic/library'
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps  # noqa: E402

SOURCES=['epic_library.c','html_text.c','steam_transport.c','steam_wire.c','memory_budget.c','net_platform.c','tls_platform.c',
         'private_store.c','settings_platform.c','contract_json.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
OK,TRUNC,CANCELLED,CERTIFICATE,LIMIT=0,1,-2,-3,-7
E_ARG,E_AUTH,E_RESP,E_THROTTLED,E_SERVER,E_PAGING=-40,-41,-42,-43,-44,-45
DLC,THIRD,OFFLINE,OFFLINE_KNOWN,OVT,CLOUD,ASSET,META,WIDE=1,2,4,8,16,32,64,128,256
UBI,EA,OTHER=1,2,3
HOSTS=['library-service.live.use1a.on.epicgames.com','launcher-public-service-prod06.ol.epicgames.com',
       'catalog-public-service-prod06.ol.epicgames.com','entitlement-public-service-prod08.ol.epicgames.com']
LIB,LAUNCHER,CATALOG,ENT=HOSTS
NS1,NS2,NS3,NS4,NS5='0a1b2c3d4e5f60718293a4b5c6d7e8f9','f0e1d2c3b4a5968778695a4b3c2d1e0f','ab12cd34ef56ab12cd34ef56ab12cd34','cd34ef56ab12cd34ef56ab12cd34ef56','9988776655443322110099887766aabb'
C=lambda d:d*32
ACCOUNT='0123456789abcdef0123456789abcdef'
TOKEN='eg1~eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiJ4In0.c2lnbmF0dXJl'
CDN='https://cdn1.epicgames.com/offer/'


def response(status=200,body=b'',headers=(),reason='OK'):
    h=['HTTP/1.1 %d %s'%(status,reason),*headers,'Content-Length: %d'%len(body)]
    return ('\r\n'.join(h)+'\r\n\r\n').encode()+body


def jbody(obj,status=200):return response(status,json.dumps(obj).encode(),['Content-Type: application/json'])


def read_request(tls):
    data=b''
    while not data.endswith(b'\r\n\r\n'):
        part=tls.recv(1)
        if not part:raise OSError('EOF')
        data+=part
        if len(data)>16384:raise OSError('request too long')
    return data


class Request:
    def __init__(self,raw):
        self.raw=raw;lines=raw.decode().split('\r\n');self.method,self.target,_=lines[0].split(' ')
        self.headers={k.lower():v for k,v in (l.split(': ',1) for l in lines[1:] if l)}
        u=urlsplit(self.target);self.path=u.path;self.query=parse_qs(u.query,keep_blank_values=True);self.host=self.headers.get('host')


class FakeEpic:
    """Sequential TLS connections on 127.0.0.1; route(Request) returns the raw response bytes (None = close)."""
    def __init__(self,certs,route,leaf='leaf'):
        self.sock=socket.socket();self.sock.bind(('127.0.0.1',0));self.sock.listen(16);self.sock.settimeout(0.2)
        self.port=self.sock.getsockname()[1];self.requests=[];self.errors=[];self.route=route;self.stop=False
        self.ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);self.ctx.load_cert_chain(certs/(leaf+'.pem'),certs/(leaf+'.key'))
        self.thread=threading.Thread(target=self.run,daemon=True);self.thread.start()

    def run(self):
        while not self.stop:
            try:conn,_=self.sock.accept()
            except socket.timeout:continue
            except OSError:return
            try:
                conn.settimeout(5)
                with conn,self.ctx.wrap_socket(conn,server_side=True) as tls:
                    req=Request(read_request(tls));self.requests.append(req);out=self.route(req)
                    if out:tls.sendall(out)
            except (OSError,ssl.SSLError):pass
            except Exception as e:self.errors.append(e)

    def close(self):
        self.stop=True;self.thread.join(8);self.sock.close();assert not self.thread.is_alive();assert not self.errors,self.errors


def make_certs(work):
    openssl=shutil.which('openssl') or '/usr/bin/openssl'
    def run(*a):subprocess.run([openssl,*a],check=True,capture_output=True,cwd=work)
    run('ecparam','-name','prime256v1','-genkey','-noout','-out','ca.key')
    (work/'ca.ext').write_text('basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n')
    run('req','-new','-key','ca.key','-subj','/CN=Epic library test CA','-out','ca.csr')
    run('x509','-req','-in','ca.csr','-signkey','ca.key','-days','30','-sha256','-extfile','ca.ext','-out','ca.pem')
    for name,sans in [('leaf',','.join('DNS:'+h for h in HOSTS)),('wrong','DNS:www.example.org,DNS:epicgames.com')]:
        run('ecparam','-name','prime256v1','-genkey','-noout','-out',name+'.key')
        (work/(name+'.ext')).write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName='+sans+'\n')
        run('req','-new','-key',name+'.key','-subj','/CN='+sans.split(',')[0][4:],'-out',name+'.csr')
        run('x509','-req','-in',name+'.csr','-CA','ca.pem','-CAkey','ca.key','-set_serial',str(1000+len(name)),'-days','30','-sha256','-extfile',name+'.ext','-out',name+'.pem')


def rec(app,ns,cat,**over):
    r={'namespace':ns,'catalogItemId':cat,'appName':app,'sandboxType':'PUBLIC','recordType':'APPLICATION'};r.update(over)
    return {k:v for k,v in r.items() if v is not Ellipsis}


def page(records,cursor=None):
    meta={'stateToken':'s'}
    if cursor is not None:meta['nextCursor']=cursor
    return {'responseMetadata':meta,'records':records}


def item(cat,title='T',images=(),attrs=None,**over):
    o={'id':cat,'title':title,'keyImages':[{'type':t,'url':u} for t,u in images],'categories':[{'path':'games'}],
       'customAttributes':{k:{'type':'STRING','value':v} for k,v in (attrs or {}).items()}};o.update(over);return o


def fixture_catalog():
    full=json.loads((FIX/'catalog_ns1.json').read_text())
    return {NS1:full,NS2:{C('3'):item(C('3'),'Ubi Game',[('DieselGameBox',CDN+NS2+'/wide.jpg')],{'ThirdPartyManagedApp':'Ubisoft Connect','CanRunOffline':'false'})},
            NS3:{C('4'):item(C('4'),'Some Mod',categories=[{'path':'mods'}])},NS5:{C('6'):item(C('6'),'EA Game',[],{'ThirdPartyManagedApp':'Origin','RequiresOwnershipToken':'true'})}}


class EpicLibraryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();work=cls.work=Path(cls.tmp.name);source,archive=network_deps.build(host=True)
        cls.certs=work/'certs';cls.certs.mkdir();make_certs(cls.certs)
        trust=work/'trust.c'  # throwaway test CA only, compiled into this temporary harness
        trust.write_text('#include <stddef.h>\nstatic const unsigned char pem[]='+json.dumps((cls.certs/'ca.pem').read_text())+';\nconst unsigned char *steam_test_roots(size_t *n){*n=sizeof(pem);return pem;}\n')
        cls.exe=work/'epic_library_asan'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
                        '-DSTEAM_TRANSPORT_TEST=1','-DEPIC_LIBRARY_TEST=1','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(trust),str(ROOT/'tests/epic_library_harness.c'),*[str(ROOT/'src'/f) for f in SOURCES],str(archive),'-o',str(cls.exe)],check=True)

    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()

    def harness(self,*ops,server=None,port=None,timeout=180):
        if server or port:ops=('connect',str(server.port if server else port),'backoff','5',*ops)
        r=subprocess.run([str(self.exe),*map(str,ops)],capture_output=True,text=True,env=ENV,timeout=timeout)
        if server:server.close()
        self.assertEqual(r.returncode,0,r.stdout[-3000:]+r.stderr[-6000:])
        lines=[json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1],{'memory_current':0})
        return [x for x in lines[:-1] if x['op'] not in ('connect','backoff','token','account','locale','cancel','reset','cancelafter')]

    def file(self,data):
        p=self.work/('doc%d.json'%time.monotonic_ns());p.write_bytes(data if isinstance(data,bytes) else json.dumps(data).encode());return p

    def server(self,route,leaf='leaf'):return FakeEpic(self.certs,route,leaf)

    def closed_port(self):
        s=socket.socket();s.bind(('127.0.0.1',0));port=s.getsockname()[1];s.close();return port

    def store(self):
        d=Path(tempfile.mkdtemp(dir=self.work));os.chmod(d,0o700);return d

    @staticmethod
    def games(out):return {g['app']:g for g in out[-1]['games']}

    # ---- validators ----
    def test_name_and_image_url_validators(self):
        names=[('Kinglet',1),('a3f1c0de9b7e4c2a8d6f5e4d3c2b1a09',1),('Origin_Game-2.x',1),('a'*63,1),('a'*64,0),('',0),('.hidden',0),('..',0),
               ('a/b',0),('a b',0),('a%2f',0),('zą',0),('a,b',0)]
        urls=[(CDN+NS1+'/EGS_X_1200x1600-0b.jpg',1),('https://cdn2.unrealengine.com/x-1200x1600.png',1),('https://cdn1.unrealengine.com/a/b.jpg?h=480',1),
              ('http://cdn1.epicgames.com/a.jpg',0),('https://cdn1.epicgames.com.evil.org/a.jpg',0),('https://evil.org/cdn1.epicgames.com/a.jpg',0),
              ('https://cdn1.epicgames.com/',0),('https://cdn1.epicgames.com',0),('https://cdn1.epicgames.com/a/../b.jpg',0),('https://cdn1.epicgames.com/a/./b',0),
              ('https://cdn1.epicgames.com//a.jpg',0),('https://cdn1.epicgames.com/a b.jpg',0),('https://cdn1.epicgames.com/a.jpg#x',0),('https://cdn1.epicgames.com/a"b',0),
              ('https://u@cdn1.epicgames.com/a.jpg',0),('https://cdn1.epicgames.com:443/a.jpg',0),('https://cdn1.epicgames.com/'+'a'*228,1),('https://cdn1.epicgames.com/'+'a'*229,0),
              ('https://cdn1.epicgames.com/a/..',0),('HTTPS://cdn1.epicgames.com/a.jpg',0),('https://cdn1.epicgames.com/a/%2e%2E/b.jpg',0),
              ('https://cdn1.epicgames.com/a%2Fb.jpg',0),('https://cdn1.epicgames.com/a%5cb.jpg',0),('https://cdn1.epicgames.com/a%00.jpg',0),
              ('https://cdn1.epicgames.com/a%20b.jpg',1)]
        out=self.harness(*[x for n,_ in names for x in ('name',n)],*[x for u,_ in urls for x in ('url',u)])
        self.assertEqual([o['valid'] for o in out],[v for _,v in names]+[v for _,v in urls])

    # ---- pure parsers ----
    def test_library_pages_filter_skip_and_cursor(self):
        out=self.harness('init',100,'page',FIX/'library_page1.json','page',FIX/'library_page2.json','dump')
        self.assertEqual(out[1],{'op':'page','rc':OK,'cursor':'b2Zmc2V0PTM+/=','skipped':3,'count':3})
        self.assertEqual(out[2],{'op':'page','rc':OK,'cursor':'','skipped':1,'count':6})
        g=out[-1]['games'];self.assertEqual([x['app'] for x in g],['Kinglet','KingletDLC1','a3f1c0de9b7e4c2a8d6f5e4d3c2b1a09','Pigeon','Heron','Origin_Game-2'])
        self.assertEqual((g[0]['ns'],g[0]['cat'],g[0]['flags'],g[0]['id'],g[0]['title'],g[0]['cover']),(NS1,C('1'),0,0,'',''))

    def test_library_page_skips_invalid_records(self):
        bad=[rec('a b',NS1,C('1')),rec('x',NS1,'c/d'),rec('x','',C('1')),rec(Ellipsis,NS1,C('1')),rec('x',NS1,Ellipsis),rec('x',Ellipsis,C('1')),rec(7,NS1,C('1')),
             rec('x',NS1,C('1'),sandboxType='PRIVATE'),rec('x','ue',C('1')),rec('1',NS1,C('1')),rec('a'*64,NS1,C('1')),'str',None,[rec('y',NS1,C('1'))]]
        out=self.harness('init',10,'page',self.file(page(bad+[rec('ok',NS1,C('1'),sandboxType=Ellipsis)])),'dump')
        self.assertEqual((out[1]['rc'],out[1]['skipped'],out[1]['count']),(OK,len(bad),1));self.assertEqual(out[-1]['games'][0]['app'],'ok')

    def test_library_page_rejects_malformed_documents(self):
        good=json.dumps(page([rec('a',NS1,C('1'))],'next')).encode()
        bodies=[b'',b'not json',b'[]',b'{}',b'{"records":{}}',b'{"records":null}',good+b' x',good[:-1],good+b'\0',
                json.dumps({'records':[],'responseMetadata':[]}).encode(),json.dumps(page([],7)).encode(),json.dumps(page([],'a b')).encode(),
                json.dumps(page([],'c'*256)).encode(),json.dumps(page([],' ')).encode(),json.dumps(page([],'é')).encode(),
                b'{"records":['+b'['*40+b']'*40+b']}',b'{"records":[]}'+b' '*(4*1024*1024)]
        ops=['init',10]
        for b in bodies:ops+=['page',self.file(b)]
        out=self.harness(*ops,'dump')[1:-1]
        for b,o in zip(bodies,out):self.assertEqual((o['rc'],o['cursor'],o['count']),(E_RESP,'',0),b[:80])
        ok=self.harness('init',10,'page',self.file(b' \r\n'+good+b'\n'),'page',self.file(json.dumps(page([],None)).encode()),
                        'page',self.file(b'{"records":[],"responseMetadata":{"nextCursor":null}}'),'page',self.file(json.dumps(page([],'c'*255)).encode()),
                        'page',self.file(json.dumps(page([],'')).encode()))  # "" ends paging like Legendary's falsy check
        self.assertEqual([(o['rc'],o['cursor']) for o in ok[1:]],[(OK,'next'),(OK,''),(OK,''),(OK,'c'*255),(OK,'')])

    def test_library_capacity_and_global_limit(self):
        recs=[rec('g%d'%i,NS1,C('1')) for i in range(7)]
        out=self.harness('init',5,'page',self.file(page(recs,'more')),'dump')
        self.assertEqual((out[1]['rc'],out[1]['count'],out[-1]['truncated']),(TRUNC,5,1))
        out=self.harness('init',0,'init',5001,'init',5000,'init',1)
        self.assertEqual([o['rc'] for o in out],[-1,-1,0,0])

    def test_assets_mark_windows_builds(self):
        out=self.harness('init',100,'page',FIX/'library_page1.json','page',FIX/'library_page2.json','assets',FIX/'assets_windows.json','dump')
        self.assertEqual(out[3],{'op':'assets','rc':OK,'matched':2});g=self.games(out)
        self.assertEqual((g['Kinglet']['flags'],g['Kinglet']['build']),(ASSET,'1.0.4-CL-123456-Windows'))
        self.assertEqual((g['KingletDLC1']['flags'],g['KingletDLC1']['build']),(ASSET,'1.0.1'))
        self.assertEqual((g['Heron']['flags'],g['Heron']['build']),(0,''))
        bad=[{'appName':'Heron','namespace':NS4,'buildVersion':'x y'},{'appName':'Heron','namespace':NS4,'buildVersion':'b'*128},{'appName':'Heron','namespace':NS4},
             {'appName':'Heron','namespace':NS4,'buildVersion':'1','labelName':None},'x',{'appName':'Heron','namespace':NS4,'buildVersion':'1','labelName':'Live-X'}]
        out=self.harness('init',10,'page',self.file(page([rec('Heron',NS4,C('5'))])),'assets',self.file(bad),
                         'assets',self.file(b'{}'),'assets',self.file(b'[1,'),'assets',self.file(bad+[{'appName':'Heron','namespace':NS4,'buildVersion':'b'*127}]),'dump')
        self.assertEqual([(o['rc'],o['matched']) for o in out[2:5]],[(OK,0),(E_RESP,0),(E_RESP,0)]);self.assertEqual(out[-1]['games'][0]['build'],'b'*127)

    def test_catalog_fixture_titles_images_and_flags(self):
        out=self.harness('init',100,'page',FIX/'library_page1.json','page',FIX/'library_page2.json','catalog',FIX/'catalog_ns1.json',NS1,'dump')
        self.assertEqual((out[3]['rc'],out[3]['matched']),(OK,2));g=self.games(out)
        k=g['Kinglet'];self.assertEqual(k['title'],'Kinglet: Ząb Czasu™');self.assertEqual(k['flags'],META|OFFLINE|OFFLINE_KNOWN|CLOUD)
        self.assertEqual((k['cover'],k['hero']),(CDN+NS1+'/EGS_Kinglet_1200x1600-0b.jpg',CDN+NS1+'/EGS_Kinglet_2560x1440-0a.jpg'))
        d=g['KingletDLC1'];self.assertEqual((d['flags'],d['main'],d['title']),(META|DLC|OFFLINE_KNOWN,C('1'),'Kinglet – Soundtrack'))
        self.assertEqual((d['cover'],d['hero']),('https://cdn2.unrealengine.com/kinglet-ost-1200x1600.png','https://cdn2.unrealengine.com/kinglet-ost-2560x1440.png'))
        self.assertEqual(g['Heron']['flags'],0)

    def test_catalog_third_party_mods_wide_cover_and_bad_images(self):
        cats={C('1'):item(C('1'),'Ubi',[('DieselGameBox',CDN+'w.jpg'),('DieselStoreFrontWide',CDN+'sw.jpg')],{'ThirdPartyManagedApp':'Ubisoft Connect'}),
              C('2'):item(C('2'),'EA',[('OfferImageWide',CDN+'ow.jpg'),('DieselGameBoxTall','http://cdn1.epicgames.com/x.jpg'),('DieselGameBoxTall',CDN+'a b.jpg')],{'ThirdPartyManagedApp':'The EA app'}),
              C('3'):item(C('3'),'Uplay link',[('DieselStoreFrontTall',CDN+'st.jpg'),('OfferImageTall',CDN+'ot.jpg')],{'partnerLinkType':'ubisoft'}),
              C('4'):item(C('4'),'Mod',categories=[{'path':'games'},{'path':'mods'}]),
              C('5'):item(C('5'),'Other',[(7,CDN+'x.jpg'),('DieselGameBoxTall',7)],{'ThirdPartyManagedProvider':'Battle.net','CanRunOffline':'maybe','RequiresOwnershipToken':'True'}),
              C('6'):item(C('6'),'None',[('DieselStoreFrontTall',CDN+'st6.jpg')],{'ThirdPartyManagedApp':'None','partnerLinkType':'psn','CloudSaveFolder':''}),
              C('7'):item(C('7'),'Null main',mainGameItem=None,keyImages='x',customAttributes=[],categories='mods'),
              C('8'):'not an object','../x':item('../x')}
        recs=[rec('g%d'%i,NS1,C(str(i))) for i in range(1,9)]+[rec('dupe',NS1,C('1')),rec('other',NS2,C('1'))]
        out=self.harness('init',20,'page',self.file(page(recs)),'catalog',self.file(cats),NS1,'dump');g=self.games(out)
        self.assertEqual((out[2]['rc'],out[2]['matched'],out[2]['count']),(OK,8,9));self.assertNotIn('g4',g)
        self.assertEqual((g['g1']['flags'],g['g1']['third_party'],g['g1']['cover'],g['g1']['hero']),(META|THIRD|WIDE,UBI,CDN+'w.jpg',CDN+'w.jpg'))
        self.assertEqual((g['dupe']['flags'],g['dupe']['title']),(META|THIRD|WIDE,'Ubi'));self.assertEqual(g['other']['flags'],0)
        self.assertEqual((g['g2']['flags'],g['g2']['third_party'],g['g2']['cover'],g['g2']['hero']),(META|THIRD|WIDE,EA,CDN+'ow.jpg',CDN+'ow.jpg'))
        self.assertEqual((g['g3']['flags'],g['g3']['third_party'],g['g3']['cover'],g['g3']['hero']),(META|THIRD,UBI,CDN+'ot.jpg',''))
        self.assertEqual((g['g5']['flags'],g['g5']['third_party'],g['g5']['cover']),(META|THIRD|OVT,OTHER,''))
        self.assertEqual((g['g6']['flags'],g['g6']['third_party'],g['g6']['cover']),(META,0,CDN+'st6.jpg'))
        self.assertEqual((g['g7']['flags'],g['g7']['title']),(META,'Null main'));self.assertEqual(g['g8']['flags'],0)
        out=self.harness('init',5,'page',self.file(page([rec('a',NS1,C('1'))])),'catalog',self.file(b'[]'),NS1,'catalog',self.file(b'{"a":1} {'),NS1,
                         'catalog',self.file(b'{}'),'bad/ns','catalog',self.file(b'{}'),NS1)
        self.assertEqual([o['rc'] for o in out[2:]],[E_RESP,E_RESP,E_ARG,OK])

    def test_catalog_titles_are_sanitized_and_cut_on_code_points(self):
        long='Ż'*100
        cats={C('1'):item(C('1'),' \tTab\nNew\u0001line  '),C('2'):item(C('2'),long),C('3'):item(C('3'),'a'*200),C('4'):item(C('4'),7),C('5'):item(C('5'),'xé\U0001F3AE')}
        raw=json.dumps(cats).encode().replace(b'x\\u00e9',b'x\xff\xc3\x28')
        recs=[rec('g%d'%i,NS1,C(str(i))) for i in range(1,6)]
        g=self.games(self.harness('init',10,'page',self.file(page(recs)),'catalog',self.file(raw),NS1,'dump'))
        self.assertEqual(g['g1']['title'],'Tab New line');self.assertEqual(g['g2']['title'],'Ż'*63);self.assertEqual(g['g3']['title'],'a'*127)
        self.assertEqual((g['g4']['title'],g['g4']['flags']),('',META));self.assertEqual(g['g5']['title'],'x??(\U0001F3AE')

    def test_entitlements_parse_active_only_and_capacity(self):
        ents=[{'id':'e1','namespace':NS1,'catalogItemId':C('1'),'status':'ACTIVE','active':True,'entitlementType':'EXECUTABLE'},
              {'namespace':NS1,'catalogItemId':C('2')},{'namespace':NS1,'catalogItemId':C('3'),'active':False},
              {'namespace':NS1,'catalogItemId':C('4'),'status':'REVOKED'},{'namespace':NS1,'catalogItemId':C('5'),'status':None},
              {'namespace':'a b','catalogItemId':C('6')},'x',{'namespace':NS2,'catalogItemId':C('7'),'status':'ACTIVE'}]
        out=self.harness('entinit',3,'entpage',self.file(ents),'entdump','entpage',self.file(ents),'entpage',self.file(b'{}'),'entinit',0,'entinit',20001)
        self.assertEqual((out[1]['rc'],out[1]['page'],out[1]['count']),(OK,8,3))
        self.assertEqual(out[2]['items'],[[NS1,C('1')],[NS1,C('2')],[NS2,C('7')]])
        self.assertEqual((out[3]['rc'],out[3]['count']),(TRUNC,3));self.assertEqual(out[4]['rc'],E_RESP);self.assertEqual([out[5]['rc'],out[6]['rc']],[-1,-1])

    # ---- registry ----
    def test_registry_round_trip_stable_ids_and_format(self):
        d=self.store()
        out=self.harness('regload',d,'regassign','Kinglet','regassign','Heron','regassign','Kinglet','regassign','bad name','reglookup','Heron','reglookup','Nope',
                         'regname',(1<<28)|2,'regname',2,'regname',(1<<28)|3,'regname',(1<<28),'regsave',d,'regload',d,'reglookup','Kinglet','regassign','Third','regsave',d)
        E=1<<28
        self.assertEqual(out[0],{'op':'regload','rc':0,'errno':0,'count':0})
        self.assertEqual([(o['rc'],o['id']) for o in out[1:5]],[(1,E|1),(1,E|2),(0,E|1),(-1,0)])
        self.assertEqual([o['id'] for o in out[5:7]],[E|2,0]);self.assertEqual([o['name'] for o in out[7:11]],['Heron',None,None,None])
        self.assertEqual(out[11]['rc'],0);self.assertEqual(out[12]['count'],2);self.assertEqual(out[13]['id'],E|1);self.assertEqual(out[14]['id'],E|3)
        f=d/'epic-ids.bin';data=f.read_bytes();self.assertEqual(os.stat(f).st_mode&0o777,0o600)
        body=b'EPID\x01\0\0\0'+struct.pack('<I',3)+b'\x07Kinglet\x05Heron\x05Third'
        self.assertEqual(data,body+struct.pack('<I',zlib.crc32(body)))
        self.assertEqual(sorted(p.name for p in d.iterdir()),['epic-ids.bin','epic-ids.lock'])

    def test_registry_rejects_corrupt_files(self):
        d=self.store();f=d/'epic-ids.bin'
        def rec_(body):return body+struct.pack('<I',zlib.crc32(body))
        good=rec_(b'EPID\x01\0\0\0'+struct.pack('<I',2)+b'\x01A\x01B')
        variants=[good[:-1],good+b'\0',b'',bytes([good[0]^1])+good[1:],good[:-4]+bytes([good[-4]^1])+good[-3:],rec_(b'EPID\x02\0\0\0'+struct.pack('<I',0)),
                  rec_(b'EPID\x01\0\1\0'+struct.pack('<I',0)),rec_(b'EPID\x01\0\0\0'+struct.pack('<I',3)+b'\x01A\x01B'),rec_(b'EPID\x01\0\0\0'+struct.pack('<I',1)+b'\x01A\x01B'),
                  rec_(b'EPID\x01\0\0\0'+struct.pack('<I',2)+b'\x01A\x01A'),rec_(b'EPID\x01\0\0\0'+struct.pack('<I',1)+b'\x00'),rec_(b'EPID\x01\0\0\0'+struct.pack('<I',1)+b'\x03a b'),
                  rec_(b'EPID\x01\0\0\0'+struct.pack('<I',1)+b'\x40'+b'a'*64),rec_(b'EPID\x01\0\0\0'+struct.pack('<I',1)+b'\x02a\0'),rec_(b'EPID\x01\0\0\0'+struct.pack('<I',20001))]
        for v in variants:
            f.write_bytes(v);os.chmod(f,0o600);o=self.harness('regload',d)[0];self.assertEqual((o['rc'],o['errno'],o['count']),(-1,22,0),v)
        f.write_bytes(good);self.assertEqual(self.harness('regload',d,'reglookup','B')[1]['id'],(1<<28)|2)
        os.chmod(f,0o644);self.assertEqual(self.harness('regload',d)[0]['rc'],-1);os.chmod(f,0o600)
        os.chmod(d,0o755);self.assertEqual(self.harness('regload',d)[0]['rc'],-1);os.chmod(d,0o700)

    def test_registry_limit_and_library_ids(self):
        d=self.store()
        out=self.harness('regload',d,'regfill','n',20000,'regassign','overflow','reglookup','n19999','regsave',d,'regload',d,'reglookup','n19999','regname',(1<<28)|20000,
                         'init',10,'page',self.file(page([rec('x1',NS1,C('1'))])),'assignids','regfree','regload',d,'regassign','x1','regfree','regload',self.store(),
                         'assignids','regassign','a','regsave',self.store())
        self.assertEqual((out[1]['ok'],out[1]['fresh'],out[1]['count']),(20000,20000,20000));self.assertEqual((out[2]['rc'],out[2]['id']),(-1,0))
        self.assertEqual(out[3]['id'],(1<<28)|20000);self.assertEqual((out[4]['rc'],out[5]['count'],out[6]['id'],out[7]['name']),(0,20000,(1<<28)|20000,'n19999'))
        self.assertEqual(out[10]['rc'],-1)  # full registry: no id for a new appName
        self.assertEqual(out[13]['rc'],-1)
        out=self.harness('regload',self.store(),'init',10,'page',self.file(page([rec('x1',NS1,C('1')),rec('x2',NS1,C('2'))])),'assignids','assignids','dump','assignids')
        self.assertEqual([out[3]['rc'],out[4]['rc']],[2,0]);self.assertEqual([g['id'] for g in out[5]['games']],[(1<<28)|1,(1<<28)|2])

    # ---- live protocol ----
    def route_full(self,catalog=None,library=None,refuse_batch=False,drop=()):
        catalog=catalog or fixture_catalog()
        pages=library or {None:json.loads((FIX/'library_page1.json').read_text()),'b2Zmc2V0PTM+/=':json.loads((FIX/'library_page2.json').read_text())}
        def route(req):
            if req.host==LIB and req.path=='/library/api/public/items':
                return jbody(pages[req.query.get('cursor',[None])[0]])
            if req.host==LAUNCHER and req.path=='/launcher/api/public/assets/Windows':
                return jbody(json.loads((FIX/'assets_windows.json').read_text()))
            if req.host==CATALOG and req.path.startswith('/catalog/api/shared/namespace/'):
                ns=req.path.split('/')[5];ids=req.query['id'][0].split(',')
                if refuse_batch and len(ids)>1:return jbody({'errorCode':'errors.com.epicgames.validation'},400)
                if ns not in catalog:return jbody({'errorCode':'errors.com.epicgames.catalog.not_found'},404)
                return jbody({i:catalog[ns][i] for i in ids if i in catalog[ns] and i not in drop})
            return jbody({'errorCode':'unknown'},500)
        return route

    def test_refresh_pages_assets_catalog_batches_and_headers(self):
        server=self.server(self.route_full())
        out=self.harness('init',100,'token',TOKEN,'locale','PL','pl','refresh','dump',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count'],out[1]['truncated']),(OK,5,0));g=self.games(out)
        self.assertEqual(sorted(g),['Heron','Kinglet','KingletDLC1','Origin_Game-2','a3f1c0de9b7e4c2a8d6f5e4d3c2b1a09'])
        self.assertEqual(g['Kinglet']['flags'],META|OFFLINE|OFFLINE_KNOWN|CLOUD|ASSET);self.assertEqual(g['KingletDLC1']['flags'],META|DLC|OFFLINE_KNOWN|ASSET)
        u=g['a3f1c0de9b7e4c2a8d6f5e4d3c2b1a09'];self.assertEqual((u['flags'],u['third_party'],u['cover']),(META|THIRD|WIDE|OFFLINE_KNOWN,UBI,CDN+NS2+'/wide.jpg'))
        self.assertEqual((g['Origin_Game-2']['flags'],g['Origin_Game-2']['third_party']),(META|THIRD|OVT,EA));self.assertEqual(g['Heron']['flags'],0)
        reqs=server.requests;targets=[(r.host,r.target) for r in reqs]
        self.assertEqual(targets[:3],[(LIB,'/library/api/public/items?includeMetadata=true'),(LIB,'/library/api/public/items?includeMetadata=true&cursor=b2Zmc2V0PTM%2B%2F%3D'),
                                      (LAUNCHER,'/launcher/api/public/assets/Windows?label=Live')])
        q='&includeDLCDetails=true&includeMainGameDetails=true&country=PL&locale=pl'
        self.assertEqual(targets[3:],[(CATALOG,'/catalog/api/shared/namespace/%s/bulk/items?id=%s,%s%s'%(NS1,C('1'),C('2'),q)),
                                      (CATALOG,'/catalog/api/shared/namespace/%s/bulk/items?id=%s%s'%(NS2,C('3'),q)),
                                      (CATALOG,'/catalog/api/shared/namespace/%s/bulk/items?id=%s%s'%(NS3,C('4'),q)),
                                      (CATALOG,'/catalog/api/shared/namespace/%s/bulk/items?id=%s%s'%(NS4,C('5'),q)),
                                      (CATALOG,'/catalog/api/shared/namespace/%s/bulk/items?id=%s%s'%(NS5,C('6'),q))])
        for r in reqs:
            self.assertEqual((r.method,r.headers['authorization'],r.headers['accept']),('GET','bearer '+TOKEN,'application/json'))
            self.assertEqual(r.raw.count(TOKEN.encode()),1)

    def test_refresh_reuses_the_catalog_cache_and_fetches_only_new_items(self):
        """Console 2026-10-26: 500+ games re-fetched the whole catalog on every sync. Known items come from epic-catalog.bin."""
        d=str(self.private_dir()) if hasattr(self,'private_dir') else tempfile.mkdtemp(dir=self.work);os.chmod(d,0o700)
        server=self.server(self.route_full())
        out=self.harness('init',100,'token',TOKEN,'catdir',d,'refresh','dump',server=server)
        first=self.games(out);self.assertEqual(len([r for r in server.requests if r.host==CATALOG]),5)
        self.assertTrue(os.path.exists(os.path.join(d,'epic-catalog.bin')))
        server2=self.server(self.route_full())
        out=self.harness('init',100,'token',TOKEN,'catdir',d,'refresh','dump',server=server2)
        second=self.games(out)
        # Only the item the catalog never answered (Heron, no metadata) is asked again.
        missing=[k for k in first if not first[k]['flags']&META]
        self.assertEqual(missing,['Heron'])
        # ... and the mod item the first sync dropped (mods are not cached): 2 of the 5 lookups.
        self.assertEqual(len([r for r in server2.requests if r.host==CATALOG]),2)
        for k in first:
            self.assertEqual({x:first[k][x] for x in ('flags','title','cover','hero','main','third_party')},
                             {x:second[k][x] for x in ('flags','title','cover','hero','main','third_party')},k)
        # After logout (cleared cache) the catalog is fetched again.
        server3=self.server(self.route_full())
        out=self.harness('init',100,'token',TOKEN,'catdir',d,'catclear','refresh',server=server3)
        self.assertEqual([o['rc'] for o in out if o['op']=='catclear'],[0]);self.assertEqual(len([r for r in server3.requests if r.host==CATALOG]),5)

    # ---- descriptions (2026-10-30, docs/GAME_DESCRIPTIONS.md) ----
    def test_catalog_descriptions_parsed_cached_and_looked_up(self):
        cats={C('1'):item(C('1'),'Kinglet',description='Kinglet',longDescription='<p>Długi <b>opis</b></p><ul><li>A</li></ul>'),
              C('2'):item(C('2'),'Heron',description='Krótki &amp; zwięzły',longDescription='Krótki & zwięzły'),
              C('3'):item(C('3'),'Plain'),C('4'):item(C('4'),'Long',description='x',longDescription='ż'*20000)}
        lib=page([rec('g%d'%i,NS1,C(str(i))) for i in range(1,5)])
        d=tempfile.mkdtemp(dir=self.work);os.chmod(d,0o700)
        out=self.harness('init',10,'page',self.file(lib),'catalog',self.file(cats),NS1,'descdump','catdir',d,'catsave','catdesc',NS1,C('1'),'catdesc',NS1,C('3'),
                         'catdesc',NS1,C('9'))
        g={x[0]:x[1:] for x in [o for o in out if o['op']=='descdump'][0]['games']}
        self.assertEqual(g['g1'],['','Długi opis\n\n– A'])                      # the title repeated as the description: dropped
        self.assertEqual(g['g2'],['Krótki & zwięzły',''])                        # longDescription = the short one: kept once
        self.assertEqual(g['g3'],['',''])
        self.assertTrue(g['g4'][1].endswith('…'));self.assertLessEqual(len(g['g4'][1].encode()),16383)
        c=[x for x in out if x['op']=='catdesc']
        self.assertEqual((c[0]['rc'],c[0]['short'],c[0]['full']),(0,'','Długi opis\n\n– A'))
        self.assertEqual((c[1]['rc'],c[1]['short'],c[1]['full']),(0,'',''))
        self.assertEqual(c[2]['rc'],2)
        data=open(os.path.join(d,'epic-catalog.bin'),'rb').read();self.assertEqual(data[:8],b'PS5ECAT3')
        # Loaded back from the cache: the same texts.
        out=self.harness('init',10,'page',self.file(lib),'catdir',d,'applycache','descdump')
        self.assertEqual({x[0]:x[1:] for x in out[-1]['games']},g)
        # A format 1 file (no descriptions) is not used: the next sync fetches the catalog again.
        open(os.path.join(d,'epic-catalog.bin'),'wb').write(b'PS5ECAT1'+data[8:])
        out=self.harness('init',10,'page',self.file(lib),'catdir',d,'applycache','catdesc',NS1,C('1'))
        self.assertEqual(out[-2]['applied'],0);self.assertEqual(out[-1]['rc'],1)

    def test_catalog_cache_keeps_its_language(self):
        """2026-11-02 (docs/GAME_DESCRIPTIONS.md): the cache records the locale of its answers; another language reuses nothing
        (the sync fetches the catalog again) and gives no description (rc 3); a format 2 file counts as pl-PL."""
        cats={C('1'):item(C('1'),'Kinglet',description='Krótki opis',longDescription='<p>Długi</p>')}
        lib=page([rec('g1',NS1,C('1'))])
        d=tempfile.mkdtemp(dir=self.work);os.chmod(d,0o700)
        out=self.harness('init',10,'page',self.file(lib),'catalog',self.file(cats),NS1,'catdir',d,'locale','PL','pl-PL','catsave','catlocale',
                         'catdesc',NS1,C('1'),'locale','PL','en-US','catdesc',NS1,C('1'))
        self.assertEqual([x['locale'] for x in out if x['op']=='catlocale'],['pl-PL'])
        c=[x for x in out if x['op']=='catdesc']
        self.assertEqual((c[0]['rc'],c[0]['short']),(0,'Krótki opis'));self.assertEqual((c[1]['rc'],c[1]['short']),(3,''))
        out=self.harness('init',10,'page',self.file(lib),'catdir',d,'locale','PL','en-US','applycache','locale','PL','pl-PL','applycache')
        self.assertEqual([x['applied'] for x in out if x['op']=='applycache'],[0,1])
        # A format 2 file (before 2026-11-02): no locale field, always fetched with pl-PL.
        data=open(os.path.join(d,'epic-catalog.bin'),'rb').read();n=int.from_bytes(data[16:18],'little');body=data[18+n:]
        import zlib;v2=b'PS5ECAT2'+data[8:12]+zlib.crc32(body).to_bytes(4,'little')+body
        open(os.path.join(d,'epic-catalog.bin'),'wb').write(v2)
        out=self.harness('init',10,'page',self.file(lib),'catdir',d,'catlocale','locale','PL','pl-PL','catdesc',NS1,C('1'),'locale','PL','en-US','catdesc',NS1,C('1'))
        self.assertEqual([x['locale'] for x in out if x['op']=='catlocale'],['pl-PL'])
        c=[x for x in out if x['op']=='catdesc'];self.assertEqual([x['rc'] for x in c],[0,3])

    def test_catalog_description_arena_limit(self):
        n=300;cats=[{'%032x'%i:item('%032x'%i,'G%d'%i,description='s%d'%i,longDescription=('a%d '%i)*4500) for i in range(k,k+150)} for k in (0,150)]
        lib=page([rec('g%d'%i,NS1,'%032x'%i) for i in range(n)])
        out=self.harness('init',n,'page',self.file(lib),'catalog',self.file(cats[0]),NS1,'catalog',self.file(cats[1]),NS1,'descdump')
        self.assertLessEqual(out[-1]['arena'],4*1024*1024)
        g={x[0]:x[1:] for x in out[-1]['games']}
        self.assertTrue(g['g0'][1].startswith('a0 a0'),g['g0'][:1]+[g['g0'][1][:40]])
        self.assertEqual(g['g%d'%(n-1)],['s%d'%(n-1),''])                         # past the arena: the short text only

    def test_catalog_batch_refused_or_partial_falls_back_to_single_ids(self):
        cat={NS1:{C(str(i)):item(C(str(i)),'G%d'%i) for i in range(1,5)}}
        lib={None:page([rec('g%d'%i,NS1,C(str(i))) for i in range(1,5)])}
        server=self.server(self.route_full(cat,lib,refuse_batch=True))
        out=self.harness('init',10,'items','fetchcatalog','dump',server=server)
        self.assertEqual(out[2]['rc'],OK);self.assertEqual([g['title'] for g in out[-1]['games']],['G1','G2','G3','G4'])
        self.assertEqual([len(r.query['id'][0].split(',')) for r in server.requests[1:]],[4,1,1,1,1])
        server=self.server(self.route_full(cat,lib,drop=(C('2'),)))
        out=self.harness('init',10,'items','fetchcatalog','dump',server=server)
        self.assertEqual([g['flags'] for g in out[-1]['games']],[META,0,META,META])
        self.assertEqual([r.query['id'][0] for r in server.requests[1:]],[','.join(C(str(i)) for i in range(1,5)),C('2')])

    def test_catalog_batches_respect_path_limit_and_batch_size(self):
        ids=['%032x'%i for i in range(20)];cat={NS1:{i:item(i,'x') for i in ids}}
        server=self.server(self.route_full(cat,{None:page([rec('g%d'%k,NS1,i) for k,i in enumerate(ids)])}))
        out=self.harness('init',30,'items','fetchcatalog','dump',server=server)
        self.assertTrue(all(g['flags']==META for g in out[-1]['games']))
        sizes=[len(r.query['id'][0].split(',')) for r in server.requests[1:]];self.assertEqual(sizes,[8,8,4])
        self.assertTrue(all(len(r.target)<=700 for r in server.requests))

    def test_paging_to_global_limit_stops_early(self):
        lib={None:page([rec('a%d'%i,NS1,C('1')) for i in range(1000)],'p1')}
        for p in range(1,10):lib['p%d'%p]=page([rec('a%d'%(p*1000+i),NS1,C('1')) for i in range(1000)],'p%d'%(p+1))
        server=self.server(self.route_full({},lib))
        out=self.harness('init',5000,'items','dump',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count'],out[-1]['truncated']),(TRUNC,5000,1));self.assertEqual(len(server.requests),5)

    def test_cursor_loop_and_page_cap(self):
        server=self.server(self.route_full({},{None:page([rec('a',NS1,C('1'))],'same'),'same':page([],'same')}))
        out=self.harness('init',10,'items',server=server);self.assertEqual(out[1]['rc'],E_PAGING);self.assertEqual(len(server.requests),2)
        n=[0]
        def endless(req):n[0]+=1;return jbody(page([],'c%d'%n[0]))
        server=self.server(endless)
        out=self.harness('init',10,'items',server=server);self.assertEqual(out[1]['rc'],E_PAGING);self.assertEqual(len(server.requests),200)

    def test_http_errors_auth_retries_and_limits(self):
        def fixed(resp):return lambda req:resp
        cases=[(jbody({'errorCode':'errors.com.epicgames.common.oauth.invalid_token'},401),E_AUTH,1),(jbody({},403),E_AUTH,1),
               (jbody({},404),E_RESP,1),(jbody({},429),E_THROTTLED,3),(jbody({},503),E_SERVER,3),(response(200,b'{"records":[}'),E_RESP,1),
               (b'HTTP/1.1 200 OK\r\nContent-Length: 4194305\r\n\r\n',LIMIT,1),(None,-1,3)]
        for resp,rc,attempts in cases:
            server=self.server(fixed(resp));out=self.harness('init',10,'items',server=server)
            self.assertEqual((out[1]['rc'],len(server.requests)),(rc,attempts),resp)
        seq=[jbody({},502),jbody({},429),jbody(page([rec('a',NS1,C('1'))]))]
        server=self.server(lambda req:seq.pop(0));out=self.harness('init',10,'items',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count'],len(server.requests)),(OK,1,3))
        out=self.harness('init',10,'items','fetchassets','fetchcatalog','refresh','entitlements',port=self.closed_port())
        self.assertEqual([o['rc'] for o in out[1:]],[-1,-1,OK,-1,E_ARG])  # catalog on an empty library does no IO

    def test_bad_request_arguments_do_no_io(self):
        port=self.closed_port()
        out=self.harness('init',10,'token','-','items','token','a b','items','token','x'*8193,'items','token','x'*8192,'locale','pl','-','items',
                         'locale','-','pl_PL','items','locale','-','PL','items','locale','US','en-us','items','entinit',5,'token','t','locale','-','-',
                         'account','0123','entitlements','account',ACCOUNT.upper(),'entitlements',port=port)
        self.assertEqual([o['rc'] for o in out if o['op'] in ('items','entitlements')],[E_ARG]*9)

    def test_wrong_certificate_and_cancel(self):
        server=self.server(self.route_full(),leaf='wrong');out=self.harness('init',10,'items',server=server);self.assertEqual(out[1]['rc'],CERTIFICATE)
        server=self.server(self.route_full());out=self.harness('init',10,'cancel','items','reset','refresh',server=server)
        self.assertEqual((out[1]['rc'],out[2]['rc'],out[2]['count']),(CANCELLED,OK,5))
        def slow(req):time.sleep(1.5);return jbody({},503)
        server=self.server(slow);out=self.harness('init',10,'backoff','2000','cancelafter','300','items',server=server)
        self.assertEqual(out[1]['rc'],CANCELLED)

    def test_refresh_keeps_items_when_catalog_fails(self):
        base=self.route_full()
        def route(req):return jbody({},401) if req.host==CATALOG else base(req)
        server=self.server(route);out=self.harness('init',10,'refresh','dump',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count']),(E_AUTH,6));self.assertEqual(self.games(out)['Kinglet']['flags'],ASSET)  # mods are only known from the catalog

    def test_refresh_catalog_server_errors_and_malformed_answers(self):
        base=self.route_full()
        for resp,rc,calls in [(jbody({},503),E_SERVER,3),(response(200,b'{"x":'),E_RESP,1),(jbody([]),E_RESP,1)]:
            def route(req,resp=resp):return resp if req.host==CATALOG else base(req)
            server=self.server(route);out=self.harness('init',10,'refresh',server=server)
            self.assertEqual((out[1]['rc'],out[1]['count']),(rc,6));self.assertEqual(sum(r.host==CATALOG for r in server.requests),calls)

    def test_worst_case_request_fits_transport(self):
        cursor='+/='*85;token='A'*8192  # 255-char cursor, every byte percent-encoded, longest accepted token (eg1 JWT: 4355 B seen live)
        server=self.server(self.route_full({},{None:page([rec('a',NS1,C('1'))],cursor),cursor:page([rec('b',NS1,C('2'))])}))
        out=self.harness('init',10,'token',token,'items',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count']),(OK,2));self.assertEqual(len(server.requests),2)
        self.assertEqual(server.requests[1].query['cursor'],[cursor]);self.assertEqual(server.requests[1].headers['authorization'],'bearer '+token)

    def test_transport_hook(self):
        port=self.closed_port();one=self.file(page([rec('a',NS1,C('1')),rec('b',NS1,C('2'))],''))
        out=self.harness('backoff',5,'init',10,'hook',401,'-','items','hook',503,'-','items','hook',200,one,'items','hook',200,self.file(b'[]'),'fetchassets',
                         'hook',422,'-','fetchcatalog','dump','hook',200,self.file(b'[]'),'account',ACCOUNT,'entinit',5,'entitlements','unhook','items',port=port)
        calls=[o for o in out if o['op']=='hookcall'];res=[o for o in out if o['op'] in ('items','fetchassets','fetchcatalog','entitlements')]
        self.assertEqual([o['rc'] for o in res],[E_AUTH,E_SERVER,OK,OK,OK,OK,-1])
        self.assertEqual(res[2]['count'],2);dump=[o for o in out if o['op']=='dump'];self.assertEqual([g['flags'] for g in dump[0]['games']],[0,0])
        self.assertTrue(all(c['extra']=='Authorization: bearer tok\r\n' for c in calls))
        self.assertEqual([(c['host'],c['limit']) for c in calls[:6]],[(LIB,4194304)]*5+[(LAUNCHER,8388608)])
        self.assertEqual(calls[0]['path'],'/library/api/public/items?includeMetadata=true')
        cat=[c['path'] for c in calls if c['host']==CATALOG];self.assertEqual(len(cat),3)  # batch refused (422) -> one request per id
        self.assertIn('id=%s,%s&'%(C('1'),C('2')),cat[0]);self.assertIn('id=%s&'%C('1'),cat[1]);self.assertIn('id=%s&'%C('2'),cat[2])
        self.assertEqual(calls[-1]['path'],'/entitlement/api/account/%s/entitlements?start=0&count=1000'%ACCOUNT)

    def test_assign_ids_with_full_registry_keeps_known_ids(self):
        d=self.store()
        out=self.harness('regload',d,'regfill','n',19999,'regassign','known','init',10,'page',self.file(page([rec('new',NS1,C('1')),rec('known',NS1,C('2'))])),'assignids','dump')
        self.assertEqual(out[2]['id'],(1<<28)|20000);self.assertEqual(out[5]['rc'],-1)
        self.assertEqual([g['id'] for g in out[-1]['games']],[0,(1<<28)|20000])

    def test_entitlements_paging(self):
        def ent(i):return {'id':'e%d'%i,'namespace':NS1,'catalogItemId':'%032x'%i,'status':'ACTIVE','active':True}
        def route(req):
            self.assertEqual((req.host,req.path),(ENT,'/entitlement/api/account/%s/entitlements'%ACCOUNT))
            start=int(req.query['start'][0]);self.assertEqual(req.query['count'],['1000'])
            return jbody([ent(i) for i in range(start,min(start+1000,2003))])
        server=self.server(route);out=self.harness('entinit',5000,'account',ACCOUNT,'entitlements',server=server)
        self.assertEqual((out[1]['rc'],out[1]['entitlements']),(OK,2003));self.assertEqual([r.query['start'][0] for r in server.requests],['0','1000','2000'])
        server=self.server(route);out=self.harness('entinit',1500,'account',ACCOUNT,'entitlements','entdump',server=server)
        self.assertEqual((out[1]['rc'],out[1]['entitlements'],out[2]['truncated']),(TRUNC,1500,1));self.assertEqual(len(server.requests),2)


if __name__=='__main__':
    unittest.main()
