"""Depot chunk processing (AES ECB-IV/CBC, PK/VZa/VSZa, Steam Adler-32, SHA-1) and the vendored
LZMA SDK / zstd decoders, run under ASan/UBSan. SteamKit vectors + synthetic and corrupted chunks."""
import hashlib
import io
import json
import lzma
import os
import platform
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
import zlib

ROOT=Path(__file__).resolve().parent.parent
FIX=ROOT/'tests/fixtures/steam_chunk'
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps  # noqa: E402

SOURCES=['steam_cdn.c','steam_crypto.c','steam_lzma.c','steam_zstd.c','steam_inflate.c','steam_transport.c',
         'steam_wire.c','memory_budget.c','net_platform.c','tls_platform.c']
ENV={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:abort_on_error=0','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
# SteamKit2/Tests/DepotChunkFacts.cs @ 2049844f (keys, sizes, Adler-32 seed 0, chunk id = SHA-1).
STEAMKIT=[
 ('depot_440_chunk_bac8e2657470b2eb70d6ddcd6c07004be8738697.bin','44CE5C5297A415A1A6F69C856037A5A2FDD82CD474FA659EDFB4D59B2ABC55FC',2130218374,320,544,'PK'),
 ('depot_232250_chunk_7b8567d9b3c09295cdbf4978c32b348d8e76c750.bin','E5F6AED55E9ECE429E56B813FBF6BFE924F3CF72972FDBD0571FFCAD9F2F7DAA',2894626744,304,798,'VZa'),
 ('depot_4_chunk_dc036a660987d8f705936d4443fedb5e1d2e5d9b.bin','57EF98DE5388A84CBD6BA94DCDA36F8BB749177DAABF35212FEFCC098333E4D5',649235822,25072,68887,'VZa'),
 ('depot_1004_chunk_b4e70afde4693284936da1a67758c897a492e1fc.bin','F21FAA4F29ECEE9D192FC1784D1701376EB87E13521824CEAF0116B10C558A81',1759764290,33536,113816,'VSZa'),
 ('depot_3441461_chunk_9e72678e305540630a665b93e1463bc3983eb55a.bin','0102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F20',3753325726,176,156,'VSZa'),
]
KEY=bytes(range(100,132))
PROTOCOL=-6


def payload(n,seed):
    """Deterministic mix of text runs and random blocks (also used to build the zstd fixtures)."""
    out=bytearray();i=0
    words=[b'steam ',b'depot ',b'chunk ',b'PS5 ',b'zstd ',b'lzma ',b'\x00\x00\x00\x00',b'data\n']
    while len(out)<n:
        h=hashlib.sha256(seed.encode()+i.to_bytes(8,'little')).digest();i+=1
        out+=h if h[0]&1 else b''.join(words[b&7] for b in h[1:9])
    return bytes(out[:n])


def adler0(data): return zlib.adler32(data,0)  # Steam: Adler-32 with seed 0


def vzip(data,lc=3,lp=0,pb=2,dict_size=1<<20,stream=None,size=None,tail=b'zv',version=b'a',props_byte=None):
    if stream is None:
        stream=lzma.compress(data,format=lzma.FORMAT_RAW,filters=[{'id':lzma.FILTER_LZMA1,'dict_size':dict_size,'lc':lc,'lp':lp,'pb':pb}])
    props=bytes([(pb*5+lp)*9+lc if props_byte is None else props_byte])+struct.pack('<I',dict_size);crc=struct.pack('<I',zlib.crc32(data))
    return b'VZ'+version+crc+props+stream+crc+struct.pack('<I',len(data) if size is None else size)+tail


def zstd_raw_frame(data,declared=None,checksum=False):
    """Single-segment zstd frame of raw blocks (RFC 8878) built without a compressor."""
    size=len(data) if declared is None else declared
    if size<256: fhd,fcs=0x20,bytes([size])
    elif size<65536+256: fhd,fcs=0x60,struct.pack('<H',size-256)
    else: fhd,fcs=0xA0,struct.pack('<I',size)
    out=bytearray(b'\x28\xb5\x2f\xfd'+bytes([fhd|(4 if checksum else 0)])+fcs)
    blocks=[data[i:i+131072] for i in range(0,len(data),131072)] or [b'']
    for i,b in enumerate(blocks): out+=struct.pack('<I',(len(b)<<3)|(1 if i==len(blocks)-1 else 0))[:3]+b
    return bytes(out)


def vzstd(frame,data,size=None,tail=b'zsv',unknown=b'\0\0\0\0'):
    crc=struct.pack('<I',zlib.crc32(data))
    return b'VSZa'+crc+frame+crc+struct.pack('<I',len(data) if size is None else size)+unknown+tail


def pkzip(data,method=zipfile.ZIP_DEFLATED,name='z',comment=b'',extra_entry=False):
    b=io.BytesIO()
    with zipfile.ZipFile(b,'w',method) as z:
        z.writestr(name,data)
        if extra_entry: z.writestr('y',b'other')
        z.comment=comment
    return b.getvalue()


class Harness:
    def __init__(self,work,sanitize=True,arch=None,archive=None):
        source,host_archive=network_deps.build(host=True);archive=archive or host_archive
        self.work=Path(work);self.n=0;self.arch=arch
        self.exe=self.work/(('chunk_'+arch) if arch else 'chunk_asan' if sanitize else 'chunk_fast')
        flags=['-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=undefined'] if sanitize else ['-O2']
        if arch: flags+=['-arch',arch,'-maes','-mpclmul','-msse4.1']
        subprocess.run(['/usr/bin/clang','-std=c11',*flags,'-Wall','-Wextra','-Werror','-I',str(ROOT/'src'),'-I',str(source/'include'),
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"',str(ROOT/'tests/steam_chunk_harness.c'),*[str(ROOT/'src'/f) for f in SOURCES],
                        str(archive),'-o',str(self.exe)],check=True)

    def call(self,*args):
        r=subprocess.run([*(['arch','-'+self.arch] if self.arch else []),str(self.exe),*map(str,args)],capture_output=True,text=True,env=ENV,timeout=600)
        if r.returncode: raise AssertionError('harness failed rc=%d\n%s\n%s'%(r.returncode,r.stdout[-2000:],r.stderr[-6000:]))
        return [json.loads(line) for line in r.stdout.splitlines()]

    def file(self,data,suffix='.bin'):
        self.n+=1;p=self.work/('f%05d%s'%(self.n,suffix));p.write_bytes(data);return p

    def encrypt(self,plain,key=KEY,iv=bytes(range(16))):return self.encrypt_many([plain],key,iv)[0]

    def encrypt_many(self,plains,key=KEY,iv=bytes(range(16))):
        pairs=[]
        for p in plains:
            src=self.file(p);pairs.append((src,self.work/('e%05d.bin'%self.n)))
        for i in range(0,len(pairs),200): self.call('encrypt',key.hex(),iv.hex(),*[x for pair in pairs[i:i+200] for x in pair])
        return [dst.read_bytes() for _,dst in pairs]

    def case(self,data,key,sha,checksum,original,compressed=None):
        head=key+sha+struct.pack('<III',checksum,original,len(data) if compressed is None else compressed)
        return self.file(head+data,'.case')

    def run_all(self,cases,test):
        lines=[]
        for i in range(0,len(cases),200):
            got=self.call('run',*cases[i:i+200]);test.assertEqual(got[-1]['memory_current'],0);lines+=got[:-1]
        for x in lines: test.assertEqual(x.get('inplace'),1,x)  # in-place variant (download pipeline) agrees
        return lines


class ChunkTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.h=Harness(cls.tmp.name)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def plain_cases(self,items,key=KEY):
        """Encrypt chunk plaintexts [(plain, decompressed data)]; refs describe the true data."""
        bodies=self.h.encrypt_many([p for p,_ in items],key)
        return [self.h.case(body,key,hashlib.sha1(d).digest(),adler0(d),len(d)) for body,(_,d) in zip(bodies,items)]

    def expect(self,cases,rc,sha=None):
        results=self.h.run_all(cases,self)
        for i,(r,c) in enumerate(zip(results,cases)):
            self.assertEqual(r['rc'],rc,'case %d %s'%(i,c.name))
            if rc: self.assertEqual(r['zeroed'],1,'failed chunk output must be wiped')
            elif sha: self.assertEqual(r['sha'],sha[i])
        return results

    def steamkit(self,name,key):
        data=(FIX/name).read_bytes();sha=bytes.fromhex(name.split('_chunk_')[1][:40]);return data,bytes.fromhex(key),sha

    def test_steamkit_vectors_decrypt_decompress_and_verify(self):
        cases,shas=[],[]
        for name,key,checksum,comp,orig,kind in STEAMKIT:
            data,k,sha=self.steamkit(name,key)
            self.assertEqual(len(data),comp)
            cases.append(self.h.case(data,k,sha,checksum,orig));shas.append(sha.hex())
        self.expect(cases,0,shas)

    def test_every_steamkit_ciphertext_byte_flip_is_rejected(self):
        cases=[]
        for name,key,checksum,comp,orig,kind in STEAMKIT:
            data,k,sha=self.steamkit(name,key)
            step=max(1,len(data)//48)
            for pos in sorted(set(range(0,len(data),step))|set(range(len(data)-17,len(data)))|{len(data)//2}):
                bad=bytearray(data);bad[pos]^=0x55;cases.append(self.h.case(bytes(bad),k,sha,checksum,orig))
        self.assertGreater(len(cases),200)
        self.expect(cases,PROTOCOL)

    def test_reference_and_key_mismatches_are_rejected(self):
        cases=[]
        for name,key,checksum,comp,orig,kind in STEAMKIT:
            data,k,sha=self.steamkit(name,key)
            wrong=bytearray(k);wrong[31]^=1
            cases+=[self.h.case(data,bytes(wrong),sha,checksum,orig),
                    self.h.case(data,k,sha,checksum^1,orig),
                    self.h.case(data,k,bytes([sha[0]^1])+sha[1:],checksum,orig),
                    self.h.case(data,k,sha,checksum,orig+1),
                    self.h.case(data,k,sha,checksum,orig-1),
                    self.h.case(data,k,sha,checksum,orig,comp+16),
                    self.h.case(data,k,sha,checksum,orig,comp-16),
                    self.h.case(data[:-16],k,sha,checksum,orig),            # truncated, ref says full size
                    self.h.case(data[:-16],k,sha,checksum,orig,comp-16),    # truncated and ref adjusted
                    self.h.case(data[:32],k,sha,checksum,orig,32),
                    self.h.case(data[:-1],k,sha,checksum,orig,comp-1),      # not a multiple of 16
                    self.h.case(data[:16],k,sha,checksum,orig,16),          # IV only
                    self.h.case(data,k,sha,checksum,0)]                     # empty chunk
        self.expect(cases,PROTOCOL)
        data,k,sha=self.steamkit(STEAMKIT[0][0],STEAMKIT[0][1])
        # Above STEAM_CHUNK_MAX_SIZE the caller's buffer size is not trusted, so it is not touched.
        r=self.h.run_all([self.h.case(data,k,sha,STEAMKIT[0][2],16*1024*1024+1)],self)[0]
        self.assertEqual((r['rc'],r['zeroed']),(PROTOCOL,0))

    def test_synthetic_lzma_zstd_and_zip_chunks(self):
        items=[]
        def add(plain,data):items.append((plain,data))
        for n in [1,100,4096,70000,1<<20]:
            d=payload(n,'vzip-%d'%n);add(vzip(d),d)
        d=payload(50000,'props')
        add(vzip(d,lc=0,lp=2,pb=0),d);add(vzip(d,lc=1,lp=3,pb=4),d);add(vzip(d,lc=4,lp=0,pb=1),d);add(vzip(d,dict_size=4096),d)
        for name,(n,seed) in [('synthetic_zstd_a_70000.zst',(70000,'zstd-a')),('synthetic_zstd_b_262144.zst',(262144,'zstd-b')),('synthetic_zstd_c_5000_nosize.zst',(5000,'zstd-c'))]:
            d=payload(n,seed);add(vzstd((FIX/name).read_bytes(),d),d)
        for n in [1,255,256,65791,131077,300000]:
            d=payload(n,'raw-%d'%n);add(vzstd(zstd_raw_frame(d),d),d)
        d=payload(1000,'skip');add(vzstd(zstd_raw_frame(d)+b'\x50\x2a\x4d\x18'+struct.pack('<I',3)+b'abc',d),d)  # trailing skippable frame
        # Verifier: a leading skippable frame and several concatenated frames are valid zstd input
        # (steam_zstd.h promises them); the content-size pre-check must sum all frames.
        d=payload(3000,'lead-skip');add(vzstd(b'\x5f\x2a\x4d\x18'+struct.pack('<I',5)+b'hello'+zstd_raw_frame(d),d),d)
        d=payload(90000,'multi');add(vzstd(zstd_raw_frame(d[:200])+zstd_raw_frame(d[200:70000])+zstd_raw_frame(d[70000:]),d),d)
        for n in [1,544,70000]:
            d=payload(n,'pk-%d'%n);add(pkzip(d),d);add(pkzip(d,zipfile.ZIP_STORED),d)
        d=payload(2000,'pk-comment');add(pkzip(d,comment=b'PS5Steam'),d)
        self.expect(self.plain_cases(items),0,[hashlib.sha1(d).hexdigest() for _,d in items])

    def test_malformed_plaintext_containers_are_rejected(self):
        d=payload(20000,'bad');stream=lzma.compress(d,format=lzma.FORMAT_RAW,filters=[{'id':lzma.FILTER_LZMA1,'dict_size':1<<20,'lc':3,'lp':0,'pb':2}])
        frame=(FIX/'synthetic_zstd_a_70000.zst').read_bytes();za=payload(70000,'zstd-a')
        bad_plain=[
         (b'ABCD'+bytes(60),d),                                   # unknown magic
         (b'VZa',d),                                              # plaintext shorter than 16 bytes
         (vzip(d,version=b'd'),d),(vzip(d,tail=b'zx'),d),(vzip(d,size=0xffffffff),d),(vzip(d,size=len(d)+1),d),(vzip(d,size=len(d)-1),d),
         (vzip(d,stream=stream[:len(stream)//2]),d),(vzip(d,stream=stream[:4]),d),(vzip(d,stream=b''),d),
         (b'VZa'+bytes(4)+bytes([225])+struct.pack('<I',1<<20)+stream+bytes(4)+struct.pack('<I',len(d))+b'zv',d),  # props byte >= 225
         (vzip(d,stream=stream,props_byte=(0*5+4)*9+8),d),        # lc+lp=12 above STEAM_LZMA_MAX_LCLP
         (vzstd(frame,za,size=len(za)+1),za),(vzstd(frame,za,tail=b'zsx'),za),(vzstd(frame[:len(frame)//2],za),za),
         (vzstd(frame[:len(frame)//3]+frame[2*len(frame)//3:],za),za),(vzstd(b'\x29'+frame[1:],za),za),(vzstd(frame+b'junk',za),za),
         (vzstd(zstd_raw_frame(za,declared=len(za)-1),za),za),     # header content size disagrees with ref
         (vzstd(zstd_raw_frame(za[:100])+zstd_raw_frame(za[100:-1]),za),za),  # frames sum to one byte less
         (vzstd(zstd_raw_frame(za[:100])+zstd_raw_frame(za[100:])+zstd_raw_frame(b'x'),za),za),  # one byte more
         (vzstd(b'',d)[:22],d),
         (pkzip(d,extra_entry=True),d),(pkzip(d)[:-30],d),
        ]
        z=bytearray(pkzip(d));cd=z.rfind(b'PK\x01\x02')
        enc=bytearray(z);enc[cd+8]|=1;bad_plain.append((bytes(enc),d))          # encrypted entry
        m=bytearray(z);m[cd+10]=12;bad_plain.append((bytes(m),d))               # bzip2 method
        z64=bytearray(z);z64[cd+20:cd+24]=b'\xff\xff\xff\xff';bad_plain.append((bytes(z64),d))
        lsig=bytearray(z);lsig[0]=0x51;bad_plain.append((bytes(lsig),d))
        lm=bytearray(z);lm[8]=0;bad_plain.append((bytes(lm),d))                  # local/central method mismatch
        st=bytearray(pkzip(d,zipfile.ZIP_STORED));c2=st.rfind(b'PK\x01\x02');st[c2+20]^=1;bad_plain.append((bytes(st),d))
        ld=bytearray(z);ld[30+1+10]^=0xff;bad_plain.append((bytes(ld),d))        # corrupt deflate data
        self.expect(self.plain_cases(bad_plain),PROTOCOL)

    def test_random_mutations_never_crash_and_never_pass_wrong_data(self):
        rng=random.Random(4242);items=[]
        bases=[]
        for i in range(3):
            d=payload(rng.randrange(200,9000),'fz-%d'%i);bases+=[(vzip(d),d),(vzstd(zstd_raw_frame(d),d),d),(pkzip(d),d)]
        for name,(n,seed) in [('synthetic_zstd_c_5000_nosize.zst',(5000,'zstd-c'))]:
            d=payload(n,seed);bases.append((vzstd((FIX/name).read_bytes(),d),d))
        for _ in range(360):
            plain,d=rng.choice(bases);m=bytearray(plain);op=rng.randrange(4)
            if op==0:
                for _ in range(rng.randrange(1,9)): m[rng.randrange(len(m))]=rng.randrange(256)
            elif op==1: del m[rng.randrange(len(m)):]
            elif op==2: i=rng.randrange(len(m));m[i:i]=bytes(rng.randrange(256) for _ in range(rng.randrange(1,40)))
            else: i=rng.randrange(len(m));del m[i:i+rng.randrange(1,40)]
            items.append((bytes(m),d))
        results=self.h.run_all(self.plain_cases(items),self)
        for r,sha in zip(results,[hashlib.sha1(d).hexdigest() for _,d in items]):
            self.assertIn(r['rc'],(0,PROTOCOL))
            if r['rc']==0: self.assertEqual(r['sha'],sha)   # accepted only when the output is exactly the referenced chunk
            else: self.assertEqual(r['zeroed'],1)

    def test_codec_entry_points_validate_arguments(self):
        d=payload(30000,'codec');stream=lzma.compress(d,format=lzma.FORMAT_RAW,filters=[{'id':lzma.FILTER_LZMA1,'dict_size':1<<16,'lc':3,'lp':0,'pb':2}])
        props=(bytes([93])+struct.pack('<I',1<<16)).hex();s=self.h.file(stream);sha=hashlib.sha1(d).hexdigest()
        self.assertEqual(self.h.call('lzma',props,s,len(d))[0],{'rc':0,'errno':'','sha':sha})
        self.assertEqual(self.h.call('lzma',props,s,len(d)-7)[0]['sha'],hashlib.sha1(d[:-7]).hexdigest())  # match cut at output end
        self.assertEqual(self.h.call('lzma',props,s,len(d)+1)[0]['errno'],'EILSEQ')
        self.assertEqual(self.h.call('lzma',props,s,0)[0]['errno'],'EINVAL')
        self.assertEqual(self.h.call('lzma','e1'+props[2:],s,len(d))[0]['errno'],'EINVAL')
        self.assertEqual(self.h.call('lzma',props,self.h.file(stream[:3]),len(d))[0]['errno'],'EILSEQ')
        z=self.h.file((FIX/'synthetic_zstd_a_70000.zst').read_bytes());za=payload(70000,'zstd-a')
        self.assertEqual(self.h.call('zstd',z,70000)[0],{'rc':0,'errno':'','sha':hashlib.sha1(za).hexdigest()})
        self.assertEqual(self.h.call('zstd',z,69999)[0]['errno'],'EILSEQ')
        self.assertEqual(self.h.call('zstd',z,70001)[0]['errno'],'EILSEQ')
        nosize=self.h.file((FIX/'synthetic_zstd_c_5000_nosize.zst').read_bytes())
        self.assertEqual(self.h.call('zstd',nosize,5000)[0]['rc'],0)
        self.assertEqual(self.h.call('zstd',nosize,5001)[0]['errno'],'EILSEQ')
        self.assertEqual(self.h.call('zstd',self.h.file(b'\x28\xb5\x2f\xfd'),10)[0]['errno'],'EILSEQ')
        self.assertEqual(self.h.call('zstd',self.h.file(zstd_raw_frame(b'x'*300,checksum=True)+b'\x00\x00\x00\x00'),300)[0]['errno'],'EILSEQ')
        two=self.h.file(zstd_raw_frame(za[:1234])+(FIX/'synthetic_zstd_a_70000.zst').read_bytes())
        self.assertEqual(self.h.call('zstd',two,70000+1234)[0],{'rc':0,'errno':'','sha':hashlib.sha1(za[:1234]+za).hexdigest()})
        self.assertEqual(self.h.call('zstd',two,70000+1233)[0]['errno'],'EILSEQ')
        for line in [self.h.call('zstd',z,70000),self.h.call('lzma',props,s,len(d))]: self.assertEqual(line[-1]['memory_current'],0)

    def test_decoder_units_use_the_memory_budget_and_export_only_prefixed_symbols(self):
        """Verifier: no libc malloc/calloc/free in the decoder units (every allocation is budgeted) and
        no unprefixed globals (e.g. zstd's g_debuglevel) that could clash with other linked code."""
        source,_=network_deps.build(host=True)
        prefixes={'steam_zstd.c':('ZSTD_','HUF_','FSE_','XXH','ERR_','steam_zstd_'),'steam_lzma.c':('Lzma','steam_lzma_')}
        for unit,allowed in prefixes.items():
            obj=Path(self.tmp.name)/(unit+'.o')
            subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-I',str(ROOT/'src'),'-I',str(source/'include'),
                            '-c',str(ROOT/'src'/unit),'-o',str(obj)],check=True)
            undefined=subprocess.run(['nm','-u',str(obj)],capture_output=True,text=True,check=True).stdout.split()
            self.assertFalse({'_malloc','_calloc','_free','_realloc'}&set(undefined),unit)
            defined=[l.split()[-1].lstrip('_') for l in subprocess.run(['nm','-g','--defined-only',str(obj)],capture_output=True,text=True,check=True).stdout.splitlines() if l.strip()]
            self.assertTrue(defined,unit)
            self.assertEqual([s for s in defined if not s.startswith(allowed)],[],unit)

    def test_vendored_decoder_sources_are_pinned_and_complete(self):
        network_deps.verify_native_sources()
        import shutil
        for lib in network_deps.DEPOT_CODECS:
            vendor=ROOT/'third_party'/lib;listed=json.loads((vendor/'UPSTREAM.json').read_text())['files_sha256']
            present={str(p.relative_to(vendor)) for p in vendor.rglob('*') if p.is_file() and p.name!='UPSTREAM.json'}
            self.assertEqual(present,set(listed),lib)
            with tempfile.TemporaryDirectory() as tmp:
                shutil.copytree(vendor,Path(tmp)/'third_party'/lib)
                victim=Path(tmp)/'third_party'/lib/sorted(listed)[0];victim.write_bytes(victim.read_bytes()+b' ')
                old=network_deps.ROOT;network_deps.ROOT=Path(tmp)
                try:
                    with self.assertRaisesRegex(RuntimeError,'Changed pinned '+lib): network_deps.verify_vendor(lib)
                finally: network_deps.ROOT=old

    def test_x86_64_aes_ni_configuration_decrypts_the_vectors(self):
        """The PS5 target predefines __AES__/__PCLMUL__ (znver2), so tls_config.h enables MBEDTLS_AESNI_C with
        MBEDTLS_AES_USE_HARDWARE_ONLY there. The same configuration built for x86-64 macOS (-maes -mpclmul)
        runs under Rosetta 2 here: SteamKit vectors, in-place and buffered chunk paths, AES-GCM not needed."""
        if platform.system()!='Darwin' or platform.machine()!='arm64' or subprocess.run(['arch','-x86_64','/usr/bin/true']).returncode:
            self.skipTest('needs Apple silicon with Rosetta 2')
        work=Path(self.tmp.name)/'x86';work.mkdir(exist_ok=True)
        source,_=network_deps.build(host=True)
        flags=['-arch','x86_64','-maes','-mpclmul','-msse4.1','-O1','-I',str(source/'include'),'-I',str(ROOT/'src'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"']
        def one(c):
            o=work/(c.stem+'.o');subprocess.run(['/usr/bin/clang',*flags,'-c',str(c),'-o',str(o)],check=True,capture_output=True);return o
        from concurrent.futures import ThreadPoolExecutor
        with ThreadPoolExecutor(max_workers=8) as pool: objects=list(pool.map(one,sorted((source/'library').glob('*.c'))))
        archive=work/'libmbedtls.a';subprocess.run(['/usr/bin/ar','rcs',str(archive),*map(str,objects)],check=True,capture_output=True)
        symbols=subprocess.run(['/usr/bin/nm',str(work/'aesni.o')],capture_output=True,text=True,check=True).stdout
        self.assertIn('T _mbedtls_aesni_crypt_ecb',symbols)
        x86=Harness(work,sanitize=False,arch='x86_64',archive=archive)
        cases,shas=[],[]
        for name,key,checksum,comp,orig,kind in STEAMKIT:
            data,k,sha=self.steamkit(name,key);cases.append(x86.case(data,k,sha,checksum,orig));shas.append(sha.hex())
        d=payload(1<<20,'aesni');body=x86.encrypt(vzstd(zstd_raw_frame(d),d))   # encrypted by the AES-NI build too
        cases.append(x86.case(body,KEY,hashlib.sha1(d).digest(),adler0(d),len(d)));shas.append(hashlib.sha1(d).hexdigest())
        results=x86.run_all(cases,self)
        self.assertEqual([r['rc'] for r in results],[0]*len(cases));self.assertEqual([r['sha'] for r in results],shas)
        self.assertEqual(self.h.encrypt(b'same bytes either way'),x86.encrypt(b'same bytes either way'))   # matches the software/AESCE build

    def test_throughput_of_large_chunks_is_reported(self):
        fast=Harness(self.tmp.name,sanitize=False);rates={}
        for kind,plain_fn in [('VZa',lambda d:vzip(d)),('VSZa',lambda d:vzstd(zstd_raw_frame(d),d))]:
            d=payload(1<<20,'bench-'+kind);body=fast.encrypt(plain_fn(d))
            case=fast.case(body,KEY,hashlib.sha1(d).digest(),adler0(d),len(d))
            seconds=fast.call('bench',case,20)[0]['seconds'];rates[kind]=round(20/seconds,1)
        print('\nchunk throughput (MiB/s of decompressed data, host -O2):',rates,file=sys.stderr)
        for v in rates.values(): self.assertGreater(v,5)


if __name__=='__main__':
    unittest.main()
