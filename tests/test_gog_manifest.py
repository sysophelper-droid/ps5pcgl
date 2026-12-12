"""GOG content-system v2 parsers (src/gog_manifest.c, GOG_DESIGN §3.1-3.3, §9) under ASan/UBSan: builds list (newest
public build, generations), zlib-or-JSON bodies, build meta v2 (depots, languages, osBitness, DLC, Galaxy depots,
offlineDepot skipped, game client secret kept out of the output), depot selection, and the depot manifest v2 model
(paths, chunk de-duplication by compressedMd5, MD5 / per-part hashes, directories, links, support files, limits).
Inputs are synthetic documents shaped like the public responses described in the design (no real secrets)."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps  # noqa: E402

SOURCES=['gog_manifest.c','gog_json.c','steam_crypto.c','steam_inflate.c','steam_wire.c','storage_targets.c', 'i18n.c', 'i18n_plural.c','memory_budget.c','contract_json.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
E=dict(ARGS=-80,INFLATE=-81,JSON=-82,FORMAT=-83,LIMIT=-84,PATH=-85,DUP=-86,CHUNK=-87,ALLOC=-88,GEN=-89,NO_BUILD=-90,VERSION=-91,LANG=-92)
MD5,PARTS,EXEC=1,2,4
BASE=1207658930
SECRET='f'*64
EMPTY_MD5='d41d8cd98f00b204e9800998ecf8427e'


def h(s):return hashlib.md5(s.encode()).hexdigest()


def build_item(bid='56452082907692588',branch=None,gen=2,link=None,**over):
    b={'build_id':bid,'product_id':str(BASE),'os':'windows','branch':branch,'version_name':'3.5.0.26g','tags':['csb_10_6_1_w_158'],'public':True,
       'date_published':'2023-04-25T06:43:46+0000','generation':gen,'link':link or 'https://gog-cdn-fastly.gog.com/content-system/v2/meta/e5/18/e518c17d90805e8e3998a35fac8b8505'}
    b.update(over);return {k:v for k,v in b.items() if v is not Ellipsis}


def depot(manifest,langs=('en-US',),product=BASE,size=1000,csize=900,**over):
    d={'manifest':manifest,'size':size,'compressedSize':csize,'productId':str(product),'languages':list(langs)};d.update(over)
    return {k:v for k,v in d.items() if v is not Ellipsis}


def meta(depots=None,**over):
    m={'version':2,'baseProductId':str(BASE),'buildId':'56452082907692588','platform':'windows','installDirectory':'The Witcher 2','clientId':'51153410217180642',
       'clientSecret':SECRET,'scriptInterpreter':True,'tags':['csb_10_6_1_w_158','galaxy'],'dependencies':['MSVC2010','MSVC2010_x64','DirectX','dotNet4'],
       'offlineDepot':{'manifest':h('offline'),'size':4702,'compressedSize':931,'productId':str(BASE),'languages':['*']},
       'depots':depots if depots is not None else [depot(h('main-en'),('en-US',),size=24455743398,csize=21451737294),depot(h('main-pl'),('pl-PL',),size=500,csize=400),
                                                    depot(h('common'),('*',),size=7,csize=6),depot(h('galaxy'),('en-US',),size=45161,csize=42475,isGogDepot=True),
                                                    depot(h('dlc-en'),('en-US',),product=1207658931,size=11,csize=10),depot(h('dlc-gog'),('*',),product=1207658931,size=3,csize=2,isGogDepot=True)],
       'products':[{'name':'The Witcher 2','productId':str(BASE),'temp_executable':'','temp_arguments':''}]}
    m.update(over);return {k:v for k,v in m.items() if v is not Ellipsis}


def chunk(data_id,size=100,csize=60,md5=None,cmd5=None):
    return {'md5':md5 or h('u'+data_id),'size':size,'compressedMd5':cmd5 or h('c'+data_id),'compressedSize':csize}


def dfile(path,chunks,md5=...,flags=None,**over):
    f={'type':'DepotFile','path':path,'chunks':chunks};
    if md5 is not Ellipsis:f['md5']=md5
    if flags is not None:f['flags']=flags
    f.update(over);return f


def manifest(items,version=2,sfc=True):
    d={'items':items}
    if sfc:d['smallFilesContainer']={'chunks':[chunk('sfc',4237085,2254588)]}
    return {'version':version,'depot':d}


def z(obj):return zlib.compress(json.dumps(obj).encode() if not isinstance(obj,bytes) else obj)


class GogManifestTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.work=Path(cls.tmp.name);source,archive=network_deps.build(host=True)
        cls.exe=cls.work/'gog_manifest_asan';cls.n=0
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
                        '-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(ROOT/'tests/gog_manifest_harness.c'),*[str(ROOT/'src'/f) for f in SOURCES],str(archive),'-o',str(cls.exe)],check=True)

    @classmethod
    def tearDownClass(cls):cls.tmp.cleanup()

    def file(self,data):
        type(self).n+=1;p=self.work/('m%05d.bin'%self.n)
        p.write_bytes(data if isinstance(data,bytes) else json.dumps(data).encode());return str(p)

    def harness(self,*ops):
        r=subprocess.run([str(self.exe),*map(str,ops)],capture_output=True,text=True,env=ENV,timeout=600)
        self.assertEqual(r.returncode,0,r.stdout[-3000:]+r.stderr[-6000:]);self.assertEqual(r.stderr,'')
        lines=[json.loads(x) for x in r.stdout.splitlines()];self.assertEqual(lines[-1],{'memory_current':0})
        for line in lines[:-1]:
            if 'mem' in line:self.assertEqual(line['mem'],0,line)
        self.assertNotIn(SECRET,r.stdout)   # the game client secret never leaves the model
        return lines[:-1]

    def one(self,*ops):return self.harness(*ops)[0]

    # ---- zlib / JSON bodies ----
    def test_inflate_zlib_and_plain_json(self):
        doc=json.dumps({'a':'x'*300000}).encode();out=self.work/'out.json'
        o=self.one('inflate',self.file(zlib.compress(doc)),len(doc),out);self.assertEqual((o['rc'],o['size'],o['nul']),(0,len(doc),1));self.assertEqual(out.read_bytes(),doc)
        o=self.one('inflate',self.file(b'  '+doc),len(doc)+2,out);self.assertEqual(o['rc'],0);self.assertEqual(out.read_bytes(),b'  '+doc)
        cases=[(zlib.compress(doc),len(doc)-1,E['LIMIT']),(b'  '+doc,len(doc),E['LIMIT']),(zlib.compress(doc)[:-10],len(doc),E['INFLATE']),
               (zlib.compress(doc)+b'x',len(doc),E['INFLATE']),(zlib.compress(doc)[:-1]+bytes([zlib.compress(doc)[-1]^1]),len(doc),E['INFLATE']),
               (b'\x78\x9c\x00\x00',100,E['INFLATE']),(b'[1]',100,E['INFLATE']),(b'\x1f\x8b',100,E['INFLATE']),(b'',100,E['ARGS'])]
        for body,limit,rc in cases:
            o=self.one('inflate',self.file(body),limit,out);self.assertEqual((o['rc'],o['null']),(rc,1),(body[:8],limit))
        bomb=zlib.compress(b'{"a":"'+b'0'*(80*1024*1024)+b'"}',9)   # 80 MiB in ~80 KB
        o=self.one('inflate',self.file(bomb),64*1024*1024,out);self.assertEqual(o['rc'],E['LIMIT'])

    def test_galaxy_path(self):
        out=self.harness('galaxy','e518c17d90805e8e3998a35fac8b8505','galaxy','E518c17d90805e8e3998a35fac8b8505','galaxy','e518','galaxy','g'*32)
        self.assertEqual(out[0]['path'],'e5/18/e518c17d90805e8e3998a35fac8b8505');self.assertEqual([o['rc'] for o in out[1:]],[-1,-1,-1])

    # ---- builds ----
    def test_builds_choose_newest_public_build(self):
        doc={'total_count':4,'count':4,'has_private_branches':True,'items':[build_item('99',branch='beta'),build_item(),build_item('11'),
             {'generation':1,'legacy_build_id':37794096,'link':'https://cdn.gog.com/content-system/v1/manifests/1207658930/windows/37794096/repository.json','branch':None}]}
        o=self.one('builds',self.file(doc))
        self.assertEqual((o['rc'],o['total'],o['generation'],o['build'],o['version']),(0,4,2,'56452082907692588','3.5.0.26g'))
        self.assertEqual(o['link'],'https://gog-cdn-fastly.gog.com/content-system/v2/meta/e5/18/e518c17d90805e8e3998a35fac8b8505')
        v1={'items':[{'generation':1,'legacy_build_id':37794096,'link':'https://cdn.gog.com/content-system/v1/manifests/1/windows/37794096/repository.json'}]}
        o=self.one('builds',self.file(v1));self.assertEqual((o['rc'],o['generation'],o['legacy'],o['build']),(0,1,37794096,''))
        o=self.one('builds',self.file({'items':[build_item(gen=3)]}));self.assertEqual((o['rc'],o['generation']),(E['GEN'],3))
        for doc,rc in [({'total_count':0,'count':0,'items':[]},E['NO_BUILD']),({'items':[build_item(branch='beta')]},E['NO_BUILD']),({'items':{}},E['JSON']),(b'{"items":[]}x',E['JSON']),
                       ({'items':[build_item(link='http://gog-cdn-fastly.gog.com/x')]},E['FORMAT']),({'items':[build_item(link='https://evil.example/x')]},E['FORMAT']),
                       ({'items':[build_item(link='https://gog.com.evil.example/x')]},E['FORMAT']),({'items':[build_item(link='https://cdn.gog.com/a b')]},E['FORMAT']),
                       ({'items':[build_item(bid='0123')]},E['FORMAT']),({'items':[build_item(bid='1'*21)]},E['FORMAT']),({'items':[build_item(gen='2')]},E['FORMAT']),
                       ({'items':[build_item(bid=...)]},E['FORMAT']),(b'{"items":[]}'+b' '*(256*1024),E['LIMIT'])]:
            o=self.one('builds',self.file(doc));self.assertEqual((o['rc'],o['build'],o['link']),(rc,'',''),doc if isinstance(doc,dict) else doc[:20])

    # ---- meta ----
    def test_meta_zlib_and_plain_json(self):
        for body in (z(meta()),json.dumps(meta()).encode()):
            o=self.one('meta',self.file(body))
            self.assertEqual((o['rc'],o['base'],o['build'],o['dir'],o['client_id'],o['has_secret'],o['script']),(0,BASE,'56452082907692588','The Witcher 2','51153410217180642',1,1))
            self.assertEqual(o['deps'],['MSVC2010','MSVC2010_x64','DirectX','dotNet4'])
            self.assertEqual([d['manifest'] for d in o['depots']],[h(x) for x in ('main-en','main-pl','common','galaxy','dlc-en','dlc-gog')])   # offlineDepot not listed
            self.assertEqual((o['depots'][0]['size'],o['depots'][0]['csize'],o['depots'][3]['gog'],o['depots'][4]['product']),(24455743398,21451737294,1,1207658931))
        o=self.one('meta',self.file(meta(installDirectory='bad:dir',clientSecret=...,scriptInterpreter=...)))
        self.assertEqual((o['rc'],o['dir'],o['has_secret'],o['script']),(0,'',0,0))
        o=self.one('meta',self.file(meta(depots=[depot(h('x').upper())])));self.assertEqual(o['depots'][0]['manifest'],h('x'))

    def test_meta_rejects_malformed(self):
        cases=[(meta(version=1),E['VERSION']),(meta(version=...),E['VERSION']),(meta(depots=[]),E['FORMAT']),(meta(depots=...),E['JSON']),(meta(baseProductId='0'),E['FORMAT']),
               (meta(baseProductId=...),E['FORMAT']),(meta(buildId='x'),E['FORMAT']),(meta(clientId='a/b'),E['FORMAT']),(meta(clientSecret='s'*129),E['FORMAT']),
               (meta(dependencies=['ok','bad dep']),E['FORMAT']),(meta(dependencies=['d%d'%i for i in range(33)]),E['LIMIT']),
               (meta(depots=[depot(h('x'))]*257),E['LIMIT']),(meta(depots=[depot('abc')]),E['FORMAT']),(meta(depots=[depot(h('x'),size=-1)]),E['FORMAT']),
               (meta(depots=[depot(h('x'),size=1.5)]),E['FORMAT']),(meta(depots=[depot(h('x'),langs=('en US',))]),E['FORMAT']),
               (meta(depots=[depot(h('x'),langs=['l%d'%i for i in range(17)])]),E['LIMIT']),(meta(depots=[depot(h('x'),osBitness=['16'])]),E['FORMAT']),
               (meta(depots=[depot(h('x'),languages=...)]),E['FORMAT']),(meta(depots=[depot(h('x'),isGogDepot='yes')]),E['FORMAT']),
               (json.dumps(meta()).encode()+b'}',E['JSON']),(b'{"version":2,"depots":[\x00]}',E['JSON']),(z(meta())[:-4],E['INFLATE']),
               (z(json.dumps(meta(pad='x'*(1024*1024))).encode()),E['LIMIT']),(b'{'+b' '*(1024*1024+1),E['LIMIT'])]
        for body,rc in cases:
            o=self.one('meta',self.file(body if isinstance(body,bytes) else json.dumps(body).encode()));self.assertEqual(o['rc'],rc,str(body)[:200])

    def test_select_language_bitness_dlc_and_galaxy_depots(self):
        m=self.file(z(meta()))
        o=self.one('select',m,'pl-PL','-');self.assertEqual((o['rc'],o['chosen'],o['selected']),(3,'pl-PL',[1,2,3]))
        self.assertEqual((o['size'],o['csize']),(500+7+45161,400+6+42475))
        o=self.one('select',m,'PL-pl','-');self.assertEqual((o['chosen'],o['selected']),('pl-PL',[1,2,3]))
        o=self.one('select',m,'de-DE','-');self.assertEqual((o['rc'],o['chosen'],o['selected']),(3,'en-US',[0,2,3]))
        o=self.one('select',m,'-','1207658931');self.assertEqual((o['rc'],o['chosen'],o['selected']),(5,'en-US',[0,2,3,4,5]))
        o=self.one('select',m,'-','999,1207658931,5');self.assertEqual(o['selected'],[0,2,3,4,5])
        # no English: the first language of the build
        m2=self.file(meta(depots=[depot(h('fr'),('fr-FR',)),depot(h('de'),('de-DE',))]))
        o=self.one('select',m2,'pl-PL','-');self.assertEqual((o['rc'],o['chosen'],o['selected']),(1,'fr-FR',[0]))
        # PS5 trial 2026-10-29: English spelled "en" (Grim Fandango Remastered) or "English" (older builds) is still English,
        # not the first language of the build (Spanish was installed); the build's own spelling is kept
        m6=self.file(meta(depots=[depot(h('es'),('es-ES',)),depot(h('en'),('en',)),depot(h('x'),('*',))]))
        o=self.one('select',m6,'pl-PL','-');self.assertEqual((o['rc'],o['chosen'],o['selected']),(2,'en',[1,2]))
        m7=self.file(meta(depots=[depot(h('es'),('Spanish',)),depot(h('en'),('English',)),depot(h('pl'),('Polish',))]))
        o=self.one('select',m7,'pl-PL','-');self.assertEqual((o['chosen'],o['selected']),('Polish',[2]))
        o=self.one('select',m7,'de-DE','-');self.assertEqual((o['chosen'],o['selected']),('English',[1]))
        m8=self.file(meta(depots=[depot(h('br'),('pt-BR',)),depot(h('en'),('en-US',))]))
        o=self.one('select',m8,'pt-PT','-');self.assertEqual(o['chosen'],'en-US')   # another region of the language is not it
        o=self.one('select',m8,'pt','-');self.assertEqual(o['chosen'],'pt-BR')
        m9=self.file(meta(depots=[depot(h('pl'),('pl',)),depot(h('en'),('en-US',)),depot(h('pl2'),('pl-PL',))]))
        o=self.one('select',m9,'pl-PL','-');self.assertEqual((o['chosen'],o['selected']),('pl-PL',[0,2]))   # exact spelling first, both Polish depots
        # GRIP (PS5 trial 2026-10-29): Galaxy depots per language - only '*' and the chosen language, never all of them
        m10=self.file(meta(depots=[depot(h('main'),('pl-PL','es-ES','en-US')),depot(h('gpl'),('pl-PL',),isGogDepot=True),depot(h('gen'),('en-US',),isGogDepot=True),
                                   depot(h('ges'),('es-ES',),isGogDepot=True),depot(h('gall'),('*',),isGogDepot=True),depot(h('gnone'),(),isGogDepot=True)]))
        o=self.one('select',m10,'en-US','-');self.assertEqual((o['chosen'],o['selected']),('en-US',[0,2,4,5]))
        o=self.one('select',m10,'pl-PL','-');self.assertEqual((o['chosen'],o['selected']),('pl-PL',[0,1,4,5]))
        o=self.one('select',m10,'de-DE','-');self.assertEqual((o['chosen'],o['selected']),('en-US',[0,2,4,5]))   # no German: English everywhere
        m11=self.file(meta(depots=[depot(h('main'),('pl-PL','fr-FR')),depot(h('gfr'),('fr-FR',),isGogDepot=True),depot(h('gde'),('de-DE',),isGogDepot=True)]))
        o=self.one('select',m11,'pl-PL','-');self.assertEqual((o['chosen'],o['selected']),('pl-PL',[0,1]))   # no Polish/English Galaxy depot: the first
        # 64-bit preferred when the base game has it; depots without osBitness always pass; 32-bit only builds still install
        m3=self.file(meta(depots=[depot(h('a32'),osBitness=['32']),depot(h('a64'),osBitness=['64']),depot(h('both'),osBitness=['32','64']),depot(h('any'),('*',))]))
        o=self.one('select',m3,'-','-');self.assertEqual(o['selected'],[1,2,3])
        m4=self.file(meta(depots=[depot(h('a32'),osBitness=['32']),depot(h('any'),('*',))]))
        o=self.one('select',m4,'-','-');self.assertEqual(o['selected'],[0,1])
        # only DLC / Galaxy depots match: nothing to install
        m5=self.file(meta(depots=[depot(h('g'),isGogDepot=True),depot(h('d'),product=5)]))
        o=self.one('select',m5,'-','5');self.assertEqual((o['rc'],o['selected'],o['size']),(E['LANG'],[],0))

    # ---- depot manifest ----
    def test_depot_manifest_model(self):
        shared=chunk('shared',1000,700)
        items=[dfile('CookedPC\\abetterui.dzip',[chunk('a1',8388608,8346302),chunk('a2',5,4)],md5=h('fileA'),flags=['executable'],sha256='0'*64,sfcRef={'offset':1322,'size':552}),
               dfile('bin\\one.exe',[chunk('b1',10,8)]),
               dfile('\\lead\\copy1.dat',[shared]),dfile('lead/copy2.dat',[shared,chunk('c2',3,3)]),
               dfile('empty.txt',[]),dfile('support\\x.ini',[chunk('s',1,1)],flags=['support']),
               {'type':'DepotDirectory','path':'saves'},{'type':'DepotDirectory','path':'Logs\\Old'},
               {'type':'DepotLink','path':'link','target':'bin'},{'type':'FutureThing','path':'x'}]
        for body in (z(manifest(items)),json.dumps(manifest(items)).encode()):
            o=self.one('depot',self.file(body),'full')
            self.assertEqual((o['rc'],o['files'],o['chunks'],o['parts'],o['dirs'],o['support'],o['links'],o['other']),(0,5,5,6,2,1,1,1))
            self.assertEqual(o['install'],8388608+5+10+1000+1003+0);self.assertEqual(o['download'],8346302+4+8+700+3)
            files={f['name']:f for f in o['file_list']};self.assertEqual(list(files),sorted(files))
            self.assertEqual(sorted(files),['CookedPC/abetterui.dzip','bin/one.exe','empty.txt','lead/copy1.dat','lead/copy2.dat'])
            a=files['CookedPC/abetterui.dzip'];self.assertEqual((a['size'],a['md5'],a['kind'],a['flags']),(8388613,h('fileA'),MD5,EXEC))
            chunks=o['chunk_list'];self.assertEqual([c['cmd5'] for c in chunks],sorted(c['cmd5'] for c in chunks))
            idx={c['cmd5']:i for i,c in enumerate(chunks)}
            self.assertEqual(a['parts'],[[idx[h('ca1')],8388608,0],[idx[h('ca2')],5,8388608]])
            self.assertEqual(chunks[idx[h('ca1')]],{'cmd5':h('ca1'),'md5':h('ua1'),'size':8388608,'csize':8346302})
            b=files['bin/one.exe'];self.assertEqual((b['md5'],b['kind'],b['flags']),(h('ub1'),MD5,0))   # single chunk: file MD5 = chunk MD5
            c1,c2=files['lead/copy1.dat'],files['lead/copy2.dat'];self.assertEqual(c1['parts'][0][0],c2['parts'][0][0])   # shared chunk fetched once
            self.assertEqual((c2['kind'],c2['md5']),(PARTS,'0'*32))
            self.assertEqual((files['empty.txt']['size'],files['empty.txt']['md5'],files['empty.txt']['kind']),(0,EMPTY_MD5,MD5))
            self.assertEqual(o['dir_list'],['Logs/Old','saves'])
        # The Ultimate Doom (PS5 trial G6 2026-10-29): support files under app\ (DOSBox .conf) go to the game folder, the
        # install script's supportData {supportDir}/app -> {app}; a game file with the same name wins; save\ stays out;
        # cloud_saves is created (supportData without a source)
        sup=[dfile('DOOM.EXE',[chunk('d1',10,9)],flags=['executable']),dfile('app\\dosbox_doom.conf',[chunk('c1',4,4)],flags=['support']),
             dfile('APP/dosbox_doom_single.conf',[chunk('c2',3,3)],flags=['support']),dfile('app\\DOOM.EXE',[chunk('d9',7,7)],flags=['support']),
             dfile('save\\DEFAULT.CFG',[chunk('s1',2,2)],flags=['support']),dfile('app\\',[chunk('e1',1,1)],flags=['support'])]
        o=self.one('depot',self.file(z(manifest(sup))),'full')
        files={f['name']:f for f in o['file_list']}
        self.assertEqual((o['rc'],sorted(files),o['support'],o['dir_list']),(0,['DOOM.EXE','dosbox_doom.conf','dosbox_doom_single.conf'],2,['cloud_saves']))
        self.assertEqual((files['DOOM.EXE']['size'],files['DOOM.EXE']['flags']),(10,EXEC));self.assertEqual(o['install'],10+4+3)
        out=self.harness('find',self.file(z(manifest(items))),'bin/one.exe','find',self.file(z(manifest(items))),'BIN/one.exe')
        self.assertEqual([x['found'] for x in out],['bin/one.exe',''])

    def test_depot_manifest_rejects_unsafe_or_inconsistent(self):
        ok=lambda p:dfile(p,[chunk('x')])
        cases=[([ok('..\\evil.dll')],E['PATH']),([ok('a\\..\\..\\b')],E['PATH']),([ok('C:\\Windows\\x')],E['PATH']),([ok('a\\\\b')],E['PATH']),([ok('dir\\')],E['PATH']),
               ([ok('')],E['PATH']),([ok('\\')],E['PATH']),([ok('a\u0001b')],E['PATH']),([ok('con.txt')],E['PATH']),([ok('a'*1024)],E['PATH']),
               ([{'type':'DepotDirectory','path':'..'}],E['PATH']),
               ([ok('a.txt'),ok('a.txt')],E['DUP']),([ok('a\\b.txt'),ok('a/b.txt')],E['DUP']),
               ([dfile('a',[chunk('x')]),dfile('b',[chunk('x',size=101)])],E['CHUNK']),([dfile('a',[chunk('x')]),dfile('b',[chunk('x',md5=h('other'))])],E['CHUNK']),
               ([dfile('a',[chunk('x',size=0)])],E['FORMAT']),([dfile('a',[chunk('x',csize=0)])],E['FORMAT']),([dfile('a',[chunk('x',size=24*1024*1024+1)])],E['LIMIT']),
               ([dfile('a',[chunk('x',csize=24*1024*1024+1)])],E['LIMIT']),([dfile('a',[chunk('x',md5='zz')])],E['FORMAT']),([dfile('a',[chunk('x',cmd5=h('q')[:31])])],E['FORMAT']),
               ([dfile('a',[chunk('x',size=1.5)])],E['FORMAT']),([dfile('a',[chunk('x')],md5='nothex')],E['FORMAT']),([dfile('a',[chunk('x')],flags='executable')],E['FORMAT']),
               ([dfile('a',[chunk('x')],flags=[1])],E['FORMAT']),([{'type':'DepotFile','path':'a'}],E['FORMAT']),([{'type':'DepotFile','chunks':[]}],E['FORMAT']),
               ([{'path':'a','chunks':[]}],E['FORMAT'])]
        for items,rc in cases:
            o=self.one('depot',self.file(z(manifest(items))));self.assertEqual((o['rc'],o['files'],o['chunks']),(rc,0,0),json.dumps(items)[:200])
        for body,rc in [(z(manifest([ok('a')],version=1)),E['VERSION']),(z({'version':2}),E['JSON']),(z({'version':2,'depot':{'items':{}}}),E['JSON']),
                        (z(b'{"version":2,"depot":{"items":[]}}x'),E['JSON']),(b'',E['ARGS']),(b'\x00\x01',E['INFLATE'])]:
            o=self.one('depot',self.file(body));self.assertEqual(o['rc'],rc)
        o=self.one('depot',self.file(z(manifest([]))));self.assertEqual((o['rc'],o['files'],o['install']),(0,0,0))

    def test_depot_manifest_limits(self):
        # 200 001 files -> limit; 200 000 single-chunk files with 1 000 shared chunks parse
        files=[{'type':'DepotFile','path':'f%06d'%i,'chunks':[chunk('k%d'%(i%1000))]} for i in range(200000)]
        o=self.one('depot',self.file(z(manifest(files))));self.assertEqual((o['rc'],o['files'],o['chunks'],o['parts']),(0,200000,1000,200000))
        o=self.one('depot',self.file(z(manifest(files+[{'type':'DepotFile','path':'extra','chunks':[]}]))));self.assertEqual(o['rc'],E['LIMIT'])
        big=z({'version':2,'depot':{'items':[],'pad':'x'*(64*1024*1024)}});o=self.one('depot',self.file(big));self.assertEqual(o['rc'],E['LIMIT'])


    def test_json_tree_counts_against_the_budget(self):
        # the cJSON tree lives in memory_budget (review stage 1, item 1): with ~3 MiB headroom a 1 MB manifest (tree
        # several MiB) fails with E_ALLOC instead of growing the libc heap; with the headroom back it parses
        files=[dfile('dir/f%05d.dat'%i,[chunk('a%d'%i),chunk('b%d'%i)]) for i in range(5000)]
        body=self.file(z(manifest(files)));mdoc=self.file(z(meta()))
        out=self.harness('limit',64,'hold',61,'depot',body,'meta',mdoc,'release','depot',body,'meta',mdoc)
        self.assertEqual([o['op'] for o in out],['limit','hold','depot','meta','release','depot','meta'])
        self.assertEqual((out[0]['limit'],out[1]['ok']),(64,1))
        self.assertEqual((out[2]['rc'],out[5]['rc'],out[5]['files']),(E['ALLOC'],0,5000))
        self.assertEqual((out[3]['rc'],out[6]['rc']),(0,0))   # a small meta still fits the headroom

if __name__=='__main__':unittest.main()
