"""Epic chunk files (epic_chunk.c) under ASan/UBSan: header v1-4, zlib, AES-GCM, SHA-1 and the Epic rolling
hash, file assembly from chunk windows, chunk paths and CDN URLs from the assets/v2 response.
The generator below is an independent Python port of Legendary (models/chunk.py Chunk.write,
utils/rolling_hash.py, models/manifest.py ChunkInfo.path/group_num, core.py get_cdn_urls)."""
import base64
import hashlib
import json
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps  # noqa: E402

SOURCES=['epic_chunk.c','steam_inflate.c','steam_wire.c','memory_budget.c','contract_json.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:abort_on_error=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
MAGIC=0xB1FE3AA2
MIB=1024*1024
E=dict(OK=0,ARG=-1,TRUNCATED=-2,MAGIC=-3,VERSION=-4,HEADER=-5,SIZE=-6,GUID=-7,KEY=-8,DECRYPT=-9,INFLATE=-10,SHA1=-11,
       ROLLING=-12,NOHASH=-13,MEMORY=-14,RANGE=-15,IO=-16,FILE_SHA1=-17,FILE_SIZE=-18,JSON=-19,URL=-20)
F=dict(GUID=1,SHA1=2,ROLLING=4,WINDOW=8,REQUIRE=16,SKIP_ROLLING=32)
KEY=bytes(range(32))

# ---- Legendary utils/rolling_hash.py (verbatim algorithm) ----
_POLY=0xC96C5795D7870F42
_TABLE=[]
for _i in range(256):
    _v=_i
    for _ in range(8): _v=(_v>>1)^_POLY if _v&1 else _v>>1
    _TABLE.append(_v)


def rolling(data):
    h=0
    for b in data: h=((h<<1|h>>63)^_TABLE[b])&0xffffffffffffffff
    return h


def guid_hex(g): return ''.join('%08X'%x for x in g)


def payload(n,seed):
    r=random.Random(seed);out=bytearray()
    while len(out)<n: out+=bytes(r.randrange(256) for _ in range(64)) if r.random()<0.3 else (b'epic chunk window '*4)
    return bytes(out[:n])


def chunk(data,guid=(1,2,3,4),version=3,window=None,compress=True,hash_type=3,stored_as=None,sha=None,roll=None,
          header_size=None,uncompressed_size=None,compressed_size=None,secret_guid=(0,0,0,0),tag=b'\0'*16,body=None,pad=True):
    """Legendary Chunk.write generalised to v1-v4 (v1/v2 have no uncompressed_size: window is 1 MiB)."""
    window=window or (MIB if version<3 else len(data))
    plain=data+b'\0'*(window-len(data)) if pad else data
    sha=hashlib.sha1(plain).digest() if sha is None else sha
    roll=rolling(plain) if roll is None else roll
    if body is None: body=zlib.compress(plain) if compress else plain
    if stored_as is None: stored_as=1 if compress else 0
    hs={1:41,2:62,3:66,4:98}[version] if header_size is None else header_size
    h=struct.pack('<IIII',MAGIC,version,hs,len(body) if compressed_size is None else compressed_size)
    h+=struct.pack('<IIII',*guid)+struct.pack('<Q',roll)+bytes([stored_as])
    if version>=2: h+=sha+bytes([hash_type])
    if version>=3: h+=struct.pack('<I',window if uncompressed_size is None else uncompressed_size)
    if version>=4: h+=struct.pack('<IIII',*secret_guid)+tag
    return h+body,plain


def group(guid): return (zlib.crc32(struct.pack('<IIII',*guid))&0xffffffff)%100


def chunk_path(version,grp,h,guid,secret=None):
    """Legendary ChunkInfo.path."""
    d='ChunksV5' if version>=22 else 'ChunksV4' if version>=15 else 'ChunksV3' if version>=6 else 'ChunksV2' if version>=3 else 'Chunks'
    if version>=22:
        b=lambda x: base64.urlsafe_b64encode(x).decode().strip('=')
        sp='plain' if secret is None or secret==(0,0,0,0) else b(struct.pack('<IIII',*secret))
        return f'{d}/{sp}/{grp:02d}/{b(struct.pack("<Q",h))}_{b(struct.pack("<IIII",*guid))}.chunk'
    return '{}/{:02d}/{:016X}_{}.chunk'.format(d,grp,h,guid_hex(guid))


class Harness:
    def __init__(self,work):
        source,archive=network_deps.build(host=True)
        self.work=Path(work);self.n=0;self.exe=self.work/'epic_chunk_asan'
        subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
                        '-Wall','-Wextra','-Werror','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                        str(ROOT/'tests/epic_chunk_harness.c'),*[str(ROOT/'src'/f) for f in SOURCES],str(archive),'-o',str(self.exe)],check=True)

    def call(self,*args):
        r=subprocess.run([str(self.exe),*map(str,args)],capture_output=True,text=True,env=ENV,timeout=600)
        if r.returncode: raise AssertionError('harness failed rc=%d\n%s\n%s'%(r.returncode,r.stdout[-2000:],r.stderr[-6000:]))
        return json.loads(r.stdout.splitlines()[-1])

    def file(self,data,suffix='.bin'):
        self.n+=1;p=self.work/('f%05d%s'%(self.n,suffix));p.write_bytes(data);return p

    def decode(self,data,flags=0,guid=None,sha=None,roll=None,window=None,key=None,capacity=None):
        args=['decode',self.file(data),flags,guid_hex(guid) if guid else '-',sha.hex() if sha else '-','%x'%roll if roll is not None else '-',
              window if window is not None else '-',key.hex() if key else '-']
        if capacity is not None: args.append(capacity)
        return self.call(*args)

    def gcm(self,key,nonce,plain):
        out=self.work/('g%05d.bin'%self.n);self.call('gcm',key.hex(),nonce.hex(),self.file(plain),out);c=out.read_bytes();return c[:-16],c[-16:]


def encrypted_chunk(h,data,key=KEY,compress=True,guid=(9,8,7,6),secret=(0xAABBCCDD,1,2,3),window=None):
    window=window or len(data);plain=data+b'\0'*(window-len(data));sha=hashlib.sha1(plain).digest()
    inner=zlib.compress(plain) if compress else plain
    ct,tag=h.gcm(key,sha[:12],inner)
    raw,_=chunk(plain,guid=guid,version=4,window=window,body=ct,stored_as=(1 if compress else 0)|2,secret_guid=secret,tag=tag)
    return raw,plain


class EpicChunkTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.h=Harness(cls.tmp.name)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def ok(self,r,plain):
        self.assertEqual(r['rc'],0,r);self.assertEqual(r['size'],len(plain));self.assertEqual(r['out_sha1'],hashlib.sha1(plain).hexdigest())
        self.assertEqual(r['memory_current'],0)

    def fails(self,r,code):
        self.assertEqual(r['rc'],E[code],r);self.assertEqual(r['size'],0);self.assertEqual(r['wiped'],1);self.assertEqual(r['memory_current'],0)

    # ---- rolling hash ----
    def test_rolling_hash_matches_legendary(self):
        for n in (0,1,7,63,64,1000,65537):
            data=payload(n,'r%d'%n);r=self.h.call('roll',self.h.file(data))
            self.assertEqual(int(r['rolling'],16),rolling(data),n);self.assertEqual(r['split'],r['rolling'])
        self.assertEqual(_TABLE[128],_POLY)  # reflected table: entry 0x80 is the polynomial itself
        self.assertEqual(self.h.call('roll',self.h.file(b'\0'*MIB))['rolling'],'%016x'%0)

    # ---- headers ----
    def test_header_versions(self):
        data=payload(5000,'hdr')
        for v in (1,2,3,4):
            raw,plain=chunk(data,guid=(0x11111111,0x22222222,0x33333333,0x44444444),version=v,secret_guid=(5,6,7,8))
            r=self.h.call('header',self.h.file(raw))
            self.assertEqual(r['rc'],0,(v,r));self.assertEqual(r['version'],v);self.assertEqual(r['header_size'],{1:41,2:62,3:66,4:98}[v])
            self.assertEqual(r['guid'],'11111111222222223333333344444444');self.assertEqual(int(r['rolling'],16),rolling(plain))
            self.assertEqual(r['uncompressed_size'],MIB if v<3 else len(plain));self.assertEqual(r['stored_as'],1)
            self.assertEqual(r['hash_type'],1 if v==1 else 3)
            self.assertEqual(r['sha1'],'00'*20 if v==1 else hashlib.sha1(plain).hexdigest())
            self.assertEqual(r['secret_guid'],guid_hex((5,6,7,8)) if v==4 else '0'*32)

    def test_header_rejections(self):
        raw,_=chunk(payload(300,'rej'),window=4096)
        cases=[(b'\0'+raw[1:],'MAGIC'),(raw[:4]+struct.pack('<I',0)+raw[8:],'VERSION'),(raw[:4]+struct.pack('<I',5)+raw[8:],'VERSION'),
               (raw[:8]+struct.pack('<I',67)+raw[12:],'HEADER'),(raw[:8]+struct.pack('<I',62)+raw[12:],'HEADER'),
               (raw[:40]+b'\x04'+raw[41:],'HEADER'),(raw[:61]+b'\x04'+raw[62:],'HEADER'),
               (raw[:62]+struct.pack('<I',0)+raw[66:],'SIZE'),(raw[:62]+struct.pack('<I',8*MIB+1)+raw[66:],'SIZE')]
        for data,code in cases:
            self.assertEqual(self.h.call('header',self.h.file(data))['rc'],E[code],code)
            self.fails(self.h.decode(data,F['REQUIRE']),code)

    # ---- decoding ----
    def test_decode_compressed_and_stored(self):
        data=payload(200000,'dc')
        for v in (2,3,4):
            for compress in (True,False):
                raw,plain=chunk(data,version=v,compress=compress)
                self.ok(self.h.decode(raw,F['GUID']|F['REQUIRE'],guid=(1,2,3,4)),plain)
        raw,plain=chunk(data,version=3,window=MIB)  # padded 1 MiB window, as Legendary writes
        self.ok(self.h.decode(raw,F['SHA1']|F['ROLLING']|F['WINDOW'],sha=hashlib.sha1(plain).digest(),roll=rolling(plain),window=MIB),plain)

    def test_decode_v1_rolling_only(self):
        raw,plain=chunk(payload(70000,'v1'),version=1)
        r=self.h.decode(raw,F['REQUIRE']);self.ok(r,plain);self.assertEqual(r['hash_type'],1)
        bad,_=chunk(payload(70000,'v1'),version=1,roll=rolling(plain)^1)
        self.fails(self.h.decode(bad,F['REQUIRE']),'ROLLING')

    def test_encrypted_v4(self):
        data=payload(150000,'enc')
        for compress in (True,False):
            raw,plain=encrypted_chunk(self.h,data,compress=compress)
            r=self.h.decode(raw,F['GUID']|F['REQUIRE'],guid=(9,8,7,6),key=KEY);self.ok(r,plain);self.assertEqual(r['stored_as'],3 if compress else 2)
            self.assertEqual(r['secret_guid'],guid_hex((0xAABBCCDD,1,2,3)))
            self.fails(self.h.decode(raw,F['REQUIRE']),'KEY')
            self.fails(self.h.decode(raw,F['REQUIRE'],key=bytes(32)),'DECRYPT')
            self.fails(self.h.decode(raw,F['REQUIRE'],key=KEY[:7]),'KEY')
            t=bytearray(raw);t[90]^=1;self.fails(self.h.decode(bytes(t),F['REQUIRE'],key=KEY),'DECRYPT')       # tag
            t=bytearray(raw);t[200]^=0x40;self.fails(self.h.decode(bytes(t),F['REQUIRE'],key=KEY),'DECRYPT')   # ciphertext
        raw,plain=encrypted_chunk(self.h,data,key=KEY[:16]);self.ok(self.h.decode(raw,F['REQUIRE'],key=KEY[:16]),plain)  # AES-128
        v3,_=chunk(data,stored_as=3);self.fails(self.h.decode(v3,F['REQUIRE'],key=KEY),'KEY')  # no tag before v4

    def test_corrupt_hashes(self):
        data=payload(100000,'corrupt')
        raw,plain=chunk(data,compress=False);t=bytearray(raw);t[66+5000]^=1
        self.fails(self.h.decode(bytes(t),F['REQUIRE']),'SHA1')
        raw,plain=chunk(data,compress=False,hash_type=1);t=bytearray(raw);t[66+5000]^=1
        self.fails(self.h.decode(bytes(t),F['REQUIRE']),'ROLLING')
        raw,plain=chunk(data);t=bytearray(raw);t[len(raw)//2]^=0x10
        self.assertIn(self.h.decode(bytes(t),F['REQUIRE'])['rc'],(E['INFLATE'],E['SHA1']))
        t=bytearray(raw);t[-1]^=1;self.fails(self.h.decode(bytes(t),F['REQUIRE']),'INFLATE')  # Adler-32
        self.fails(self.h.decode(raw,F['SHA1'],sha=b'\1'*20),'SHA1')                         # manifest SHA-1 differs
        self.fails(self.h.decode(raw,F['ROLLING'],roll=rolling(plain)^2),'ROLLING')          # manifest rolling differs
        lying,_=chunk(data,roll=rolling(plain)^4)                                            # header rolling wrong, SHA-1 right
        self.fails(self.h.decode(lying,F['REQUIRE']),'ROLLING')
        self.ok(self.h.decode(lying,F['REQUIRE']|F['SKIP_ROLLING']),plain)
        none,_=chunk(data,hash_type=0)
        self.fails(self.h.decode(none,F['REQUIRE']),'NOHASH');self.ok(self.h.decode(none,0),plain)
        self.ok(self.h.decode(none,F['ROLLING'],roll=rolling(plain)),plain)

    def test_truncated_and_trailing(self):
        raw,plain=chunk(payload(3000,'trunc'),window=4096)
        for n in sorted(set(range(0,70))|set(range(70,len(raw),max(1,len(raw)//40)))|{len(raw)-1}):  # each header field + payload samples
            self.fails(self.h.decode(raw[:n],F['REQUIRE']),'TRUNCATED')
        for v in (1,2,3,4):
            raw4,_=chunk(payload(100,'t%d'%v),version=v,secret_guid=(1,1,1,1))
            for n in (0,3,4,11,12,40,41,61,62,65,66,97)[:{1:6,2:8,3:10,4:12}[v]]:
                self.assertEqual(self.h.call('header',self.h.file(raw4[:n]))['rc'],E['TRUNCATED'],(v,n))
        self.fails(self.h.decode(raw+b'\0',F['REQUIRE']),'SIZE')
        self.ok(self.h.decode(raw,F['REQUIRE']),plain)

    def test_wrong_guid(self):
        raw,plain=chunk(payload(4000,'guid'),guid=(0xDEADBEEF,0,0,1))
        self.fails(self.h.decode(raw,F['GUID'],guid=(0xDEADBEEF,0,0,2)),'GUID')
        self.ok(self.h.decode(raw,F['GUID'],guid=(0xDEADBEEF,0,0,1)),plain)

    def test_oversize(self):
        data=payload(4096,'big')
        raw,_=chunk(data,uncompressed_size=8*MIB+1);self.fails(self.h.decode(raw,F['REQUIRE']),'SIZE')
        raw,_=chunk(data,compressed_size=len(zlib.compress(data))+100000);self.fails(self.h.decode(raw,F['REQUIRE']),'SIZE')
        raw,plain=chunk(data);self.fails(self.h.decode(raw,F['REQUIRE'],capacity=4095),'SIZE')
        self.fails(self.h.decode(raw,F['WINDOW'],window=MIB),'SIZE')
        self.ok(self.h.decode(raw,F['REQUIRE'],capacity=4096),plain)
        # stream inflates to more than the declared window
        bigger,_=chunk(data,body=zlib.compress(data+b'x'*100),uncompressed_size=4096);self.fails(self.h.decode(bigger,F['REQUIRE']),'INFLATE')
        shorter,_=chunk(data,body=zlib.compress(data[:4000]),uncompressed_size=4096);self.fails(self.h.decode(shorter,F['REQUIRE']),'INFLATE')
        stored,_=chunk(data,compress=False,compressed_size=4000);self.fails(self.h.decode(stored,F['REQUIRE']),'SIZE')
        # a full 8 MiB window is accepted
        raw,plain=chunk(payload(8*MIB,'max'));self.ok(self.h.decode(raw,F['REQUIRE']),plain)

    def test_header_fuzz(self):
        rnd=random.Random(7);raw,plain=chunk(payload(20000,'fuzz'),window=32768)
        for i in range(120):
            t=bytearray(raw)
            for _ in range(rnd.randint(1,4)): t[rnd.randrange(66)]=rnd.randrange(256)
            r=self.h.decode(bytes(t[:rnd.choice([len(t),rnd.randrange(len(t)+1)])]),F['REQUIRE'])
            self.assertEqual(r['memory_current'],0)
            if r['rc']==0: self.assertEqual(r['out_sha1'],hashlib.sha1(plain).hexdigest())
            else: self.assertEqual(r['size'],0);self.assertEqual(r['wiped'],1)

    # ---- builder ----
    def test_build_matches_legendary_layout(self):
        data=payload(50000,'build');g=(0x01020304,0x05060708,0x090A0B0C,0x0D0E0F10)
        out=self.h.work/'built3.chunk';r=self.h.call('build',guid_hex(g),self.h.file(data),65536,3,'-','-',out)
        self.assertEqual(r['rc'],0);self.assertEqual(r['memory_current'],0)
        expect,plain=chunk(data,guid=g,version=3,window=65536,compress=False)
        self.assertEqual(out.read_bytes(),expect)
        out4=self.h.work/'built4.chunk';sg=(0xCAFEBABE,1,2,3)
        self.assertEqual(self.h.call('build',guid_hex(g),self.h.file(data),65536,4,guid_hex(sg),KEY.hex(),out4)['rc'],0)
        b=out4.read_bytes();self.assertEqual(struct.unpack('<IIII',b[:16]),(MAGIC,4,98,65536));self.assertEqual(b[40],2);self.assertEqual(b[61],3)
        self.assertEqual(b[41:61],hashlib.sha1(plain).digest());self.assertEqual(struct.unpack('<Q',b[32:40])[0],rolling(plain))
        ct,tag=self.h.gcm(KEY,hashlib.sha1(plain).digest()[:12],plain);self.assertEqual(b[98:],ct);self.assertEqual(b[82:98],tag)
        self.ok(self.h.decode(b,F['GUID']|F['REQUIRE'],guid=g,key=KEY),plain)
        self.assertEqual(self.h.call('build',guid_hex(g),self.h.file(data),1000,3,'-','-',out)['rc'],E['ARG'])   # data > window
        self.assertEqual(self.h.call('build',guid_hex(g),self.h.file(data),65536,3,'-',KEY.hex(),out)['rc'],E['KEY'])  # key needs v4

    # ---- assembly ----
    def spec(self,chunks,parts,**kw):
        s={'chunks':chunks,'parts':[[guid_hex(g),o,n] for g,o,n in parts],**kw}
        return self.h.file(json.dumps(s).encode(),'.json')

    def test_assemble(self):
        gs=[(1,0,0,i) for i in range(3)];plains={};chunks=[]
        for i,g in enumerate(gs):
            raw,plain=chunk(payload(60000+i,'a%d'%i),guid=g,window=65536);plains[g]=plain
            chunks.append({'guid':guid_hex(g),'file':str(self.h.file(raw))})
        parts=[(gs[0],0,30000),(gs[0],30000,35536),(gs[1],100,5000),(gs[2],0,65536),(gs[2],10,10),(gs[1],65000,536)]
        content=b''.join(plains[g][o:o+n] for g,o,n in parts);out=self.h.work/'assembled.bin'
        r=self.h.call('assemble',self.spec(chunks,parts,file_size=len(content),sha1=hashlib.sha1(content).hexdigest()),out)
        self.assertEqual(r['rc'],0,r);self.assertEqual(out.read_bytes(),content);self.assertEqual(r['written'],len(content))
        self.assertEqual((r['fetched'],r['decoded'],r['reused']),(4,4,2));self.assertEqual(r['failed_part'],-1);self.assertEqual(r['memory_current'],0)
        def run(**kw):
            c=kw.pop('chunks',chunks);p=kw.pop('parts',parts);base=dict(file_size=len(content),sha1=hashlib.sha1(content).hexdigest());base.update(kw)
            return self.h.call('assemble',self.spec(c,p,**base),self.h.work/'x.bin')
        r=run(sha1='00'*20);self.assertEqual(r['rc'],E['FILE_SHA1']);self.assertEqual(r['memory_current'],0)
        r=run(file_size=len(content)+1);self.assertEqual(r['rc'],E['FILE_SIZE'])
        r=run(file_size=len(content)-1);self.assertEqual(r['rc'],E['FILE_SIZE']);self.assertEqual(r['failed_part'],5)
        r=run(parts=parts[:2]+[(gs[1],65000,537)]);self.assertEqual(r['rc'],E['RANGE']);self.assertEqual(r['failed_part'],2)
        r=run(parts=[(gs[0],0,0)]);self.assertEqual(r['rc'],E['RANGE'])
        r=run(fail_fetch=guid_hex(gs[2]));self.assertEqual(r['rc'],E['IO']);self.assertEqual(r['failed_part'],3)
        r=run(fail_write_at=1);self.assertEqual(r['rc'],E['IO']);self.assertEqual(r['failed_part'],1)
        # fetch hands over a different chunk, drops the GUID flag and rewrites the expected GUID: still rejected
        swapped=[dict(chunks[0]),chunks[1],chunks[2]];swapped[0]['file']=chunks[1]['file'];swapped[0]['flags']=0;swapped[0]['lie_guid']=guid_hex(gs[1])
        r=run(chunks=swapped);self.assertEqual(r['rc'],E['GUID']);self.assertEqual(r['failed_part'],0);self.assertEqual(r['memory_current'],0)
        bad=bytearray(Path(chunks[1]['file']).read_bytes());bad[-1]^=1;corrupt=[chunks[0],{'guid':chunks[1]['guid'],'file':str(self.h.file(bytes(bad)))},chunks[2]]
        r=run(chunks=corrupt);self.assertEqual(r['rc'],E['INFLATE']);self.assertEqual(r['failed_part'],2)
        man=[chunks[0],dict(chunks[1],sha1='11'*20,flags=F['GUID']|F['REQUIRE']|F['SHA1']),chunks[2]];r=run(chunks=man);self.assertEqual(r['rc'],E['SHA1'])
        r=run(max_window=32768);self.assertEqual(r['rc'],E['SIZE']);self.assertEqual(r['failed_part'],0)
        r=run(max_window=8*MIB+1);self.assertEqual(r['rc'],E['ARG'])
        r=run(parts=[],file_size=0,sha1=hashlib.sha1(b'').hexdigest());self.assertEqual(r['rc'],0);self.assertEqual(r['written'],0)
        # fetch clears VERIFY_REQUIRE_HASH for a chunk without any hash: still rejected (regression)
        nh,nplain=chunk(payload(4000,'nh'),guid=(5,5,5,5),hash_type=0,window=4096)
        r=self.h.call('assemble',self.spec([{'guid':guid_hex((5,5,5,5)),'file':str(self.h.file(nh)),'flags':0}],[((5,5,5,5),0,4096)],file_size=4096),self.h.work/'nh.bin')
        self.assertEqual(r['rc'],E['NOHASH'],r);self.assertEqual(r['failed_part'],0);self.assertEqual(r['written'],0);self.assertEqual(r['memory_current'],0)

    def test_decode_overlap_rejected(self):
        raw,_=chunk(payload(3000,'ov'),window=4096,compress=False)
        r=self.h.call('overlap',self.h.file(raw));self.assertEqual(r['rc'],[E['ARG']]*3);self.assertEqual(r['intact'],1);self.assertEqual(r['memory_current'],0)

    def test_assemble_encrypted(self):
        raw,plain=encrypted_chunk(self.h,payload(40000,'ae'),guid=(7,7,7,7))
        chunks=[{'guid':guid_hex((7,7,7,7)),'file':str(self.h.file(raw)),'key':KEY.hex()}];parts=[((7,7,7,7),5,30000)]
        out=self.h.work/'enc.bin';r=self.h.call('assemble',self.spec(chunks,parts,file_size=30000,sha1=hashlib.sha1(plain[5:30005]).hexdigest(),max_window=40000),out)
        self.assertEqual(r['rc'],0,r);self.assertEqual(out.read_bytes(),plain[5:30005]);self.assertEqual(r['memory_current'],0)

    # ---- names and paths ----
    def test_group_and_paths(self):
        rnd=random.Random(3)
        for _ in range(40):
            g=tuple(rnd.getrandbits(32) for _ in range(4));h=rnd.getrandbits(64);sg=tuple(rnd.getrandbits(32) for _ in range(4))
            r=self.h.call('group',guid_hex(g));self.assertEqual(r['group'],group(g));self.assertEqual(r['hex'],guid_hex(g))
            for v in (2,3,6,15,21,22,24):
                for secret in (None,sg,(0,0,0,0)):
                    p=self.h.call('path',v,group(g),'%x'%h,guid_hex(g),guid_hex(secret) if secret else '-')
                    exp=chunk_path(v,group(g),h,g,secret);self.assertEqual(p['path'],exp);self.assertEqual(p['n'],len(exp));self.assertEqual(p['small'],-1)
        self.assertEqual(self.h.call('path',22,100,'1',guid_hex((1,2,3,4)),'-')['n'],-1)

    # ---- CDN ----
    def cdn(self,doc,attempts=4,path='ChunksV4/07/00000000000000AA_00000001000000020000000300000004.chunk'):
        return self.h.call('cdn',self.h.file(json.dumps(doc).encode() if not isinstance(doc,bytes) else doc,'.json'),attempts,path)

    def test_cdn_urls(self):
        sha=hashlib.sha1(b'manifest').hexdigest()
        doc={'elements':[{'appName':'x','labelName':'Live','buildVersion':'1.0','hash':sha.upper(),'isPreloaded':False,'manifests':[
            {'uri':'https://download.epicgames.com/Builds/Org/o-1/abc/default/M.manifest'},
            {'uri':'https://fastly-download.epicgames.com/Builds/Org/o-1/abc/default/M.manifest','queryParams':[{'name':'f_token','value':'exp=1~acl=/*~data=x~hmac=ab12'}]},
            {'uri':'https://download.epicgames.com/Builds/Org/o-1/abc/default/M.manifest','queryParams':[{'name':'a','value':'1'},{'name':'b','value':'2'}]},
            {'uri':'http://insecure.example/Builds/x/M.manifest'},
            {'uri':'https://bad host/Builds/M.manifest'},
            {'uri':'https://download.epicgames.com/M.manifest?x=1'},
            {'uri':'https://cloudflare.epicgamescdn.com/Builds/Org/o-1/abc/default/M.manifest','queryParams':[{'name':'t','value':'a#b'}]},
            {'uri':'https://epicgames-download1.akamaized.net:443/Builds/Org/o-1/abc/default/M.manifest','queryParams':[{'name':'__token__','value':'exp=9~hmac=ff'}]},
            {'uri':'https://download.epicgames.com/'+'a'*600+'/M.manifest'},
            {'noUri':True}]}]}
        r=self.cdn(doc,6)
        self.assertEqual(r['rc'],0,r);self.assertEqual(r['count'],4);self.assertEqual(r['rejected'],6);self.assertEqual(r['base_count'],3)
        self.assertEqual(r['has_sha1'],1);self.assertEqual(r['sha1'],sha);self.assertEqual(r['preloaded'],0);self.assertEqual(r['cleared'],1)
        good=[m for i,m in enumerate(doc['elements'][0]['manifests']) if i in (0,1,2,7)]
        for e,m in zip(r['entries'],good):
            base=m['uri'].rpartition('/')[0];self.assertEqual(e['base'],base)  # Legendary get_cdn_urls
            q='&'.join(f'{p["name"]}={p["value"]}' for p in m.get('queryParams',[]))
            self.assertEqual(e['manifest_url'],f'{m["uri"]}?{q}' if q else m['uri'])
            path='ChunksV4/07/00000000000000AA_00000001000000020000000300000004.chunk'
            self.assertEqual(e['chunk_plain'],base+'/'+path);self.assertEqual(e['chunk'],base+'/'+path+('?'+q if q else ''));self.assertEqual(e['tiny'],-1)
        bases=[e['base'] for e in r['entries']];distinct=[bases[0],bases[1],bases[3]]
        self.assertEqual(r['picks'],[distinct[i%3] for i in range(6)])
        self.assertEqual(self.cdn(doc,1,'../etc/passwd')['entries'][0]['chunk'],'')
        self.assertEqual(self.cdn(doc,1,'/abs.chunk')['entries'][0]['chunk'],'')
        self.assertEqual(self.cdn(doc,1,'ChunksV4//07/x.chunk')['entries'][0]['chunk'],'')
        self.assertEqual(self.cdn(doc,1,'ChunksV4/07/')['entries'][0]['chunk'],'')

    def test_cdn_rejections(self):
        m=[{'uri':'https://download.epicgames.com/Builds/a/M.manifest'}]
        def rc(doc): return self.cdn(doc,1)['rc']
        self.assertEqual(rc({'elements':[]}),E['JSON']);self.assertEqual(rc({}),E['JSON']);self.assertEqual(rc(b'{'),E['JSON'])
        self.assertEqual(rc({'elements':[{'manifests':[]}]}),E['JSON'])
        self.assertEqual(rc({'elements':[{'hash':'zz'*20,'manifests':m}]}),E['JSON'])
        self.assertEqual(rc({'elements':[{'hash':'ab','manifests':m}]}),E['JSON'])
        self.assertEqual(rc({'elements':[{'manifests':[{'uri':'ftp://x/y/M'}]}]}),E['URL'])
        self.assertEqual(rc({'elements':[{'manifests':[{'uri':'https://x..y/a/M'}]}]}),E['URL'])
        self.assertEqual(rc({'elements':[{'manifests':[{'uri':'https://x.com/'}]}]}),E['URL'])
        for port in ('0','99999','123456','','00000'):
            self.assertEqual(rc({'elements':[{'manifests':[{'uri':'https://x.com:%s/a/M'%port}]}]}),E['URL'],port)
        self.assertEqual(rc({'elements':[{'manifests':[{'uri':'https://x.com:65535/a/M'}]}]}),0)
        self.assertEqual(rc({'elements':[{'manifests':[{'uri':'https://user@x.com/a/M'}]}]}),E['URL'])
        self.assertEqual(rc({'elements':[{'manifests':[{'uri':'https://x.com/a/M','queryParams':[{'name':'a','value':'x\ny'}]}]}]}),E['URL'])
        self.assertEqual(rc({'elements':[{'manifests':[{'uri':'https://x.com/a/M','queryParams':[{'name':'a=b','value':'1'}]}]}]}),E['URL'])
        self.assertEqual(rc({'elements':[{'manifests':[{'uri':'https://x.com/a/M','queryParams':[{'name':'a','value':'x'*1100}]}]}]}),E['URL'])
        self.assertEqual(rc({'elements':[{'manifests':[{'uri':'https://x.com/a/M','queryParams':{'name':'a'}}]}]}),E['URL'])
        r=self.cdn({'elements':[{'isPreloaded':True,'manifests':m*12}]},2)
        self.assertEqual((r['rc'],r['count'],r['rejected'],r['base_count'],r['has_sha1'],r['preloaded']),(0,8,4,1,0,1))
        self.assertEqual(r['picks'],[r['entries'][0]['base']]*2)


if __name__=='__main__':
    unittest.main()
