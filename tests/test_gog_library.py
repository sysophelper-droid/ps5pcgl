"""GOG library client (src/gog_library.c, GOG_DESIGN §2, §9): getFilteredProducts pages, products?ids= batches of 50,
Windows / DLC / pack classification, image URL pinning and the product id <-> game id registry gog-ids.bin. The network
part runs against a local fake TLS embed.gog.com / api.gog.com (throwaway CA, connections redirected to 127.0.0.1, SNI
and hostname verification keep the real names). The C runs in an ASan/UBSan harness; the managed memory counter must
return to 0 and the module never prints."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'));sys.path.insert(0,str(ROOT/'tests'))
import network_deps  # noqa: E402
from gog_fake import FakeServer,make_certs,response,trust_source  # noqa: E402

SOURCES=['gog_library.c','html_text.c','gog_json.c','steam_transport.c','steam_wire.c','memory_budget.c','net_platform.c','tls_platform.c',
         'private_store.c','settings_platform.c','contract_json.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
HOSTS=['embed.gog.com','api.gog.com']
OK,TRUNC,CANCELLED,LIMIT=0,1,-2,-7
E_ARG,E_AUTH,E_RESP,E_THROTTLED,E_SERVER=-50,-51,-52,-53,-54
DLC,WIN,UNSUP,WIDE,META,LISTED=1,2,4,8,16,128
UA='GOGGalaxyClient/2.0.75.1 (Windows_32bit)'
TOKEN='gog.ACCESS-token_1'
GOG_PROVIDER=2


def gid(n):return (GOG_PROVIDER<<28)|n


def product(pid,title='Gra',win=True,**over):
    p={'isGalaxyCompatible':True,'tags':[],'id':pid,'availability':{'isAvailable':True,'isAvailableInAccount':True},'title':title,
       'image':'//images-1.gog.com/5c5f2b3a0c1f6d2e8b9a'+str(pid),'url':'/game/x','worksOn':{'Windows':win,'Mac':False,'Linux':False},
       'category':'rpg','rating':0,'isComingSoon':False,'isMovie':False,'isGame':True,'slug':'x','updates':0,'isNew':False,'dlcCount':0,'isHidden':False}
    p.update(over);return {k:v for k,v in p.items() if v is not Ellipsis}


def page(products,total=1,**over):
    b={'sortBy':None,'page':1,'totalProducts':len(products),'totalPages':total,'productsPerPage':100,'contentSystemCompatibility':None,
       'moviesCount':0,'tags':[],'products':products,'updatedProductsCount':0,'hiddenUpdatedProductsCount':0,'appliedFilters':{'tags':None},'hasHiddenProducts':False}
    b.update(over);return b


def detail(pid,game_type='game',windows=True,installers=('windows',),logo2x=True,**over):
    d={'id':pid,'title':'Detail %d'%pid,'purchase_link':'x','slug':'x','content_system_compatibility':{'windows':windows,'osx':False,'linux':False},
       'languages':{'en':'English'},'links':{},'in_development':{'active':False},'is_secret':False,'is_installable':True,'game_type':game_type,'is_pre_order':False,
       'release_date':None,'images':{'background':'//images-4.gog.com/bg%d.jpg'%pid,'logo':'//images-2.gog.com/l%d_glx_logo.jpg'%pid,
                                      'logo2x':'//images-3.gog.com/l%d_glx_logo_2x.jpg'%pid,'icon':'//images-1.gog.com/i.png','sidebarIcon':'//x'},
       'downloads':{'installers':[{'id':'i%d'%k,'os':os_,'language':'en','version':'1','total_size':1} for k,os_ in enumerate(installers)],'patches':[],'language_packs':[],'bonus_content':[]}}
    if not logo2x:del d['images']['logo2x']
    d.update(over);return d


def jresp(obj,status=200):return response(status,json.dumps(obj).encode())


class GogLibraryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();work=cls.work=Path(cls.tmp.name);source,archive=network_deps.build(host=True)
        cls.certs=work/'certs';cls.certs.mkdir();make_certs(cls.certs,HOSTS)
        trust=work/'trust.c';trust.write_text(trust_source(cls.certs))
        cls.exe=work/'gog_library_asan'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
                        '-DSTEAM_TRANSPORT_TEST=1','-DGOG_LIBRARY_TEST=1','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(trust),str(ROOT/'tests/gog_library_harness.c'),*[str(ROOT/'src'/f) for f in SOURCES],str(archive),'-o',str(cls.exe)],check=True)
        cls.n=0

    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()

    def file(self,obj):
        type(self).n+=1;p=self.work/('f%d.json'%self.n)
        p.write_bytes(obj if isinstance(obj,bytes) else json.dumps(obj).encode());return str(p)

    def harness(self,*ops,server=None):
        if server:ops=('connect',str(server.port),'backoff',1,'token',TOKEN,*ops)
        r=subprocess.run([str(self.exe),*map(str,ops)],capture_output=True,text=True,env=ENV,timeout=300)
        if server:server.close()
        self.assertEqual(r.returncode,0,r.stdout+r.stderr[-6000:])
        self.assertEqual(r.stderr,'')
        lines=[json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1],{'memory_current':0})
        return [x for x in lines[:-1] if x['op'] not in ('connect','backoff','token','cancel','classify','regfree')]

    def server(self,route):return FakeServer(self.certs,route)

    # ---- public descriptions (2026-10-30, docs/GAME_DESCRIPTIONS.md) ----
    def test_description_parser(self):
        doc=lambda pid,lead,full:{'id':pid,'title':'X','description':{'lead':lead,'full':full,'whats_cool_about_it':''}}
        html='\n\n<p>\nWiedźmin to gra\xa0<br>\n<br>\nGeralt</p>\n<ul>\n\t<li><strong>Dialogi:</strong> nowe\n </li>\n\t<li>Mapy</li>\n</ul><img src="x.jpg"><hr><p>Koniec</p>'
        out=self.harness('pdesc',self.file(doc(1207658924,'<p>Wiedźmin <b>to</b><br>gra</p>',html)),1207658924)[0]
        self.assertEqual((out['rc'],out['lead'],out['full']),(0,'Wiedźmin to gra','Wiedźmin to gra\n\nGeralt\n\n– Dialogi: nowe\n– Mapy\n\nKoniec'))
        out=self.harness('pdesc',self.file(doc('1207658924','','<p>Tylko pełny</p>')),1207658924)[0]
        self.assertEqual((out['rc'],out['lead'],out['full']),(0,'','Tylko pełny'))
        self.assertEqual(self.harness('pdesc',self.file(doc(1207658924,' ','<img src=x>')),1207658924)[0]['rc'],-8)      # NOT_FOUND
        self.assertEqual(self.harness('pdesc',self.file({'id':1207658924}),1207658924)[0]['rc'],-8)
        self.assertEqual(self.harness('pdesc',self.file(doc(5,'a','b')),1207658924)[0]['rc'],-6)                      # another product
        for bad in (b'',b'{',b'[]',b'{"id":1} x'):self.assertEqual(self.harness('pdesc',self.file(bad),1)[0]['rc'],-6,bad)
        self.assertEqual(self.harness('pdesc',self.file(b'{"id":1,"x":"'+b'a'*(1024*1024)+b'"}'),1)[0]['rc'],LIMIT)
        out=self.harness('pdesc',self.file(doc(7,'<p>'+'ąę '*1000+'</p>','<p>'+'żółw '*9000+'</p>')),7)[0]
        self.assertTrue(out['lead'].endswith('…') and out['full'].endswith('…'))
        self.assertLessEqual(len(out['lead'].encode()),1023);self.assertLessEqual(len(out['full'].encode()),16383)

    def test_description_request_polish_then_english(self):
        seen=[]
        def route(req):
            q=dict(req.pairs);seen.append((req.path,q,req.headers.get('authorization')))
            if req.path=='/products/404':return response(404,b'{}')
            if req.path=='/products/503':return response(503,b'{}')
            lead='' if q.get('locale')=='pl-PL' else '<p>English</p>'
            return response(200,{'id':1207658924,'description':{'lead':lead,'full':lead}})
        s=self.server(route)
        out=self.harness('desc',1207658924,'desc',404,'desc',503,server=s)
        self.assertEqual((out[0]['rc'],out[0]['lead'],out[0]['full'],out[0]['mem']),(0,'English','English',0))
        self.assertEqual([x['rc'] for x in out[1:]],[-8,-1])
        self.assertEqual([(p,q['locale'],q['expand']) for p,q,_ in seen[:2]],[('/products/1207658924','pl-PL','description'),('/products/1207658924','en-US','description')])
        self.assertTrue(all(a is None for _,_,a in seen))                       # public: never the account's token
        self.assertEqual(s.sni[0],'api.gog.com')
        seen.clear()                                                             # 2026-11-02: the app in English asks en-US only
        out=self.harness('desc_en',1207658924,server=self.server(route))
        self.assertEqual((out[0]['rc'],out[0]['lead']),(0,'English'))
        self.assertEqual([q['locale'] for _,q,_ in seen],['en-US'])

    # ---- image URLs ----
    def test_image_url_pinning(self):
        good=[('//images-1.gog.com/abc_196.jpg','https://images-1.gog.com/abc_196.jpg'),
              ('//images-2.gog-statics.com/37d4_glx_logo_2x.jpg','https://images-2.gog-statics.com/37d4_glx_logo_2x.jpg'),
              ('//images-4.gog-statics.com/82ec.png','https://images-4.gog-statics.com/82ec.png'),('https://images.gog-statics.com/a/b-c.png','https://images.gog-statics.com/a/b-c.png'),
              ('//images.gog.com/5c5f2b3a','https://images.gog.com/5c5f2b3a')]
        bad=['//images-5.gog.com/a.jpg','//images-5.gog-statics.com/a.jpg','//images-1.gog-statics.com.evil/a','http://images-1.gog.com/a.jpg','//images-1.gog.com.evil/a','//images-1.gog.com/','//images-1.gog.com/a/../b','//images-1.gog.com/a//b',
             '//images-1.gog.com/a?x=1','//images-1.gog.com/a b','//images-1.gog.com/%2e','images-1.gog.com/a','//images-1.gog.com/'+'a'*240]
        out=self.harness(*[x for u,_ in good for x in ('url',u)],*[x for u in bad for x in ('url',u)])
        for (u,want),o in zip(good,out):self.assertEqual((o['rc'],o['url']),(0,want),u)
        for u,o in zip(bad,out[len(good):]):self.assertEqual((o['rc'],o['url']),(-1,''),u)

    # ---- parsers ----
    def test_filtered_page_filters_and_normalises(self):
        prods=[product(1207658930,'Wiedźmin 2\u0007 '),product(2005648906,'Mac only',win=False),product(1,'Film',isMovie=True),product(2,'Not game',isGame=False),
               product(1207658930,'dup'),product(0,'zero'),product(-5,'neg'),product(1.5,'frac'),product(2**53,'big'),product('1207658931','string id'),product('0123','lead'),
               product(3,'x'*200),product(4,'é'*100),product(5,'img',image='//evil.example/x'),product(6,'noworks',worksOn=...)]
        out=self.harness('init',100,'page',self.file(page(prods,total=3)),'dump')
        self.assertEqual(out[0]['rc'],0);self.assertEqual((out[1]['rc'],out[1]['total'],out[1]['skipped']),(OK,3,8))
        games=out[2]['games'];by={g['product']:g for g in games}
        self.assertEqual([g['product'] for g in games],[1207658930,2005648906,1207658931,3,4,5,6])
        self.assertEqual(by[1207658930]['title'],'Wiedźmin 2');self.assertEqual(by[1207658930]['flags'],LISTED|WIN)
        self.assertEqual(by[1207658930]['image'],'https://images-1.gog.com/5c5f2b3a0c1f6d2e8b9a1207658930')
        self.assertEqual(by[2005648906]['flags'],LISTED);self.assertEqual(by[3]['title'],'x'*127)
        self.assertEqual(by[4]['title'],'é'*63);self.assertEqual(by[5]['image'],'');self.assertEqual(by[6]['flags'],LISTED)
        for g in games:self.assertEqual((g['id'],g['main'],g['logo'],g['background']),(0,0,'',''))

    def test_filtered_page_rejects_malformed_documents_and_truncates(self):
        for doc in [b'',b'[]',b'{"products":[]}',json.dumps(page([],total=-1)).encode(),json.dumps(page([],total=1.5)).encode(),json.dumps(page([],total='2')).encode(),
                    json.dumps(page([])).encode()+b'x',json.dumps(page([])).encode()[:-1],b'{"totalPages":1,"products":{}}',b'{"totalPages":1,"products":[]}\x00']:
            out=self.harness('init',10,'page',self.file(doc))
            self.assertEqual((out[1]['rc'],out[1]['count']),(E_RESP,0),doc[:60])
        out=self.harness('init',2,'page',self.file(page([product(10),product(11),product(12)])))
        self.assertEqual((out[1]['rc'],out[1]['count']),(TRUNC,2))
        out=self.harness('init',0,'init',10001,'init',10000);self.assertEqual([o['rc'] for o in out],[-1,-1,0])

    def test_products_classification_dlc_packs_and_images(self):
        prods=[product(100,'Base'),product(200,'Mac game',win=False),product(300,'DLC'),product(400,'Pack'),product(500,'Mac but installer',win=False),product(600,'No meta',win=False),product(700,'Old logo')]
        details=[detail(100,expanded_dlcs=[{'id':300}]),detail(200,windows=False,installers=('mac',)),detail(300,'dlc'),detail(400,'pack'),
                 detail(500,windows=False,installers=('mac','windows')),detail(700,logo2x=False),detail(999,'game'),{'id':'bad'},'x']
        out=self.harness('init',20,'page',self.file(page(prods)),'products',self.file(details),'classify','dump')
        self.assertEqual((out[2]['rc'],out[2]['matched'],out[2]['count']),(0,6,6))
        by={g['product']:g for g in out[3]['games']};self.assertNotIn(400,by)
        self.assertEqual(by[100]['flags'],LISTED|WIN|META|WIDE);self.assertEqual(by[100]['logo'],'https://images-3.gog.com/l100_glx_logo_2x.jpg')
        self.assertEqual(by[100]['background'],'https://images-4.gog.com/bg100.jpg')
        self.assertEqual(by[200]['flags'],LISTED|META|WIDE|UNSUP)
        self.assertEqual((by[300]['flags'],by[300]['main']),(LISTED|WIN|META|WIDE|DLC,100))
        self.assertEqual(by[500]['flags'],LISTED|META|WIDE|WIN)
        self.assertEqual(by[600]['flags'],LISTED|UNSUP)
        self.assertEqual(by[700]['logo'],'https://images-2.gog.com/l700_glx_logo.jpg')
        self.assertEqual(by[100]['title'],'Base')   # listing title wins
        # dlcs.products link form, DLC listed before its game
        out=self.harness('init',5,'page',self.file(page([product(31,'D'),product(30,'G')])),'products',self.file([detail(31,'dlc'),detail(30,dlcs={'products':[{'id':31}]})]),'dump')
        self.assertEqual({g['product']:g['main'] for g in out[3]['games']},{31:30,30:0})
        for doc in [b'{}',b'',b'[1,2]x']:
            out=self.harness('init',5,'products',self.file(doc));self.assertEqual(out[1]['rc'],E_RESP)

    def test_products_limits_and_linear_lookup(self):
        # review stage 1, item 5: DLC lists and answer size are bounded (checked before any change), lookups are hashed
        prods=[product(10,'A'),product(20,'B'),product(30,'C')]
        many=[{'id':1000000+k} for k in range(2000)]+[{'id':30}]
        out=self.harness('init',5,'page',self.file(page(prods)),'products',self.file([detail(10,expanded_dlcs=many),detail(30,'dlc')]),'dump',
                         'products',self.file([detail(20,'pack',expanded_dlcs=many+[{'id':1}])]),'products',self.file([detail(20,dlcs={'products':many+[1]})]),
                         'products',self.file([detail(20,'pack')]+[detail(10)]*100),'dump')
        self.assertEqual(out[2]['rc'],E_RESP)   # 2001 DLC entries
        self.assertEqual(out[1]['count'],3);self.assertTrue(all(g['flags']==LISTED|WIN and g['main']==0 for g in out[3]['games']))
        self.assertEqual([o['rc'] for o in out[4:7]],[E_RESP,E_RESP,E_RESP]);self.assertEqual([g['product'] for g in out[7]['games']],[10,20,30])
        many=many[:1999]+[{'id':30}]   # exactly GOG_DLCS_MAX
        out=self.harness('init',5,'page',self.file(page(prods)),'products',self.file([detail(20,'pack'),detail(10,expanded_dlcs=many),detail(30,'dlc')]),'dump')
        self.assertEqual((out[2]['rc'],out[2]['matched'],out[2]['count']),(0,3,2))
        self.assertEqual([(g['product'],g['main']) for g in out[3]['games']],[(10,0),(30,10)])   # pack removed after linking, order kept
        # full library: 10 000 records, one page; DLC links resolved through the index
        big=[{'id':5000000+k,'title':'G','worksOn':{'Windows':True}} for k in range(10000)]
        details=[detail(5000000+k,expanded_dlcs=[{'id':5005000+k*40+j} for j in range(40)]) for k in range(100)]
        out=self.harness('init',10000,'page',self.file(page(big)),'products',self.file(details),'stats')
        self.assertEqual((out[1]['count'],out[2]['rc'],out[2]['matched']),(10000,0,100))
        self.assertEqual(out[3]['dlc_linked'],4000)

    # ---- network ----
    def assert_get(self,req,host,path):
        self.assertEqual((req.method,req.host,req.target),('GET',host,path))
        self.assertEqual((req.headers['authorization'],req.headers['user-agent'],req.headers['accept']),('Bearer '+TOKEN,UA,'application/json'))

    def test_refresh_pages_and_product_batches(self):
        pages={1:[product(1000+k) for k in range(100)],2:[product(2000+k) for k in range(100)],3:[product(3000+k,win=False) for k in range(20)]}
        def route(req):
            if req.host=='embed.gog.com':
                return jresp(page(pages[int(req.query['page'][0])],total=3))
            ids=[int(x) for x in req.query['ids'][0].split(',')]
            return jresp([detail(i,windows=i<3000,installers=()) for i in ids])
        server=self.server(route)
        out=self.harness('init',1000,'refresh','dump',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count']),(0,220))
        reqs=server.requests;self.assertEqual(len(reqs),3+5)
        for n in range(3):self.assert_get(reqs[n],'embed.gog.com','/account/getFilteredProducts?mediaType=1&page=%d'%(n+1))
        sizes=[]
        for r in reqs[3:]:
            self.assertEqual((r.host,r.path,r.query['expand']),('api.gog.com','/products',['downloads,expanded_dlcs']))
            self.assertEqual(r.headers['authorization'],'Bearer '+TOKEN);sizes.append(len(r.query['ids'][0].split(',')))
        self.assertEqual(sizes,[50,50,50,50,20])
        games=out[2]['games'];self.assertEqual(sum(1 for g in games if g['flags']&UNSUP),20);self.assertTrue(all(g['flags']&META for g in games))

    def test_paging_stops_on_empty_page_and_shrinking_total(self):
        def route(req):
            p=int(req.query['page'][0]);return jresp(page([product(p*10)] if p<3 else [],total=9))
        server=self.server(route);out=self.harness('init',50,'pages',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count']),(0,2));self.assertEqual(len(server.requests),3)
        def route2(req):
            p=int(req.query['page'][0]);return jresp(page([product(p*10)],total=5 if p==1 else 2))
        server=self.server(route2);out=self.harness('init',50,'pages',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count']),(0,2));self.assertEqual(len(server.requests),2)
        server=self.server(lambda req:jresp(page([],total=0)));out=self.harness('init',50,'refresh',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count']),(0,0));self.assertEqual(len(server.requests),1)

    def test_page_limit_truncates(self):
        server=self.server(lambda req:jresp(page([product(int(req.query['page'][0]))],total=500)))
        out=self.harness('init',1000,'pages',server=server)
        self.assertEqual((out[1]['rc'],out[1]['count'],out[1]['truncated']),(TRUNC,100,1));self.assertEqual(len(server.requests),100)

    def test_http_errors_retries_and_limits(self):
        server=self.server(lambda req:response(401,b'{}'));out=self.harness('init',5,'pages',server=server)
        self.assertEqual(out[1]['rc'],E_AUTH);self.assertEqual(len(server.requests),1)
        server=self.server(lambda req:response(429,b''));out=self.harness('init',5,'pages',server=server)
        self.assertEqual(out[1]['rc'],E_THROTTLED);self.assertEqual(len(server.requests),3)
        state={'n':0}
        def flaky(req):
            state['n']+=1;return response(503,b'') if state['n']==1 else jresp(page([product(7)]))
        server=self.server(flaky);out=self.harness('init',5,'pages',server=server);self.assertEqual((out[1]['rc'],out[1]['count']),(0,1))
        big=json.dumps(page([product(7,title='t',slug='s'*(4*1024*1024))])).encode()
        server=self.server(lambda req:response(200,big));out=self.harness('init',5,'pages',server=server);self.assertEqual(out[1]['rc'],LIMIT)
        server=self.server(lambda req:response(200,b'<html>'));out=self.harness('init',5,'pages',server=server);self.assertEqual(out[1]['rc'],E_RESP)
        # products: 404 = no metadata, 403 = auth
        def r404(req):return jresp(page([product(8)])) if req.host=='embed.gog.com' else response(404,b'')
        out=self.harness('init',5,'refresh','dump',server=self.server(r404));self.assertEqual((out[1]['rc'],out[2]['games'][0]['flags']),(0,LISTED|WIN))
        def r403(req):return jresp(page([product(8)])) if req.host=='embed.gog.com' else response(403,b'')
        out=self.harness('init',5,'refresh',server=self.server(r403));self.assertEqual((out[1]['rc'],out[1]['count']),(E_AUTH,1))
        out=self.harness('init',5,'cancel','pages');self.assertEqual(out[1]['rc'],CANCELLED)
        out=self.harness('token','a b','init',5,'pages','token','x'*2049,'pages');self.assertEqual([o['rc'] for o in out[1:]],[E_ARG,E_ARG])

    # ---- registry ----
    def test_registry_numbers_are_stable_and_never_reused(self):
        with tempfile.TemporaryDirectory() as d:
            os.chmod(d,0o700)
            out=self.harness('regload',d,'regassign',1207658930,'regassign',2147483647,'regassign',1207658930,'regassign',0,'regassign',2**53,
                             'reglookup',2147483647,'regproduct',gid(2),'regproduct',gid(3),'regproduct',2,'regsave',d,'regload',d,'reglookup',1207658930,'regassign',5,'regsave',d)
            self.assertEqual([(o.get('rc'),o.get('id')) for o in out[1:6]],[(1,gid(1)),(1,gid(2)),(0,gid(1)),(-1,0),(-1,0)])
            self.assertEqual(out[6]['id'],gid(2));self.assertEqual([o['product'] for o in out[7:10]],[2147483647,0,0])
            self.assertEqual((out[11]['rc'],out[11]['count'],out[12]['id'],out[13]['id']),(0,2,gid(1),gid(3)))
            blob=(Path(d)/'gog-ids.bin').read_bytes();self.assertEqual(blob[:8],b'GGID\x01\x00\x00\x00')
            self.assertEqual(struct.unpack('<I',blob[8:12])[0],3);self.assertEqual(blob[12:-4],b'\x0a1207658930\x0a2147483647\x015')
            self.assertEqual(struct.unpack('<I',blob[-4:])[0],zlib.crc32(blob[:-4]))
            (Path(d)/'gog-ids.bin').write_bytes(blob[:-1]+bytes([blob[-1]^1]))
            out=self.harness('regload',d);self.assertEqual((out[0]['rc'],out[0]['errno']),(-1,22))
            for count,body in [(2,b'\x017\x017'),(1,b'\x03007'),(1,b'\x0bgog-dep:a b'),(1,b'\x08gog-dep:'),(1,b'\x04MSVC'),(1,b'\x40'+b'1'*64),(2,b'\x017\x05'),
                               (1,b'\x017extra'),(2,b'\x017'),(1,b'\x00')]:   # duplicate, non-canonical, bad dep, no prefix, too long, truncated, trailing, count
                bad=b'GGID\x01\x00\x00\x00'+struct.pack('<I',count)+body;(Path(d)/'gog-ids.bin').write_bytes(bad+struct.pack('<I',zlib.crc32(bad)))
                out=self.harness('regload',d);self.assertEqual(out[0]['rc'],-1,body)

    def test_registry_text_keys_share_one_numbering(self):
        # GOG_DESIGN §2.3/§3.8: a dependency package "gog-dep:<id>" is numbered in the same registry as products
        with tempfile.TemporaryDirectory() as d:
            os.chmod(d,0o700)
            out=self.harness('regload',d,'regassign',1207658930,'regassignkey','gog-dep:MSVC2017','regassignkey','1207658930','regassignkey','gog-dep:MSVC2017',
                             'regassign',5,'regkey',gid(2),'regproduct',gid(2),'regproduct',gid(3),'reglookupkey','gog-dep:MSVC2017','reglookupkey','5',
                             *[x for k in ['gog-dep:','gog-dep:a b','gog-dep:a/b','MSVC2017','0123','9007199254740992','x'*64,'gog-dep:'+'a'*56,''] for x in ('regassignkey',k)],
                             'regassignkey','gog-dep:'+'a'*55,'regsave',d,'regload',d,'regkey',gid(2),'regkey',gid(4),'regkey',gid(5),'regkey',5)
            self.assertEqual([(o['rc'],o['id']) for o in out[1:6]],[(1,gid(1)),(1,gid(2)),(0,gid(1)),(0,gid(2)),(1,gid(3))])
            self.assertEqual((out[6]['key'],out[7]['product'],out[8]['product'],out[9]['id'],out[10]['id']),('gog-dep:MSVC2017',0,5,gid(2),gid(3)))
            self.assertEqual([o['rc'] for o in out[11:20]],[-1]*9)
            self.assertEqual((out[20]['rc'],out[20]['id']),(1,gid(4)))
            self.assertEqual((out[22]['rc'],out[22]['count']),(0,4))
            self.assertEqual([o['key'] for o in out[23:27]],['gog-dep:MSVC2017','gog-dep:'+'a'*55,'',''])

    def test_registry_limit_and_assign_ids(self):
        with tempfile.TemporaryDirectory() as d:
            os.chmod(d,0o700)
            out=self.harness('regload',d,'regfill',3000000000,20000,'regassign',1,'regsave',d,'regload',d,'reglookup',3000019999)
            self.assertEqual((out[1]['fresh'],out[1]['count']),(20000,20000));self.assertEqual(out[2]['rc'],-1)
            self.assertEqual((out[4]['rc'],out[4]['count'],out[5]['id']),(0,20000,gid(20000)))
        with tempfile.TemporaryDirectory() as d:
            os.chmod(d,0o700)
            out=self.harness('regload',d,'regassign',2005648906,'init',5,'page',self.file(page([product(1207658930),product(2005648906)])),'assignids','assignids','dump')
            self.assertEqual([o['rc'] for o in out if o['op']=='assignids'],[1,0])
            self.assertEqual([(g['product'],g['id']) for g in out[-1]['games']],[(1207658930,gid(2)),(2005648906,gid(1))])

    # ---- stage 2: owned DLC, sync, catalog cache ----
    def test_owned_parser_limits(self):
        out=self.harness('owned',self.file({'owned':[5,'6',5,0,-1,2**53,7]}),'owned',self.file({'owned':list(range(1,10))}),'owned',self.file({'x':[]}),
                         'owned',self.file(b'{"owned":[1]}x'))
        self.assertEqual((out[0]['rc'],out[0]['ids']),(0,[5,6,7]))
        self.assertEqual([o['rc'] for o in out[1:]],[E_RESP,E_RESP,E_RESP])   # more than the capacity, wrong shape, trailing bytes

    def test_sync_adds_owned_dlc_drops_other_owned_and_reuses_cache(self):
        def route(req):
            if req.path=='/account/getFilteredProducts':return jresp(page([product(10,'Gra'),product(20,'Mac',win=False)]))
            if req.path=='/user/data/games':return jresp({'owned':[10,20,30,40,50]})
            ids=[int(x) for x in req.query['ids'][0].split(',')]
            d={10:detail(10,expanded_dlcs=[{'id':30}]),20:detail(20,windows=False,installers=('mac',)),30:detail(30,'dlc'),40:detail(40,'pack'),50:detail(50,'game',windows=False)}
            return jresp([d[i] for i in ids if i in d])
        server=self.server(route)
        with tempfile.TemporaryDirectory() as d:
            os.chmod(d,0o700)
            out=self.harness('init',100,'sync','dump','catsave',d,'48628349957132247','sumA','catload',d,'1','catload',d,'48628349957132247','synccache','dump',server=server)
            self.assertEqual((out[1]['rc'],out[1]['count']),(0,3))
            by={g['product']:g for g in out[2]['games']}
            self.assertEqual(sorted(by),[10,20,30]);self.assertEqual((by[30]['flags']&(DLC|128|256),by[30]['main']),(DLC|256,10))
            self.assertTrue(by[20]['flags']&UNSUP)
            reqs=[r.path for r in server.requests];self.assertEqual(reqs[:3],['/account/getFilteredProducts','/user/data/games','/products'])
            self.assertEqual(sorted(int(x) for x in server.requests[2].query['ids'][0].split(',')),[10,20,30,40,50])
            self.assertEqual((out[3]['rc'],out[5]['rc'],out[5]['count'],out[5]['sum'],out[5]['saved']),(0,0,3,'sumA',1700000000))
            self.assertEqual(out[5]['titles'],['Gra','Mac','Detail 30'])
            self.assertEqual((out[4]['rc'],out[4]['count']),(1,0))   # another account: nothing
            # with the cache: products only for the ids it does not hold (40, 50)
            self.assertEqual((out[6]['rc'],out[6]['count']),(0,3))
            self.assertEqual(sorted(int(x) for x in server.requests[-1].query['ids'][0].split(',')),[40,50])
            self.assertEqual({g['product']:(g['flags'],g['main'],g['logo']) for g in out[7]['games']},{g['product']:(g['flags'],g['main'],g['logo']) for g in out[2]['games']})
            blob=(Path(d)/'gog-catalog.bin').read_bytes();self.assertEqual(blob[:4],b'GGCT');self.assertNotIn(b'48628349957132247',blob)
            self.assertEqual(struct.unpack('<I',blob[-4:])[0],zlib.crc32(blob[:-4]))
            (Path(d)/'gog-catalog.bin').write_bytes(blob[:-1]+bytes([blob[-1]^1]))
            out=self.harness('catload',d,'48628349957132247','catclear',d,'catclear',d);self.assertEqual((out[0]['rc'],out[0]['count']),(1,0))
            self.assertEqual([o['rc'] for o in out[1:]],[0,0]);self.assertFalse((Path(d)/'gog-catalog.bin').exists())


if __name__=='__main__':unittest.main()
