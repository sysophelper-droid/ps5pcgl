import ctypes as C
from pathlib import Path
import random
import subprocess
import tempfile
import threading
import unittest
from test_library_sort import App
ROOT=Path(__file__).resolve().parent.parent
class Stats(C.Structure):_fields_=[(n,C.c_uint64) for n in ['current','peak','allocations','rejections']]
class LibraryIndexTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();p=Path(cls.tmp.name)/'index.dylib'
  subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-dynamiclib','-I',str(ROOT/'src'),*[str(ROOT/'src'/n) for n in ['library_index.c','memory_budget.c','library_search.c','library_sort.c','i18n.c', 'i18n_plural.c']],'-o',str(p)],check=True)
  cls.lib=C.CDLL(str(p),use_errno=True);l=cls.lib
  l.library_index_build.argtypes=[C.POINTER(App),C.c_uint32];l.library_index_build.restype=C.c_void_p
  l.library_index_destroy.argtypes=[C.c_void_p];l.library_index_select.argtypes=[C.c_void_p,C.c_char_p,C.c_int,C.c_int]
  l.library_index_count.argtypes=[C.c_void_p];l.library_index_page.argtypes=[C.c_void_p,C.c_uint32,C.POINTER(App)];l.library_index_find.argtypes=[C.c_void_p,C.c_uint32]
  l.library_index_window.argtypes=[C.c_void_p,C.c_uint32,C.c_uint32,C.POINTER(App)];l.library_index_window.restype=C.c_uint32
  l.library_index_bytes.argtypes=[C.c_void_p];l.library_index_bytes.restype=C.c_size_t
  l.memory_stats.argtypes=[C.POINTER(Stats)];l.memory_alloc.argtypes=[C.c_size_t];l.memory_alloc.restype=C.c_void_p;l.memory_free.argtypes=[C.c_void_p]
  l.memory_realloc.argtypes=[C.c_void_p,C.c_size_t];l.memory_realloc.restype=C.c_void_p;l.memory_calloc.argtypes=[C.c_size_t,C.c_size_t];l.memory_calloc.restype=C.c_void_p
 @classmethod
 def tearDownClass(cls):cls.tmp.cleanup()
 def stats(self):s=Stats();self.lib.memory_stats(C.byref(s));return s
 def tearDown(self):self.assertEqual(self.stats().current,0)
 def dataset(self,n):
  rng=random.Random(30);return (App*n)(*[App(i+1,i%6,i%3!=0,i*61,((('a'*230) if i%11==0 else rng.choice(['Łódź','Alpha','Żaba','Ω','漢字','']))+f' {n-i:08}').encode(),b'game') for i in range(n)])
 def test_20000_all_orders_filters_queries_and_every_page_match_independent_reference(self):
  apps=self.dataset(20000);before=bytes(apps);idx=self.lib.library_index_build(apps,20000);self.assertTrue(idx)
  fold=lambda s:s.translate(str.maketrans('ĄąĆćĘęŁłŃńÓóŚśŹźŻż','aacceellnnoosszzzz')).lower()
  try:
   self.assertLessEqual(self.lib.library_index_bytes(idx),501000)
   for query,filter_,mode in [('',-1,0),('',0,1),('lodz',-1,2),('a',1,3),('',-1,4),('a'*63+'z',-1,1)]:
    vals=[a for a in apps if (filter_<0 or a.app_type==filter_) and fold(query) in fold(a.name.decode())]
    vals.sort(key=lambda a:a.appid)
    key=(lambda a:fold(a.name.decode())) if mode in [1,2] else (lambda a:a.playtime_minutes) if mode in [3,4] else lambda a:a.appid
    if mode in [1,2,3,4]:
     known=[a for a in vals if a.name] if mode<3 else [a for a in vals if a.has_playtime]
     missing=[a for a in vals if not a.name] if mode<3 else [a for a in vals if not a.has_playtime]
     known.sort(key=key,reverse=mode in [2,4]);vals=known+missing
    self.assertEqual(self.lib.library_index_select(idx,query.encode(),filter_,mode),0);self.assertEqual(self.lib.library_index_count(idx),len(vals));seen=[];out=(App*8)();stats=self.stats()
    for page in range((len(vals)+7)//8):
     count=self.lib.library_index_page(idx,page,out);seen.extend(a.appid for a in out[:count])
    self.assertEqual(seen,[a.appid for a in vals]);self.assertEqual(self.stats().allocations,stats.allocations)
    if vals:self.assertEqual(self.lib.library_index_find(idx,vals[-1].appid),len(vals)-1)
   self.assertEqual(bytes(apps),before)
  finally:self.lib.library_index_destroy(idx)
 def test_selected_identity_survives_sort_switches_with_no_new_allocations(self):
  apps=self.dataset(10000);idx=self.lib.library_index_build(apps,10000);out=(App*8)()
  try:
   stats=self.stats()
   for mode in [1,2,3,4,1]*5:
    self.assertEqual(self.lib.library_index_select(idx,b'a',-1,mode),0);at=self.lib.library_index_find(idx,12);self.assertGreaterEqual(at,0)
    count=self.lib.library_index_page(idx,at//8,out);self.assertGreater(count,at%8);self.assertEqual(out[at%8].appid,12)
   self.assertEqual(self.stats().allocations,stats.allocations)
  finally:self.lib.library_index_destroy(idx)
 def test_empty_and_invalid_input_leave_live_index_usable(self):
  idx=self.lib.library_index_build(None,0);self.assertTrue(idx)
  try:
   self.assertEqual(self.lib.library_index_select(idx,b'',-1,1),0);self.assertEqual(self.lib.library_index_count(idx),0)
   for q,f,m in [(b'\xff',-1,1),(b'a',6,1),(b'a',0,5),(None,0,1)]:self.assertEqual(self.lib.library_index_select(idx,q,f,m),-1)
   self.assertEqual(self.lib.library_index_count(idx),0)
  finally:self.lib.library_index_destroy(idx)
  self.assertFalse(self.lib.library_index_build(None,1));self.assertFalse(self.lib.library_index_build(None,20001))
 def test_not_games_filter_and_windows_match_pages_on_20000_entries(self):
  """UI 2.0 (integration): filter -2 = every app_type except games; any window equals the 8-row pages, O(rows), no allocations."""
  apps=self.dataset(20000);idx=self.lib.library_index_build(apps,20000);self.assertTrue(idx)
  try:
   for query,filter_,mode in [('',-2,1),('a',-2,3),('',0,2),('',-1,0)]:
    self.assertEqual(self.lib.library_index_select(idx,query.encode(),filter_,mode),0);total=self.lib.library_index_count(idx)
    if filter_==-2:
     expected=sum(1 for a in apps if a.app_type!=0 and (not query or query in a.name.decode().lower()))
     self.assertEqual(total,expected);self.assertGreater(total,0)
    pages=[];out=(App*8)()
    for page in range((total+7)//8):n=self.lib.library_index_page(idx,page,out);pages.extend(a.appid for a in out[:n])
    if filter_==-2:self.assertTrue(all(apps[a-1].app_type!=0 for a in pages))
    stats=self.stats();win=(App*512)()
    for first,count in [(0,64),(total-64,64),(total-1,64),(total//2,512),(total,8),(total+100,8),(5,0)]:
     n=self.lib.library_index_window(idx,first,count,win)
     self.assertEqual([a.appid for a in win[:n]],pages[first:first+count])
    self.assertEqual(self.lib.library_index_window(None,0,8,win),0);self.assertEqual(self.lib.library_index_window(idx,0,8,None),0)
    self.assertEqual(self.stats().allocations,stats.allocations)
   for f in [-3,6]:self.assertEqual(self.lib.library_index_select(idx,b'',f,0),-1)
  finally:self.lib.library_index_destroy(idx)
 def test_heap_cap_overflow_realloc_failure_and_alignment(self):
  self.assertFalse(self.lib.memory_alloc(512*1024*1024));self.assertFalse(self.lib.memory_calloc(2**63,3))
  p=self.lib.memory_calloc(16,8);self.assertTrue(p);self.assertEqual(p%16,0);self.assertEqual(C.string_at(p,128),b'\0'*128)
  C.memmove(p,b'keep',4);self.assertFalse(self.lib.memory_realloc(p,512*1024*1024));self.assertEqual(C.string_at(p,4),b'keep')
  p=self.lib.memory_realloc(p,256);self.assertTrue(p);self.assertEqual(C.string_at(p,4),b'keep');p=self.lib.memory_realloc(p,8);self.assertTrue(p);self.lib.memory_free(p)
  self.assertLessEqual(self.stats().peak,512*1024*1024);self.assertGreaterEqual(self.stats().rejections,3)
 def test_shared_heap_cap_is_atomic_across_workers(self):
  errors=[]
  def run():
   for i in range(500):
    p=self.lib.memory_alloc(4096+i)
    if not p:errors.append(i)
    else:self.lib.memory_free(p)
  ts=[threading.Thread(target=run) for _ in range(8)]
  for t in ts:t.start()
  for t in ts:t.join()
  self.assertFalse(errors);self.assertEqual(self.stats().current,0);self.assertLessEqual(self.stats().peak,512*1024*1024)
