"""Exercise production PICS/VDF/time transaction code at the CM boundary."""
import ctypes as C
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parent.parent
class Slice(C.Structure):_fields_=[('data',C.c_void_p),('size',C.c_size_t)]
class App(C.Structure):_fields_=[('appid',C.c_uint32),('type',C.c_int),('has_time',C.c_int),('minutes',C.c_uint32),('name',C.c_char*257),('source',C.c_char*49),('entitlement',C.c_uint8)]
class Snapshot(C.Structure):_fields_=[('apps',C.POINTER(App)),('count',C.c_uint32),('packages',C.c_uint32),('counts',C.c_uint32*6),('missing',C.c_uint32),('show_time',C.c_int),('time_ready',C.c_int),('time_counts',C.c_uint32*3),('sync',C.c_uint64),('time_sync',C.c_uint64),('updated',C.c_uint64),('family_unavailable',C.c_int),('family_allowed_count',C.c_uint32),('family_allowed',C.POINTER(C.c_uint32))]
class Stats(C.Structure):_fields_=[('current',C.c_uint64),('peak',C.c_uint64),('allocations',C.c_uint64),('rejections',C.c_uint64)]
def var(n):
 out=bytearray()
 while n>127:out.append((n&127)|128);n>>=7
 out.append(n);return bytes(out)
def v(f,n):return var(f*8)+var(n)
def b(f,s):
 if isinstance(s,str):s=s.encode()
 return var(f*8+2)+var(len(s))+s
def kv(pkg,ids):return struct.pack('<I',1)+b'\0'+str(pkg).encode()+b'\0\0appids\0'+b''.join(b'\x02'+str(i).encode()+b'\0'+struct.pack('<I',x) for i,x in enumerate(ids))+b'\x08\x08\x08'
def appinfo(id,name='Test game',type='game',extra=''):return f'"appinfo" {{ "appid" "{id}" "common" {{ "name" "{name}" "type" "{type}" {extra} }} }}\0'.encode()
def kv_billing(pkg,ids,billing):return struct.pack('<I',1)+b'\0'+str(pkg).encode()+b'\0\x02billingtype\0'+struct.pack('<I',billing)+b'\0appids\0'+b''.join(b'\x02'+str(i).encode()+b'\0'+struct.pack('<I',x) for i,x in enumerate(ids))+b'\x08\x08\x08'
PLAYER=76561198000000001
def fixed(f,n):return var(f*8+1)+struct.pack('<Q',n)
def group(*members):return v(1,556677)+b(8,b''.join(b(2,fixed(1,m)) for m in members))
def shared(id,owner=PLAYER+1,reason=0,kind=1,extra=b''):
 return b(1,v(1,id)+fixed(2,owner)+b(6,'Łódź')+v(10,reason)+v(14,kind)+extra)
def family_requests(t,apps,roster=None,**kwargs):
 t.enqueue(151,v(1,PLAYER)+v(2,1),group(PLAYER,PLAYER+1,PLAYER+2) if roster is None else roster,method='FamilyGroups.GetFamilyGroupForUser#1')
 if apps is not None:t.enqueue(151,fixed(1,556677)+v(2,0)+v(3,1)+v(7,1)+fixed(8,PLAYER),apps,method='FamilyGroups.GetSharedLibraryApps#1',**kwargs)
OWNED_REQUEST=v(1,76561198000000001)+v(2,0)+v(3,1)+v(5,0)+v(6,1)   # steamid, no appinfo, played free games, no free sub, skip unvetted
BREAKDOWN=len(open(Path(__file__).resolve().parent.parent/'src/diagnostics.h').read().split('typedef enum {',1)[1].split('} diag_event',1)[0].split('DIAG_CATALOG_BREAKDOWN',1)[0].split('DIAG_'))-1
class Breakdown(C.Structure):_fields_=[('types',C.c_uint32*6),('sub0_only',C.c_uint32*3),('free_games',C.c_uint32),('free_only_games',C.c_uint32),('packages',C.c_uint32*3),('licenses',C.c_uint32*4),('os',C.c_uint32*3),('variant_a',C.c_uint32)]
class Classified(C.Structure):_fields_=[('source',C.c_int),('query',C.c_int),('list_size',C.c_uint32),('list_reported',C.c_uint32),('matched',C.c_uint32),('moved',C.c_uint32),('list_only',C.c_uint32),('games',C.c_uint32),('licensed',C.c_uint32)]
def product(ids,packages=False,tokens=None):return b''.join(b(1 if packages else 2,v(1,id)+(v(2,tokens[i]) if tokens and tokens[i] else b'')) for i,id in enumerate(ids))
class SteamCatalogTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();out=Path(cls.tmp.name)/'catalog.dylib'
  subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-dynamiclib','-I',str(ROOT/'src'),*[str(ROOT/p) for p in ['tests/steam_catalog_fake.c','src/steam_catalog.c','src/steam_family.c','src/steam_vdf.c','src/steam_wire.c','src/steam_artwork.c','src/memory_budget.c']],'-o',str(out)],check=True)
  cls.lib=C.CDLL(str(out));l=cls.lib;l.test_session.restype=C.c_void_p;l.test_licenses.argtypes=[C.POINTER(C.c_uint32),C.POINTER(C.c_uint64),C.c_size_t];l.test_enqueue.argtypes=[C.c_uint,C.c_void_p,C.c_size_t,C.c_char_p,C.c_void_p,C.c_size_t,C.c_int,C.c_int,C.c_int,C.c_int];l.steam_native_catalog.argtypes=[C.c_void_p,C.POINTER(Snapshot)];l.test_release.argtypes=[C.POINTER(Snapshot)];l.memory_stats.argtypes=[C.POINTER(Stats)];l.steam_vdf_app.argtypes=[Slice,C.POINTER(App),C.c_void_p];l.steam_kv_package.argtypes=[Slice,C.c_uint32,C.POINTER(C.c_uint32),C.c_size_t,C.POINTER(C.c_size_t)];l.steam_artwork_lookup.argtypes=[C.c_char_p,C.c_uint32,C.c_void_p]
 @classmethod
 def tearDownClass(cls):cls.lib.test_reset();cls.tmp.cleanup()
 def setUp(self):self.lib.test_reset();self.s=Snapshot()
 def tearDown(self):
  self.lib.test_release(C.byref(self.s));self.lib.test_reset();stats=Stats();self.lib.memory_stats(C.byref(stats));self.assertEqual(stats.current,0)
 def enqueue(self,kind,request,reply,result=1,rc=0,more=0,mutation=0,method=None):self.lib.test_enqueue(kind,request,len(request),method.encode() if method else None,reply,len(reply),result,rc,more,mutation)
 def licenses(self,ids=(10,),tokens=(123,)):self.lib.test_licenses((C.c_uint32*len(ids))(*ids),(C.c_uint64*len(tokens))(*tokens),len(ids))
 def package(self,ids=(20,30,40),buffer=None,more=0,mutation=0):self.enqueue(8903,product([10],True,[123]),b(3,v(1,10)+b(5,kv(10,ids) if buffer is None else buffer))+v(6,more),more=more,mutation=mutation)
 def tokens(self,ids=(20,30,40)):self.enqueue(8905,b''.join(v(2,id) for id in ids),b''.join(b(3,v(1,id)+v(2,456)) for id in ids))
 def metadata(self,ids=(20,30,40),names=('Ładna Gra','DLC','No time'),types=('game','dlc','game'),more=0):self.enqueue(8903,product(ids,tokens=[456]*len(ids)),b''.join(b(1,v(1,id)+b(5,appinfo(id,n,t))) for id,n,t in zip(ids,names,types))+v(6,more),more=more)
 def times(self,reply=None,rc=0,owned=None,owned_result=None,owned_rc=0):
  self.enqueue(151,v(1,0),reply if reply is not None else b(1,v(1,20)+v(4,0))+b(1,v(1,30)+v(4,109)),rc=rc,method='Player.ClientGetLastPlayedTimes#1')
  if not rc:self.owned(owned,owned_result,owned_rc)   # a broken stream skips the owned-games query
 def owned(self,ids=None,result=None,rc=0,count=None):
  reply=b'' if ids is None else (v(1,len(ids) if count is None else count)+b''.join(b(2,v(1,i)+v(4,5)) for i in ids))
  self.enqueue(151,OWNED_REQUEST,reply,result=result if result is not None else 1 if ids is not None else 2,rc=rc,method='Player.GetOwnedGames#1')
 def run_catalog(self):return self.lib.steam_native_catalog(self.lib.test_session(),C.byref(self.s))
 def family_setup(self,foreign=True):
  self.lib.test_reset();self.licenses();self.package();self.tokens();self.metadata()
  self.times(b(1,v(1,15)+v(4,17)),owned=[20,40])
  self.lib.test_foreign.argtypes=[C.c_uint32,C.c_uint32,C.c_uint64]
  if foreign:self.lib.test_foreign(PLAYER+1,11,4321)
 def test_family_intersection_own_wins_exclusions_and_unknown_reasons(self):
  self.family_setup();self.lib.test_foreign(PLAYER+2,11,9876)
  family_requests(self,b''.join([shared(15),shared(20),shared(17,reason=3),shared(18,reason=999),shared(19,kind=4),
                                 shared(21,reason=1),shared(44,kind=32),shared(45,owner=PLAYER+2),shared(46,owner=PLAYER),
                                 b(1,v(1,50)+b(2,struct.pack('<Q',PLAYER+1))+v(13,999)),shared(51,reason=4)]))
  for key,ids in [(4321,[15,17,18,19,20,21,44,45,46,50,51,52]),(9876,[20])]:
   self.enqueue(8903,product([11],True,[key]),b(3,v(1,11)+b(5,kv_billing(11,ids,1))))
  self.assertEqual(self.run_catalog(),0);self.assertEqual(self.lib.test_remaining(),0)
  rows=self.s.apps[:self.s.count]
  self.assertEqual([(a.appid,a.entitlement,a.minutes) for a in rows],[(15,3,17),(20,0,0),(30,0,0),(40,0,0),(50,3,0)])
  self.assertEqual(rows[0].name.decode(),'Łódź');self.assertEqual(rows[1].name.decode(),'Ładna Gra')
  self.assertEqual((self.s.packages,self.s.counts[0],self.s.counts[1],self.s.missing),(1,4,1,1))
  d=self.breakdown();self.assertEqual([d[i] for i in [31,70,71,72,73,74,75,76,77,79]],[2,0,11,5,2,2,2,5,1,1])
  self.assertFalse(any(x in [556677,4321,9876,PLAYER,PLAYER+1,PLAYER&0xffffffff] for event in self.diag() for x in event))
 def test_personal_sub_zero_free_demo_tool_and_other_stay_personal(self):
  self.lib.test_foreign.argtypes=[C.c_uint32,C.c_uint32,C.c_uint64]
  self.licenses([0,10],[0,123]);self.lib.test_foreign(PLAYER+1,11,4321)
  self.enqueue(8903,product([0,10],True,[0,123]),b(3,v(1,0)+b(5,kv(0,[20,21,22])))+b(3,v(1,10)+b(5,kv_billing(10,[23],12))))
  ids=[20,21,22,23];self.tokens(ids);self.metadata(ids,['App']*4,['game','tool','demo','game'])
  self.times(b'',owned=[]);family_requests(self,b''.join(map(shared,ids)))
  self.enqueue(8903,product([11],True,[4321]),b(3,v(1,11)+b(5,kv(11,ids))))
  self.assertEqual(self.run_catalog(),0)
  self.assertEqual([(a.appid,a.type,a.entitlement) for a in self.s.apps[:self.s.count]],[(20,4,0),(21,2,0),(22,3,0),(23,0,0)])
  self.assertEqual((self.breakdown()[74],self.lib.test_remaining()),(4,0))
 def test_slow_family_and_bounded_timeout(self):
  for delay in [5000,20001]:
   self.family_setup()
   self.enqueue(151,v(1,PLAYER)+v(2,1),group(PLAYER,PLAYER+1),method='FamilyGroups.GetFamilyGroupForUser#1')
   self.lib.test_delay(2000)
   self.enqueue(151,fixed(1,556677)+v(2,0)+v(3,1)+v(7,1)+fixed(8,PLAYER),shared(15),method='FamilyGroups.GetSharedLibraryApps#1')
   self.lib.test_delay(delay)
   if delay==5000:
    self.enqueue(8903,product([11],True,[4321]),b(3,v(1,11)+b(5,kv(11,[15]))))
    self.lib.test_delay(5000)
   self.assertEqual(self.run_catalog(),0)
   limits=[10000,20000]+([15000] if delay==5000 else [])
   self.assertEqual([self.lib.test_limit(i) for i in range(len(limits),0,-1)],limits)
   self.assertEqual([a.appid for a in self.s.apps[:self.s.count]],([15] if delay==5000 else [])+[20,30,40])
   self.assertEqual((self.s.family_unavailable,self.lib.test_interrupts()),(0,0) if delay==5000 else (1,1))
   self.lib.test_release(C.byref(self.s))
 def test_family_deadline_includes_group_apps_and_all_packages(self):
  self.family_setup()
  for i in range(12,204):self.lib.test_foreign(PLAYER+1,i,4321)
  family_requests(self,shared(15));self.lib.test_delay(18000)
  for start in range(11,204,64):
   ids=list(range(start,min(204,start+64)))
   self.enqueue(8903,product(ids,True,[4321]*len(ids)),b''.join(v(4,i) for i in ids));self.lib.test_delay(14000)
  self.assertEqual(self.run_catalog(),0)
  self.assertEqual((self.s.count,self.s.family_unavailable,self.lib.test_interrupts()),(3,1,1))
  self.assertTrue(13900<self.lib.test_limit(2)<14000)
  self.assertEqual(self.lib.test_remaining(),1)
 def test_family_cancellation_stops_before_pics(self):
  self.family_setup();family_requests(self,shared(15),mutation=2)
  self.enqueue(8903,product([11],True,[4321]),v(4,11))
  self.assertEqual((self.run_catalog(),self.lib.test_remaining()),(-2,1))
 def test_family_odd_apps_and_packages_do_not_grant_or_poison_neighbours(self):
  self.family_setup()
  for i in range(12,16):self.lib.test_foreign(PLAYER+1,i,4321)
  odd=[shared(1)*2,shared(2,extra=v(10,0)),shared(3,extra=fixed(2,PLAYER+1)),shared(4,extra=b(2,b'bad')),
       b(1,v(1,5)+v(2,PLAYER+1)),b(1,v(1,0)),shared(6,owner=PLAYER+8),b(1,v(1,7)),shared(8)+shared(8,reason=3)]
  family_requests(self,fixed(2,PLAYER+8)+b''.join(odd)+shared(15)+shared(16))
  reply=v(4,11)+b(3,v(1,12)+v(3,1))+b(3,v(1,13)+b(5,kv(13,[16])[:-1]))+b(3,v(1,14))+b(3,v(1,15)+b(5,kv(15,range(1,16))))
  self.enqueue(8903,product(range(11,16),True,[4321]*5),reply)
  self.assertEqual(self.run_catalog(),0)
  self.assertEqual([a.appid for a in self.s.apps[:self.s.count]],[15,20,30,40])
  self.assertEqual([self.breakdown()[i] for i in [70,77,81,82]],[0,1,11,4])
 def test_family_definitive_empty_no_family_or_no_licences(self):
  for apps,roster,foreign,status in [(b'',None,True,0),(shared(15),None,False,2),(None,v(2,1),True,1),(shared(15,reason=77),None,True,0)]:
   self.family_setup(foreign);family_requests(self,apps,roster)
   self.assertEqual(self.run_catalog(),0);self.assertEqual((self.s.count,self.s.family_unavailable,self.breakdown()[70]),(3,0,status))
   self.lib.test_release(C.byref(self.s))
 def test_family_group_and_app_failures_retain_cache_and_complete_personal_catalog(self):
  for apps,roster,options in [(None,b'',{}),(None,v(1,3)+v(2,1),{}),(None,group(*range(PLAYER,PLAYER+7)),{}),
      (None,group(PLAYER,PLAYER),{}),(None,group(PLAYER+1),{}),(None,bytes([8,128]),{}),(None,b'X'*65537,{}),
      (b'',None,dict(rc=-5)),(b'',None,dict(result=15)),(shared(1)[:-1],None,{}),(b(1,v(1,9)+bytes([16,128])),None,{}),
      (b''.join(shared(i+1) for i in range(20001)),None,{}),(b'X'*(8*1024*1024+1),None,{})]:
   self.family_setup();family_requests(self,apps,roster,**options)
   self.assertEqual(self.run_catalog(),0);self.assertEqual((self.s.family_unavailable,self.s.count,self.s.apps[0].appid),(1,3,20))
   self.assertIn(self.breakdown()[70],(4,5,6));self.lib.test_release(C.byref(self.s))
 def test_family_package_errors_and_free_billing_are_isolated(self):
  for data,unavailable in [(kv(11,[15])[:-4],0),(kv_billing(11,[15],12),0),(kv_billing(11,[15],0),0),(kv(11,[17]),0)]:
   self.family_setup();family_requests(self,shared(15))
   self.enqueue(8903,product([11],True,[4321]),b(3,v(1,11)+b(5,data)))
   self.assertEqual(self.run_catalog(),0);self.assertEqual((self.s.count,self.s.family_unavailable),(3,unavailable))
   self.lib.test_release(C.byref(self.s))
 def test_failed_package_scan_cannot_restore_an_explicit_exclusion(self):
  self.family_setup();family_requests(self,shared(15)+shared(18,reason=6))
  self.enqueue(8903,product([11],True,[4321]),b'',rc=-5)
  self.assertEqual(self.run_catalog(),0);self.assertEqual(self.s.family_unavailable,1)
  self.assertEqual(self.s.family_allowed[:self.s.family_allowed_count],[15])
 def test_family_generation_change_cancels_and_does_not_publish_mixed_data(self):
  self.family_setup();family_requests(self,shared(15),mutation=1)
  self.assertLess(self.run_catalog(),0);self.assertFalse(self.s.apps)
 def test_complete_catalog_exact_requests_utf8_explicit_zero_missing_and_owner_bound_artwork(self):
  self.licenses();self.package(ids=(40,20,30,20));self.tokens();self.metadata();self.times();self.assertEqual(self.run_catalog(),0);self.assertEqual(self.lib.test_remaining(),0);s=self.s
  self.assertEqual((s.count,s.packages,list(s.counts),s.missing),(3,1,[2,1,0,0,0,0],0));self.assertEqual(list(s.time_counts),[2,1,1]);self.assertEqual([(s.apps[i].appid,s.apps[i].has_time,s.apps[i].minutes) for i in range(3)],[(20,1,0),(30,1,109),(40,0,0)]);self.assertEqual(s.apps[0].name.decode(),'Ładna Gra');self.assertGreater(s.sync,0);self.assertEqual(s.sync,s.updated);self.assertEqual(s.time_sync,s.sync)
  path=C.create_string_buffer(129);self.assertEqual(self.lib.steam_artwork_lookup(b'76561198000000001',20,path),1);self.assertEqual(path.value,b'library_600x900.jpg');self.assertEqual(self.lib.steam_artwork_lookup(b'76561198000000002',20,path),0);self.assertEqual(self.lib.steam_artwork_lookup(b'76561198000000001',99,path),0)
 def test_catalog_timing_is_aggregate_and_the_total_requires_a_complete_snapshot(self):
  self.licenses();self.package();self.tokens();self.metadata();self.times()
  self.assertEqual(self.run_catalog(),0)
  timing=[(r,e) for ev,r,e in self.diag() if ev==self.lib.test_steam_result_event() and 370<=r<=376]
  self.assertEqual(timing[:-1],[(370,0)]+[(phase,7) for phase in range(371,376)])
  self.assertEqual(timing[-1][0],376)
  self.assertGreaterEqual(timing[-1][1],sum(ms for _,ms in timing[:-1]))
  self.lib.test_release(C.byref(self.s));self.lib.test_reset()
  self.licenses();self.package()
  self.assertLess(self.run_catalog(),0)
  self.assertEqual([r for ev,r,e in self.diag() if ev==self.lib.test_steam_result_event() and 370<=r<=376],[370,371])
 def test_multipart_metadata_does_not_complete_early(self):
  self.licenses();self.package();self.tokens();request=product([20,30,40],tokens=[456]*3)
  self.enqueue(8903,request,b(1,v(1,20)+b(5,appinfo(20)))+v(6,1),more=1)
  self.enqueue(8903,request,b(1,v(1,30)+b(5,appinfo(30)))+b(1,v(1,40)+b(5,appinfo(40)))+v(6,0));self.times();self.assertEqual(self.run_catalog(),0);self.assertEqual(self.s.count,3)
 def test_multipart_omitted_pending_flag_still_waits_for_all_requested_products(self):
  self.licenses();self.package();self.tokens();request=product([20,30,40],tokens=[456]*3)
  for id in [20,30,40]:self.enqueue(8903,request,b(1,v(1,id)+b(5,appinfo(id))))
  self.times();self.assertEqual(self.run_catalog(),0);self.assertEqual(self.s.count,3);self.assertEqual(self.lib.test_remaining(),0)
 def test_64_product_batches_split_at_65_and_accept_multipart_without_pending(self):
  packages=list(range(1,66));ids=list(range(20,85));tokens=[1000+p for p in packages];self.licenses(packages,tokens)
  for start in range(0,len(packages),64):
   group=packages[start:start+64];request=product(group,True,tokens[start:start+64])
   for offset,p in enumerate(group):self.enqueue(8903,request,b(3,v(1,p)+b(5,kv(p,[ids[start+offset]]))))
  for start in range(0,len(ids),64):
   group=ids[start:start+64];self.tokens(group);self.metadata(group,['Test game']*len(group),['game']*len(group))
  self.times(reply=b'');self.assertEqual(self.run_catalog(),0);self.assertEqual(self.lib.test_remaining(),0)
  self.assertEqual((self.s.count,self.s.packages,list(self.s.counts),list(self.s.time_counts)),(65,65,[65,0,0,0,0,0],[0,0,65]))
  self.assertEqual([self.s.apps[i].appid for i in range(65)],ids)
 def test_progress_steps_and_counts_for_the_steam_account_screen(self):
  """docs/STEAM_LIBRARY_SYNC.md: connect, licences per 64-package batch, apps per 64-app batch, playtime, owned games - counts only."""
  packages=list(range(1,66));ids=list(range(20,85));tokens=[1000+p for p in packages];self.licenses(packages,tokens)
  for start in range(0,len(packages),64):
   group=packages[start:start+64];request=product(group,True,tokens[start:start+64])
   for offset,p in enumerate(group):self.enqueue(8903,request,b(3,v(1,p)+b(5,kv(p,[ids[start+offset]]))))
  for start in range(0,len(ids),64):
   group=ids[start:start+64];self.tokens(group);self.metadata(group,['Test game']*len(group),['game']*len(group))
  self.times(reply=b'');self.lib.test_progress(1);self.assertEqual(self.run_catalog(),0)
  events=[]
  for i in range(self.lib.test_progress_count()):out=(C.c_uint*3)();self.lib.test_progress_event(i,out);events.append(tuple(out))
  self.assertEqual(events,[(1,0,0),(2,0,65),(2,64,65),(3,0,65),(3,64,65),(4,0,0),(5,0,0)])
  self.lib.test_progress(0)
 def test_missing_duplicate_wrong_or_unannounced_app_response_rejects_transaction(self):
  for reply in [b(1,v(1,20)+b(5,appinfo(20))),b(1,v(1,20)+b(5,appinfo(20)))*2,b(1,v(1,99)+b(5,appinfo(99))),b(1,v(1,20)+b(5,appinfo(999)))]:
   with self.subTest(reply=reply):
    self.lib.test_reset();self.licenses();self.package();self.tokens();self.enqueue(8903,product([20,30,40],tokens=[456]*3),reply);self.s.count=777;self.assertLess(self.run_catalog(),0);self.assertEqual(self.s.count,777);self.assertFalse(self.s.apps)
 def test_changed_licenses_cancel_snapshot(self):
  self.licenses();self.package(mutation=1);self.s.count=777;self.assertLess(self.run_catalog(),0);self.assertEqual(self.s.count,777)
 def test_unknown_package_is_not_misrepresented_as_empty_owned_library(self):
  self.licenses();self.enqueue(8903,product([10],True,[123]),v(4,10));self.assertLess(self.run_catalog(),0);self.assertFalse(self.s.apps)
 def test_explicit_unknown_app_remains_visible_with_unknown_type_and_missing_name(self):
  self.licenses();self.package(ids=(20,));self.tokens(ids=(20,));self.enqueue(8903,product([20],tokens=[456]),b(2,var(20)));self.times(reply=b'');self.assertEqual(self.run_catalog(),0);self.assertEqual((self.s.count,self.s.missing,self.s.apps[0].type),(1,1,5));self.assertEqual(list(self.s.time_counts),[0,0,1])
 def test_time_failure_or_malformed_time_keeps_metadata_but_clears_all_minutes(self):
  for reply,rc in [(b'',-5),(b(1,v(1,20)+v(4,109))*2,0),(b(1,v(1,20)+v(4,109))+b(1,v(1,30)+v(4,2**64-1)),0)]:
   with self.subTest(rc=rc,reply=reply):
    self.lib.test_reset();self.licenses();self.package();self.tokens();self.metadata();self.times(reply,rc);self.assertEqual(self.run_catalog(),0);self.assertEqual(self.s.time_ready,0);self.assertEqual(list(self.s.time_counts),[0,0,3]);self.assertTrue(all(self.s.apps[i].has_time==0 for i in range(3)));self.lib.test_release(C.byref(self.s))
 def test_time_transport_failure_keeps_catalog_but_never_reuses_the_CM_stream(self):
  for rc,interrupted in [(-5,1),(-1,1),(0,0)]:
   with self.subTest(rc=rc):
    self.lib.test_reset();self.licenses();self.package();self.tokens();self.metadata();self.times(b'' if rc else None,rc);self.assertEqual(self.run_catalog(),0);self.assertEqual(self.s.count,3);self.assertEqual(self.lib.test_interrupts(),interrupted);self.lib.test_release(C.byref(self.s))
  self.lib.test_reset();self.licenses();self.package();self.tokens();self.metadata();self.enqueue(151,v(1,0),b'',result=2,method='Player.ClientGetLastPlayedTimes#1');self.owned(result=2);self.assertEqual(self.run_catalog(),0);self.assertEqual(self.s.time_ready,0);self.assertEqual(self.lib.test_interrupts(),0)
 def test_playtime_since_reads_only_recent_games_validates_and_interrupts_on_transport_failure(self):
  """B3: Player.ClientGetLastPlayedTimes#1 with min_last_played (field 1) after a session; field 4 = minutes."""
  class Pt(C.Structure):_fields_=[('appid',C.c_uint32),('minutes',C.c_uint32)]
  l=self.lib;l.steam_native_playtime_since.argtypes=[C.c_void_p,C.c_uint32,C.POINTER(Pt),C.c_size_t,C.POINTER(C.c_size_t)]
  since=1761700000;method='Player.ClientGetLastPlayedTimes#1'
  def read(reply,result=1,rc=0,capacity=64):
   l.test_reset();self.enqueue(151,v(1,since),reply,result=result,rc=rc,method=method);out=(Pt*capacity)();n=C.c_size_t(99)
   r=l.steam_native_playtime_since(l.test_session(),since,out,capacity,C.byref(n));self.assertEqual(l.test_remaining(),0);return r,[(out[i].appid,out[i].minutes) for i in range(n.value)]
  self.assertEqual(read(b(1,v(1,220)+v(2,since+600)+v(4,125))),(0,[(220,125)]))
  self.assertEqual(read(b(1,v(1,220)+v(4,0))+b(1,v(1,30)+v(2,5))+b(1,v(1,40)+v(4,9))),(0,[(220,0),(40,9)]))   # no field 4: no data (skipped)
  self.assertEqual(read(b''),(0,[]))
  self.assertEqual(read(b''.join(b(1,v(1,i)+v(4,i)) for i in range(1,70)),capacity=64)[1],[(i,i) for i in range(1,65)])   # over capacity: skipped
  for reply in [b(1,v(1,220)+v(4,1))*2,b(1,v(1,0)+v(4,1)),b(1,v(1,2**31)+v(4,1)),b(1,v(1,220)+v(4,2**31)),b(1,v(4,1)),b'\x0a\x05\x08']:
   with self.subTest(reply=reply):self.assertEqual(read(reply),(-6,[]));self.assertEqual(l.test_interrupts(),0)
  self.assertEqual(read(b'',result=2)[0],-1);self.assertEqual(l.test_interrupts(),0)
  self.assertEqual(read(b'',rc=-5)[0],-5);self.assertEqual(l.test_interrupts(),1)   # transport failure: never reuse the CM stream
  l.test_reset();l.test_session_state(7);out=(Pt*4)();n=C.c_size_t(0)
  self.assertEqual(l.steam_native_playtime_since(l.test_session(),since,out,4,C.byref(n)),-6);self.assertEqual(l.test_remaining(),0)   # offline: no request
 def test_no_licenses_is_a_verified_empty_library(self):
  self.licenses((),());self.times(reply=b'');self.assertEqual(self.run_catalog(),0);self.assertEqual((self.s.count,self.s.packages,self.s.time_ready),(0,0,1));self.assertEqual(self.lib.test_remaining(),0)
 def parse(self,data,id=20):
  buf=C.create_string_buffer(data);app=App(appid=id);path=C.create_string_buffer(129);rc=self.lib.steam_vdf_app(Slice(C.cast(buf,C.c_void_p),len(data)),C.byref(app),path);return rc,app,path.value
 def test_vdf_names_types_assets_comments_and_utf8_boundary(self):
  rc,app,path=self.parse(appinfo(20,'  Hello\\n  świecie  ','DedicatedServer','"library_assets_full" { "library_capsule" { "image" { "english" "'+'a'*40+'/cover.jpg" } } } //comment\n'))
  self.assertEqual(rc,0);self.assertEqual(app.name.decode(),'Hello świecie');self.assertEqual((app.type,app.source),(2,b'dedicatedserver'));self.assertEqual(path,b'a'*40+b'/cover.jpg')
  rc,app,_=self.parse(appinfo(20,'a'*255+'łą'));self.assertEqual(rc,0);self.assertEqual(app.name.decode(),'a'*255)
 def test_vdf_rejects_truncation_duplicate_identity_invalid_utf8_and_path_escape(self):
  for data in [appinfo(999),b'"appinfo" {',b'"appinfo" {"common" {"name" "a" "name" "b"}}',b'"appinfo" {"common" {"name" "\xc0\xaf"}}',b'"appinfo" {} "appinfo" {}']:
   self.assertEqual(self.parse(data)[0],-1)
  rc,_,path=self.parse(appinfo(20,extra='"library_assets_full" {"library_capsule" {"image" {"english" "../../private.png"}}}'));self.assertEqual(rc,0);self.assertEqual(path,b'library_600x900.jpg')
 def test_binary_kv_truncated_deep_wrong_root_and_capacity_fail(self):
  for data,pkg,cap in [(kv(10,[20])[:-3],10,10),(kv(10,[20]),99,10),(kv(10,[20,30]),10,1),(b'\0x\0'*34+b'\x08'*35,10,10)]:
   buf=C.create_string_buffer(data);ids=(C.c_uint32*10)();count=C.c_size_t(777);self.assertEqual(self.lib.steam_kv_package(Slice(C.cast(buf,C.c_void_p),len(data)),pkg,ids,cap,C.byref(count)),-1);self.assertEqual(count.value,777)
 # catalog.breakdown (docs/research/STEAM_GAME_COUNT.md sections 6-7): counts only, variant B with fallbacks.
 GAMES=list(range(100,151))   # 51 games: 100-102 only in package 0, the rest in package 10 (paid)
 DEMO=200
 def bsetup(self):
  l=self.lib;l.test_diag_count.restype=C.c_uint;l.test_diag.argtypes=[C.c_uint,C.POINTER(C.c_int*3)];l.test_license_stats.argtypes=[C.c_uint32]*4
  l.steam_catalog_breakdown.argtypes=[C.POINTER(App),C.c_char_p,C.c_char_p,C.c_size_t,C.POINTER(C.c_uint32*3),C.POINTER(C.c_uint32*4),C.POINTER(Breakdown)]
  l.steam_catalog_classify.argtypes=[C.POINTER(App),C.c_char_p,C.c_size_t,C.POINTER(C.c_uint32),C.c_size_t,C.c_int,C.POINTER(Classified)]
 def diag(self):
  self.bsetup();out=[];x=(C.c_int*3)()
  for i in range(self.lib.test_diag_count()):self.lib.test_diag(i,C.byref(x));out.append(tuple(x))
  return out
 def breakdown(self):return {r:e for ev,r,e in self.diag() if ev==BREAKDOWN}
 def synthetic(self,owned=None,owned_result=None,owned_rc=0):
  """Licenses 0 (free sub, NoCost) and 10 (paid); 51 games, 1 demo, 1 DLC, 1 tool with oslist variants."""
  self.bsetup();pkg0=self.GAMES[:3];pkg10=self.GAMES[3:]+[self.DEMO,300,400];ids=sorted(pkg0+pkg10)
  self.licenses((0,7001),(0,123));self.lib.test_license_stats(2,1,1,3)
  self.enqueue(8903,product([0,7001],True,[0,123]),b(3,v(1,0)+b(5,kv_billing(0,pkg0,0)))+b(3,v(1,7001)+b(5,kv_billing(7001,pkg10,1))))
  types={self.DEMO:'demo',300:'dlc',400:'tool'};osl=lambda i:'' if i==149 else '"oslist" "macos,linux"' if i==150 else '"oslist" "windows,macos"'
  for start in range(0,len(ids),64):
   group=ids[start:start+64];self.tokens(group)
   self.enqueue(8903,product(group,tokens=[456]*len(group)),b''.join(b(1,v(1,i)+b(5,appinfo(i,'Gra %d'%i,types.get(i,'game'),osl(i)))) for i in group))
  self.times(reply=b'',owned=owned,owned_result=owned_result,owned_rc=owned_rc);self.assertEqual(self.run_catalog(),0);self.assertEqual(self.lib.test_remaining(),0)
  return {self.s.apps[i].appid:self.s.apps[i].type for i in range(self.s.count)}
 def assert_no_identifiers(self):
  ids=set(self.GAMES)|{self.DEMO,300,400,999,7001,123,456,76561198000000001&0x7fffffff}
  for ev,r,e in self.diag():
   if ev==BREAKDOWN:self.assertIn(r,{1,2,3,4,5,6,10,11,12,20,21,22,23,24,30,31,32,33,40,41,42,50,*range(60,69),*range(70,84)});self.assertNotIn(e,ids);self.assertLessEqual(e,20000)
 def test_breakdown_counts_types_free_sub_billing_licenses_and_oslist(self):
  self.synthetic();d=self.breakdown()
  self.assertEqual([d[c] for c in (1,2,3,4,5,6)],[51,1,1,1,0,0])           # raw PICS types: game, dlc, tool, demo, other, unknown
  self.assertEqual((d[10],d[11],d[12]),(3,0,3))                           # games/demos/apps only from package 0
  self.assertEqual((d[20],d[21]),(0,3));self.assertEqual((d[22],d[23],d[24]),(1,1,0))   # free-package games; packages free/paid/none
  self.assertEqual([d[c] for c in (30,31,32,33)],[2,1,1,3])
  self.assertEqual((d[40],d[41],d[42]),(49,1,1))                          # games with windows / without / no oslist
  self.assertEqual(d[50],49);self.assert_no_identifiers()
 def test_variant_b_list_plus_licensed_games_outside_package_0(self):
  # PS5 2026-10-30: GetOwnedGames listed 46 of the 49 games on the account page; the 3 missing ones are licensed
  # (package other than 0) and count as games, like Playden; games only from package 0 and absent from the list move.
  listed=[g for g in self.GAMES[3:] if g not in (147,148,149)]+[self.DEMO,999]   # 45 games + demo + one app we do not own
  types=self.synthetic(owned=listed);d=self.breakdown();self.assertEqual((d[60],d[61]),(0,0))
  self.assertEqual(sum(t==0 for t in types.values()),49);self.assertEqual(self.s.counts[0],49)
  self.assertEqual([types[g] for g in (147,148,149)],[0,0,0]);self.assertEqual([types[g] for g in self.GAMES[:3]],[4,4,4])
  self.assertEqual(types[self.DEMO],0);self.assertEqual((types[300],types[400]),(1,2))
  self.assertEqual([d[c] for c in range(60,69)],[0,0,47,47,46,3,1,49,3]);self.assert_no_identifiers()
  self.assertEqual(self.s.apps[[self.s.apps[i].appid for i in range(self.s.count)].index(self.GAMES[0])].source,b'game')   # source type stays
 def test_failed_query_falls_back_to_variant_a_without_package_0_only_games(self):
  for result,rc,query in [(2,0,1),(1,-5,2)]:
   with self.subTest(result=result,rc=rc):
    self.lib.test_reset();self.lib.test_release(C.byref(self.s));types=self.synthetic(owned=None if rc==0 else [],owned_result=result,owned_rc=rc);d=self.breakdown()
    self.assertEqual([types[g] for g in self.GAMES[:3]],[4,4,4]);self.assertEqual(types[self.DEMO],0);self.assertEqual(self.s.counts[0],49)
    self.assertEqual((d[60],d[61],d[62],d[64],d[65],d[67]),(2,query,0,49,3,49));self.assertEqual(self.lib.test_interrupts(),1 if rc else 0)
 def test_malformed_list_is_rejected_as_a_whole(self):
  for reply in [b(2,v(1,100))*2,b(2,v(1,0)),b(2,v(4,5)),v(1,20001)]:
   with self.subTest(reply=reply):
    self.lib.test_reset();self.lib.test_release(C.byref(self.s));self.licenses();self.package(ids=(20,));self.tokens(ids=(20,));self.metadata(ids=(20,),names=('A',),types=('game',))
    self.enqueue(151,v(1,0),b'',method='Player.ClientGetLastPlayedTimes#1');self.enqueue(151,OWNED_REQUEST,reply,method='Player.GetOwnedGames#1')
    self.assertEqual(self.run_catalog(),0);d=self.breakdown();self.assertEqual((d[60],d[61]),(2,3));self.assertEqual(self.s.apps[0].type,0)
 def test_list_from_memory_of_the_same_sign_in_is_used_when_the_query_fails(self):
  listed=[g for g in self.GAMES if g not in (147,148,149)]+[self.DEMO]   # 147-149: licensed outside package 0, kept anyway
  self.synthetic(owned=listed);self.lib.test_release(C.byref(self.s))
  types=self.synthetic(owned=None);d=self.breakdown()   # same session (no test_reset): the earlier list is reused
  self.assertEqual(d[60],1);self.assertEqual(d[61],1);self.assertEqual([types[g] for g in (147,148,149)],[0,0,0]);self.assertEqual(d[68],3)
  self.assertEqual([types[g] for g in self.GAMES[:3]],[0,0,0]);self.assertEqual(self.s.counts[0],52)   # package 0 games on the list stay
 def test_pure_classification_and_breakdown(self):
  self.bsetup();apps=(App*5)(*[App(appid=i,type=t) for i,t in [(1,0),(2,0),(3,3),(4,3),(5,1)]]);origin=bytes([1,2,1,3,2]);out=Classified()
  self.lib.steam_catalog_classify(apps,origin,5,None,0,2,C.byref(out))
  self.assertEqual([a.type for a in apps],[4,0,3,0,1]);self.assertEqual((out.matched,out.moved,out.games,out.list_size),(2,2,2,0))
  apps=(App*5)(*[App(appid=i,type=t) for i,t in [(1,0),(2,0),(3,3),(4,3),(5,1)]]);lst=(C.c_uint32*3)(1,3,9)
  self.lib.steam_catalog_classify(apps,origin,5,lst,3,0,C.byref(out))
  self.assertEqual([a.type for a in apps],[0,0,0,0,1]);self.assertEqual((out.matched,out.licensed,out.moved,out.list_only,out.games),(2,2,0,1,4))
  apps=(App*2)(*[App(appid=i,type=0) for i in (1,2)]);self.lib.steam_catalog_classify(apps,bytes([1,1]),2,lst,3,0,C.byref(out))
  self.assertEqual([a.type for a in apps],[0,4]);self.assertEqual((out.matched,out.licensed,out.moved),(1,0,1))   # package 0 only, not listed
  apps=(App*3)(*[App(appid=i,type=t) for i,t in [(1,0),(2,3),(3,7)]]);bd=Breakdown()
  self.lib.steam_catalog_breakdown(apps,bytes([1,1,8]),bytes([1,255,0]),3,(C.c_uint32*3)(1,2,3),(C.c_uint32*4)(4,5,6,7),C.byref(bd))
  self.assertEqual(list(bd.types),[1,0,0,1,0,1]);self.assertEqual(list(bd.sub0_only),[1,1,2]);self.assertEqual(list(bd.os),[1,0,0]);self.assertEqual(bd.variant_a,0);self.assertEqual(list(bd.licenses),[4,5,6,7])
if __name__=='__main__':unittest.main()
