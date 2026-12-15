"""Production thumbnail persistence: public images kept across sign-outs, corruption, quota, clear and listing."""
import ctypes as C
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import unittest
ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'scripts'))
import network_deps
from tests.test_steam_catalog import Stats
PIXELS=180*270
OWNER=b'76561198000000001'
EPIC_OWNER=b'0123456789abcdef0123456789abcdef'

class CoverCacheTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.build=tempfile.TemporaryDirectory();out=Path(cls.build.name)/'cache.dylib';source,archive=network_deps.build(host=True)
  subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-dynamiclib','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',*[str(ROOT/'src'/f) for f in ('cover_cache.c','private_store.c','settings_platform.c','memory_budget.c')],str(archive),'-o',str(out)],check=True)
  cls.lib=C.CDLL(str(out));p=C.POINTER(C.c_uint32)
  for name in ('load','save'):getattr(cls.lib,'cover_cache_'+name).argtypes=[C.c_char_p,C.c_char_p,C.c_uint32,p]
  cls.lib.cover_cache_clear.argtypes=[C.c_char_p];cls.lib.cover_cache_clear_provider.argtypes=[C.c_char_p,C.c_uint];cls.authorized=C.CFUNCTYPE(C.c_int,C.c_char_p,C.c_uint32)
  cls.lib.cover_cache_save_if.argtypes=[C.c_char_p,C.c_char_p,C.c_uint32,p,cls.authorized]
  cls.lib.cover_cache_load_kind.argtypes=[C.c_char_p,C.c_char_p,C.c_uint32,C.c_int,p]
  cls.lib.cover_cache_save_kind_if.argtypes=[C.c_char_p,C.c_char_p,C.c_uint32,C.c_int,p,cls.authorized]
 @classmethod
 def tearDownClass(cls):cls.build.cleanup()
 def setUp(self):
  self.tmp=tempfile.TemporaryDirectory();self.directory=Path(self.tmp.name);self.directory.chmod(0o700);self.path=os.fsencode(self.directory)
  self.image=(C.c_uint32*PIXELS)(*([0x123456]*PIXELS));self.output=(C.c_uint32*PIXELS)(*([0xabcdef]*PIXELS))
 def tearDown(self):
  stats=Stats();self.lib.memory_stats(C.byref(stats));self.assertEqual(stats.current,0);self.tmp.cleanup()
 def save(self,id=20,owner=OWNER):return self.lib.cover_cache_save(self.path,owner,id,self.image)
 def load(self,id=20,owner=OWNER):return self.lib.cover_cache_load(self.path,owner,id,self.output)
 def test_thumbnail_survives_reopen_and_sign_out_for_any_account(self):
  # 2026-10-28: covers are public data - another account (or none: a signed-out provider) reads the same entry.
  self.assertEqual(self.load(),1);self.assertEqual(self.save(),0);self.assertEqual(self.load(),0);self.assertEqual(list(self.output),list(self.image))
  self.output[0]=0xabcdef;self.assertEqual(self.load(owner=b'76561198000000002'),0);self.assertEqual(self.output[0],0x123456)
  self.output[0]=0xabcdef;self.assertEqual(self.load(owner=None),0);self.assertEqual(self.output[0],0x123456)
  self.assertEqual(self.save(21,owner=b'76561198000000002'),0);self.assertEqual(self.load(20),0);self.assertEqual(self.load(21,None),0)   # one index, both kept
  self.assertEqual((self.directory/'cover-index.bin').read_bytes()[16:48],hashlib.sha256(b'steam:public').digest())   # no account in the key
  self.assertEqual(self.load(99),1)
  for file in self.directory.iterdir():self.assertEqual(file.stat().st_mode&0o777,0o600)
 def test_logout_clear_waits_for_a_concurrent_cover_writer_instead_of_failing(self):
  import fcntl,threading
  self.assertEqual(self.save(),0);lock=os.open(self.directory/'cover-cache.lock',os.O_RDWR);fcntl.flock(lock,fcntl.LOCK_EX)
  releaser=threading.Timer(0.3,lambda:(fcntl.flock(lock,fcntl.LOCK_UN),os.close(lock)));releaser.start()
  start=time.monotonic();self.assertEqual(self.lib.cover_cache_clear(self.path),0);releaser.join();self.assertGreaterEqual(time.monotonic()-start,0.25);self.assertFalse(any(p.suffix=='.bin' for p in self.directory.iterdir()))
 def test_repeated_hits_of_a_recent_cover_do_not_rewrite_the_index(self):
  self.assertEqual(self.save(),0);index=self.directory/'cover-index.bin';before=index.stat().st_ino
  for _ in range(5):self.assertEqual(self.load(),0)
  self.assertEqual(index.stat().st_ino,before)
 def test_corrupt_or_truncated_thumbnail_is_a_miss_and_can_be_replaced(self):
  self.assertEqual(self.save(),0);file=self.directory/'cover-000.bin';data=bytearray(file.read_bytes());data[-1]^=1;file.write_bytes(data)
  self.assertEqual(self.load(),1);self.assertEqual(self.output[0],0xabcdef);self.assertEqual(self.save(),0);self.assertEqual(self.load(),0)
  file.write_bytes(b'PS5CVIM1');self.assertEqual(self.load(),1);self.assertEqual(self.save(),0);self.assertEqual(self.load(),0)
 def test_corrupt_index_recovers_only_from_safe_owned_file(self):
  self.assertEqual(self.save(),0);file=self.directory/'cover-index.bin';file.write_bytes(b'broken');self.assertEqual(self.load(),1);self.assertEqual(self.save(),0);self.assertEqual(self.load(),0)
  file.chmod(0o644);self.assertEqual(self.save(),-1);self.assertEqual(self.load(),-1)
 def test_index_with_a_duplicate_appid_is_corrupt_even_far_apart(self):
  # O6 (research/PEERS_2026-12-12.md): the duplicate check is a hash set, not a pairwise scan - a duplicate in the last slot
  # of a full index is still found, and a full index of distinct ids still loads.
  for id in range(1,1025):self.assertEqual(self.save(id),0,id)
  self.assertEqual(self.load(1024),0);file=self.directory/'cover-index.bin';data=bytearray(file.read_bytes())
  first=data[96:100];data[96+1023*52:96+1023*52+4]=first;data[56:88]=hashlib.sha256(bytes(data[96:])).digest();file.write_bytes(data)
  self.assertEqual(self.load(1),1);self.assertEqual(self.save(7),0);self.assertEqual(self.load(7),0)
 def test_index_duplicate_check_matches_the_pairwise_scan_on_fuzzed_indexes(self):
  # O6: the sorted duplicate check accepts and rejects exactly what the pairwise scan of earlier builds and the 1.4.3 hash
  # set did - generated/damaged indexes of every kind and slot count (legacy, wrong, truncated), dense, random and
  # probe-chain ids, copied entries near and far, bad fields, bad checksums; every 8th also through load_index (a rejected
  # file leaves an empty Index with the public key). The in-file heapsort equals qsort on adversarial shapes of every
  # length up to 1024. ASan/UBSan. Plus a benchmark smoke run.
  import json;source,archive=network_deps.build(host=True);program=Path(self.build.name)/'cover_index_diff'
  subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=undefined','-I',str(ROOT/'src'),'-I',str(source/'include'),'-DMBEDTLS_CONFIG_FILE="tls_config.h"',str(ROOT/'tests/cover_index_diff_harness.c'),*[str(ROOT/'src'/f) for f in ('private_store.c','settings_platform.c','memory_budget.c')],str(archive),'-o',str(program)],check=True)
  env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'}
  for seed in (1,0x5eed,20261215):
   with self.subTest(seed=seed):
    store=Path(self.tmp.name)/f'diff-{seed}';store.mkdir(mode=0o700)
    r=subprocess.run([str(program),'diff',str(seed),'3000',str(store)],capture_output=True,text=True,timeout=300,env=env);self.assertEqual(r.returncode,0,r.stderr);self.assertNotIn('runtime error',r.stderr)
    stats=json.loads(r.stdout);self.assertEqual(stats['iterations'],3000)
    for key in ('accepted','accepted_full','rejected_duplicate','rejected_other'):self.assertGreater(stats[key],100,stats)   # every outcome exercised
    self.assertEqual(stats['loads'],375);self.assertGreater(stats['load_rejects'],100,stats);self.assertLess(stats['load_rejects'],375,stats)
  r=subprocess.run([str(program),'sort','7'],capture_output=True,text=True,timeout=300,env=env);self.assertEqual(r.returncode,0,r.stderr);self.assertEqual(json.loads(r.stdout),{'sorted_inputs':900})
  # A save that runs out of memory at any of its allocations fails with -1 and leaves the old image and index readable
  # (the index buffer is reserved before the image file is replaced).
  store=Path(self.tmp.name)/'savefail';store.mkdir(mode=0o700)
  r=subprocess.run([str(program),'savefail',str(store)],capture_output=True,text=True,timeout=300,env=env);self.assertEqual(r.returncode,0,r.stderr+r.stdout)
  self.assertGreaterEqual(json.loads(r.stdout)['failed_saves'],3)
  r=subprocess.run([str(program),'bench','3'],capture_output=True,text=True,timeout=300,env=env);self.assertEqual(r.returncode,0,r.stderr)
  self.assertEqual(json.loads(r.stdout)['quadratic_comparisons'],1024*1023//2)   # the 523 776 comparisons O6 removes
 def test_1024_slot_quota_and_LRU_keep_recently_viewed_thumbnail(self):
  # Item 3: 1024 thumbnails per provider (was 256: an Epic library of 518 games lost its covers past the 256th).
  for id in range(1,1025):self.assertEqual(self.save(id),0,id)
  for id in (1,300,700,1024):self.assertEqual(self.load(id),0,id)
  self.assertEqual(self.save(1025),0);self.assertEqual(self.load(1),0);self.assertEqual(self.load(2),1);self.assertEqual(self.load(1025),0)
  files=list(self.directory.glob('cover-*.bin'));files=[f for f in files if f.name!='cover-index.bin'];self.assertEqual(len(files),1024)
  self.assertLessEqual(sum(f.stat().st_size for f in self.directory.iterdir()),200*1024*1024)
 def test_epic_library_larger_than_the_old_quota_keeps_every_cover(self):
  epic=(1<<28)|1
  for i in range(600):self.assertEqual(self.save(epic+i,EPIC_OWNER),0,i)
  for i in range(600):self.assertEqual(self.load(epic+i,EPIC_OWNER),0,i)
  self.assertEqual(len([f for f in self.directory.glob('epic-cover-*.bin') if f.name!='epic-cover-index.bin']),600)
 def test_index_of_256_slots_from_earlier_builds_is_read_and_widened(self):
  for id in range(1,4):self.assertEqual(self.save(id),0)
  index=self.directory/'cover-index.bin';data=bytearray(index.read_bytes());self.assertEqual(len(data),96+1024*52)
  # The same entries in the 256-slot layout of earlier builds (slot files unchanged).
  old=bytearray(data[:96+256*52]);struct.pack_into('<I',old,12,256);old[56:88]=hashlib.sha256(old[96:]).digest();index.write_bytes(bytes(old))
  for id in range(1,4):self.assertEqual(self.load(id),0,id)
  self.assertEqual(self.save(4),0);self.assertEqual(len(index.read_bytes()),96+1024*52)
  for id in range(1,5):self.assertEqual(self.load(id),0,id)
  # Any other slot count is a damaged index (a miss), never read past its end.
  struct.pack_into('<I',old,12,255);old[56:88]=hashlib.sha256(old[96:]).digest();index.write_bytes(bytes(old));self.assertEqual(self.load(1),1)
 def test_clear_removes_only_owned_cache_files_and_crash_staging(self):
  self.assertEqual(self.save(),0);user=self.directory/'user-note';user.write_text('keep')
  temp=self.directory/'cover-001.bin.tmp';temp.write_bytes(b'partial');temp.chmod(0o600)
  self.assertEqual(self.lib.cover_cache_clear(self.path),0);self.assertEqual(user.read_text(),'keep');self.assertFalse(temp.exists());self.assertEqual(self.load(),1)
 def test_links_are_refused_without_touching_target_and_authorization_fences_late_save(self):
  self.assertEqual(self.save(),0);file=self.directory/'cover-000.bin';file.unlink();outside=self.directory/'user-data';outside.write_bytes(b'keep');outside.chmod(0o600)
  for kind in ('symlink','hardlink'):
   with self.subTest(kind=kind):
    if kind=='symlink':file.symlink_to(outside)
    else:os.link(outside,file)
    self.assertEqual(self.save(),-1);self.assertEqual(self.load(),-1);self.assertEqual(outside.read_bytes(),b'keep');file.unlink()
  self.assertEqual(self.lib.cover_cache_clear(self.path),0)
  deny=self.authorized(lambda owner,id:0);self.assertEqual(self.lib.cover_cache_save_if(self.path,OWNER,20,self.image,deny),-1);self.assertEqual(self.load(),1)
 def test_old_entries_never_expire_and_invalid_owner_writes_nothing(self):
  # Downloaded once, read from the disk for good (backlog "Okładki trwale na dysku"): a 400-day-old entry still loads.
  self.assertEqual(self.save(),0);old=int(time.time())-400*86400;file=self.directory/'cover-index.bin';data=bytearray(file.read_bytes());struct.pack_into('<Q',data,96+12,old);data[56:88]=hashlib.sha256(data[96:]).digest();file.write_bytes(data)
  image=self.directory/'cover-000.bin';img=bytearray(image.read_bytes());self.assertEqual(self.load(),1)   # index and image disagree: a miss
  struct.pack_into('<Q',img,48,old);image.write_bytes(bytes(img));self.assertEqual(self.load(),0);self.assertEqual(self.output[0],0x123456)
  for owner in (b'../private',b'123',b'7656119800000000x'):self.assertEqual(self.save(owner=owner),-1)

 # Full-quality covers: 420x630 masters (kind 1) and 960x310 heroes (kind 3), separate bounded caches.
 def large(self,kind):
  n=420*630 if kind==1 else 960*310;return (C.c_uint32*n)(*([0x204060+kind]*n)),(C.c_uint32*n)()
 def save_kind(self,kind,id,image,owner=OWNER,authorized=None):return self.lib.cover_cache_save_kind_if(self.path,owner,id,kind,image,authorized or self.authorized(0))
 def load_kind(self,kind,id,out,owner=OWNER):return self.lib.cover_cache_load_kind(self.path,owner,id,kind,out)
 def test_large_and_hero_caches_roundtrip_owner_bound_and_independent_of_thumbnails(self):
  for kind in (1,3):
   image,out=self.large(kind)
   self.assertEqual(self.load_kind(kind,20,out),1);self.assertEqual(self.save_kind(kind,20,image),0);self.assertEqual(self.load_kind(kind,20,out),0);self.assertEqual(list(out),list(image))
   out[0]=7;self.assertEqual(self.load_kind(kind,20,out,owner=b'76561198000000002'),0);self.assertEqual(out[0],0x204060+kind)   # public, any account
  self.assertEqual(self.load(),1)   # a master is not a thumbnail
  self.assertEqual(self.save(),0);self.assertEqual(self.load(),0)
  names={p.name for p in self.directory.iterdir()}
  self.assertTrue({'cover-index.bin','cover-000.bin','cover-large-index.bin','cover-large-00.bin','cover-hero-index.bin','cover-hero-0.bin'}<=names,names)
  self.assertEqual((self.directory/'cover-large-00.bin').stat().st_size,96+420*630*4);self.assertEqual((self.directory/'cover-hero-0.bin').stat().st_size,96+960*310*4)
  image,out=self.large(1)
  for kind in (2,4,-1):self.assertEqual(self.lib.cover_cache_save_kind_if(self.path,OWNER,20,kind,image,self.authorized()),-1);self.assertEqual(self.load_kind(kind,20,out),-1)
  deny=self.authorized(lambda owner,id:0);self.assertEqual(self.save_kind(1,21,image,authorized=deny),-1);self.assertEqual(self.load_kind(1,21,out),1)
  self.assertEqual(self.lib.cover_cache_save_kind_if(self.path,OWNER,22,1,image,self.authorized()),0)
 def test_large_quota_LRU_corruption_and_age(self):
  for kind,slots in ((1,24),(3,8)):
   with self.subTest(kind=kind):
    image,out=self.large(kind)
    for id in range(1,slots+1):self.assertEqual(self.save_kind(kind,id,image),0)
    self.assertEqual(self.load_kind(kind,1,out),0);self.assertEqual(self.save_kind(kind,slots+1,image),0)
    self.assertEqual(self.load_kind(kind,1,out),0);self.assertEqual(self.load_kind(kind,2,out),1);self.assertEqual(self.load_kind(kind,slots+1,out),0)
    prefix='cover-large-' if kind==1 else 'cover-hero-'
    files=[f for f in self.directory.glob(prefix+'*.bin') if 'index' not in f.name];self.assertEqual(len(files),slots)
    victim=self.directory/(prefix+('00' if kind==1 else '0')+'.bin');data=bytearray(victim.read_bytes());data[-1]^=1;victim.write_bytes(data)
    owner_of=struct.unpack_from('<I',data,12)[0];self.assertEqual(self.load_kind(kind,owner_of,out),1)
    index=self.directory/(prefix+'index.bin');data=bytearray(index.read_bytes())
    for slot in range(slots):struct.pack_into('<Q',data,96+slot*52+12,int(time.time())-31*86400)
    data[56:88]=hashlib.sha256(data[96:]).digest();index.write_bytes(data);self.assertEqual(self.load_kind(kind,1,out),1)   # index/image disagree
    index.write_bytes(b'broken');self.assertEqual(self.load_kind(kind,1,out),1);self.assertEqual(self.save_kind(kind,1,image),0);self.assertEqual(self.load_kind(kind,1,out),0)
  self.assertLessEqual(sum(f.stat().st_size for f in self.directory.glob('cover-*-*')),24*(96+420*630*4)+8*(96+960*310*4)+2*(96+24*52))
 def test_logout_clear_removes_every_cache_and_staging_file(self):
  for kind in (1,3):self.assertEqual(self.save_kind(kind,20,self.large(kind)[0]),0)
  self.assertEqual(self.save(),0)
  for name in ('cover-large-03.bin.tmp','cover-hero-index.bin.tmp','cover-large-index.bin.tmp'):(self.directory/name).write_bytes(b'partial');(self.directory/name).chmod(0o600)
  user=self.directory/'user-note';user.write_text('keep')
  self.assertEqual(self.lib.cover_cache_clear(self.path),0);self.assertEqual(sorted(p.name for p in self.directory.iterdir() if p.name!='cover-cache.lock'),['user-note'])

 # Item 66: one set of cache files per provider (provider in the top 4 bits of the game id), own owner and quota.
 def test_providers_have_separate_files_owners_and_logout(self):
  EPIC_OWNER=b'0123456789abcdef0123456789abcdef';epic=(1<<28)|20;gog=(2<<28)|20;local=(3<<28)|20
  self.assertEqual(self.save(),0);self.assertEqual(self.save(epic,EPIC_OWNER),0);self.assertEqual(self.save(gog,b'48151623'),0);self.assertEqual(self.save(local,b'local'),0)
  for id,owner in ((20,OWNER),(epic,EPIC_OWNER),(gog,b'48151623'),(local,b'local')):self.output[0]=0;self.assertEqual(self.load(id,owner),0);self.assertEqual(self.output[0],0x123456)
  names={p.name for p in self.directory.iterdir()}
  self.assertTrue({'cover-index.bin','cover-000.bin','epic-cover-index.bin','epic-cover-000.bin','gog-cover-index.bin','local-cover-000.bin'}<=names,names)
  # Owners are checked per provider: a SteamID is not an Epic account, hex is not a SteamID, local takes only "local".
  self.assertEqual(self.save(epic,OWNER),-1);self.assertEqual(self.save(20,EPIC_OWNER),-1);self.assertEqual(self.save(epic,EPIC_OWNER.upper()),-1)
  self.assertEqual(self.save(local,b'someone'),-1);self.assertEqual(self.save(gog,b'0123'),-1);self.assertEqual(self.save((4<<28)|20,OWNER),-1)
  self.assertEqual(self.load(epic,b'fedcba9876543210fedcba9876543210'),0)   # another Epic account: the same public image
  # New indexes carry a public key per provider, never an account.
  self.assertEqual((self.directory/'cover-index.bin').read_bytes()[16:48],hashlib.sha256(b'steam:public').digest())
  self.assertEqual((self.directory/'epic-cover-index.bin').read_bytes()[16:48],hashlib.sha256(b'epic:public').digest())
  # "Wyczyść cache" per provider clears only that provider.
  temp=self.directory/'epic-cover-003.bin.tmp';temp.write_bytes(b'partial');temp.chmod(0o600)
  self.assertEqual(self.lib.cover_cache_clear_provider(self.path,1),0);self.assertFalse(temp.exists())
  self.assertEqual(self.load(epic,EPIC_OWNER),1);self.assertEqual(self.load(20),0);self.assertEqual(self.load(gog,b'48151623'),0)
  self.assertFalse(any(p.name.startswith('epic-') for p in self.directory.iterdir()))
  self.assertEqual(self.lib.cover_cache_clear(self.path),0);self.assertEqual(self.load(20),1);self.assertEqual(self.load(local,b'local'),0)
  self.assertEqual(self.lib.cover_cache_clear_provider(self.path,4),-1)

 def test_index_of_an_earlier_build_bound_to_an_account_stays_readable_for_everyone(self):
  # Earlier builds keyed the index and every image by SHA-256(SteamID) / ("epic:"+account): those covers stay valid.
  self.assertEqual(self.save(),0);self.assertEqual(self.save(21),0)
  key=hashlib.sha256(OWNER).digest()
  index=self.directory/'cover-index.bin';data=bytearray(index.read_bytes());data[16:48]=key;data[56:88]=hashlib.sha256(data[96:]).digest();index.write_bytes(bytes(data))
  for name in ('cover-000.bin','cover-001.bin'):f=self.directory/name;b=bytearray(f.read_bytes());b[16:48]=key;f.write_bytes(bytes(b))
  self.assertEqual(self.load(20,None),0);self.assertEqual(self.load(21,b'76561198000000002'),0)
  self.assertEqual(self.save(22,b'76561198000000002'),0);self.assertEqual(self.load(22),0)   # new entries join the old key
  self.assertEqual(index.read_bytes()[16:48],key)
 def test_clear_all_and_list(self):
  self.lib.cover_cache_clear_all.argtypes=[C.c_char_p];self.lib.cover_cache_list.argtypes=[C.c_char_p,C.c_uint,C.c_int,C.POINTER(C.c_uint32),C.c_uint,C.POINTER(C.c_uint)]
  epic=(1<<28)
  for id in (30,10,20):self.assertEqual(self.save(id),0)
  for n in (5,3):self.assertEqual(self.save(epic|n,EPIC_OWNER),0)
  ids=(C.c_uint32*8)();count=C.c_uint(99)
  self.assertEqual(self.lib.cover_cache_list(self.path,0,0,ids,8,C.byref(count)),0);self.assertEqual(list(ids)[:count.value],[10,20,30])
  self.assertEqual(self.lib.cover_cache_list(self.path,1,0,ids,1,C.byref(count)),0);self.assertEqual(count.value,1);self.assertIn(ids[0],(epic|3,epic|5))   # capacity bound
  self.assertEqual(self.lib.cover_cache_list(self.path,0,1,ids,8,C.byref(count)),0);self.assertEqual(count.value,0)   # no masters
  self.assertEqual(self.lib.cover_cache_list(self.path,9,0,ids,8,C.byref(count)),-1)
  choices=self.directory/'cover-choices.bin';choices.write_bytes(b'keep');choices.chmod(0o600)
  self.assertEqual(self.lib.cover_cache_clear_all(self.path),0)
  self.assertEqual(sorted(p.name for p in self.directory.iterdir() if p.name!='cover-cache.lock'),['cover-choices.bin'])
  self.assertEqual(self.lib.cover_cache_list(self.path,0,0,ids,8,C.byref(count)),0);self.assertEqual(count.value,0)

if __name__=='__main__':unittest.main()
