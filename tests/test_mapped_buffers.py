"""Native large-buffer backend: constrained heap, page accounting, safe realloc."""
import ctypes as C
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from tests.test_steam_catalog import Stats
ROOT=Path(__file__).resolve().parent.parent
class Backends(C.Structure):_fields_=[(n,C.c_uint64) for n in ['mapped_current','mapped_peak','map_failures','heap_failures']]
class MappedBufferTests(unittest.TestCase):
 def test_mapping_failure_falls_back_without_breaking_old_heap_or_budget(self):
  with tempfile.TemporaryDirectory() as d:
   work=Path(d);helper=work/'maps.c';helper.write_text('''
#undef mmap
#undef munmap
#include <sys/mman.h>
#include <errno.h>
#include <assert.h>
static int fail=1;
void *budget_test_mmap(void *p,size_t n,int prot,int flags,int fd,off_t off){assert(!(prot&PROT_EXEC)&&fd==-1&&!off);if(fail){fail=0;errno=ENOMEM;return MAP_FAILED;}return mmap(p,n,prot,flags,fd,off);}
int budget_test_munmap(void *p,size_t n){return munmap(p,n);}
''');out=work/'memory.dylib'
   subprocess.run(['/usr/bin/clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-dynamiclib','-DPS5PCGL_MAPPED_BUFFERS=1','-Dmmap=budget_test_mmap','-Dmunmap=budget_test_munmap',str(ROOT/'src/memory_budget.c'),str(helper),'-o',str(out)],check=True)
   l=C.CDLL(str(out));l.memory_alloc.argtypes=[C.c_size_t];l.memory_alloc.restype=C.c_void_p;l.memory_free.argtypes=[C.c_void_p];backend=Backends();stats=Stats()
   p=l.memory_alloc(100000);self.assertTrue(p);l.memory_backend_stats(C.byref(backend));self.assertEqual((backend.map_failures,backend.heap_failures,backend.mapped_current),(1,0,0));l.memory_free(p)
   p=l.memory_alloc(100000);self.assertTrue(p);l.memory_backend_stats(C.byref(backend));self.assertEqual(backend.mapped_current,114688);l.memory_free(p);l.memory_stats(C.byref(stats));self.assertEqual(stats.current,0)
 def test_decoder_under_constrained_heap_before_and_after_native_mappings(self):
  outcomes=[]
  with tempfile.TemporaryDirectory() as d:
   work=Path(d)
   for mapped in [0,1]:
    obj=work/'budget.o';program=work/'client'
    flags=['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-pthread','-I',str(ROOT/'src')]
    subprocess.run([*flags,f'-DPS5PCGL_MAPPED_BUFFERS={mapped}','-Dmalloc=budget_test_malloc','-Dfree=budget_test_free','-Drealloc=budget_test_realloc','-c',str(ROOT/'src/memory_budget.c'),'-o',str(obj)],check=True)
    subprocess.run([*flags,str(ROOT/'tests/constrained_heap_fake.c'),str(ROOT/'tests/constrained_cover_heap_harness.c'),str(ROOT/'src/cover_image.c'),str(ROOT/'src/performance.c'),str(obj),'-o',str(program)],check=True)
    r=subprocess.run([program,ROOT/'tests/fixtures/covers/gradient-progressive.jpg',str(mapped)],capture_output=True,text=True,timeout=30);self.assertEqual(r.returncode,0,r.stderr);outcomes.append(json.loads(r.stdout))
  self.assertLess(outcomes[0]['decoded'],64);self.assertGreater(outcomes[0]['memory_errors'],0);self.assertEqual(outcomes[1],{'decoded':64,'memory_errors':0,'mapped':True,'managed_end':0})
  print('CONSTRAINED_NATIVE_HEAP '+json.dumps(outcomes),flush=True)
 def test_page_charge_alignment_realloc_preserves_data_and_failed_growth_is_transactional(self):
  with tempfile.TemporaryDirectory() as d:
   out=Path(d)/'memory.dylib';subprocess.run(['/usr/bin/clang','-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-dynamiclib','-DPS5PCGL_MAPPED_BUFFERS=1',str(ROOT/'src/memory_budget.c'),'-o',str(out)],check=True)
   l=C.CDLL(str(out));l.memory_alloc.argtypes=[C.c_size_t];l.memory_alloc.restype=C.c_void_p;l.memory_free.argtypes=[C.c_void_p];l.memory_realloc.argtypes=[C.c_void_p,C.c_size_t];l.memory_realloc.restype=C.c_void_p
   p=l.memory_alloc(100000);self.assertTrue(p);self.assertEqual(p%16,0);C.memmove(p,b'kept',4);stats=Stats();l.memory_stats(C.byref(stats));self.assertEqual(stats.current,114688)
   p=l.memory_realloc(p,200000);self.assertTrue(p);self.assertEqual(C.string_at(p,4),b'kept');self.assertFalse(l.memory_realloc(p,512*1024*1024));self.assertEqual(C.string_at(p,4),b'kept')
   p=l.memory_realloc(p,1000);self.assertTrue(p);self.assertEqual(C.string_at(p,4),b'kept');l.memory_free(p);l.memory_stats(C.byref(stats));backend=Backends();l.memory_backend_stats(C.byref(backend));self.assertEqual(stats.current,0);self.assertEqual(backend.mapped_current,0)
   exact=l.memory_alloc(512*1024*1024-32);self.assertTrue(exact);self.assertFalse(l.memory_alloc(1));l.memory_free(exact);l.memory_stats(C.byref(stats));self.assertEqual(stats.current,0)
   # A smaller budget (start-up probe) caps the same way; never below what is in use.
   l.memory_set_limit.argtypes=[C.c_size_t];l.memory_set_limit.restype=C.c_size_t;l.memory_limit.restype=C.c_size_t
   self.assertEqual(l.memory_set_limit(64*1024*1024),64*1024*1024);exact=l.memory_alloc(64*1024*1024-32);self.assertTrue(exact);self.assertFalse(l.memory_alloc(1))
   self.assertEqual(l.memory_set_limit(1),64*1024*1024);l.memory_free(exact);self.assertEqual(l.memory_set_limit(10**12),512*1024*1024);self.assertEqual(l.memory_limit(),512*1024*1024)
   l.memory_budget_choose.argtypes=[C.c_uint64];l.memory_budget_choose.restype=C.c_size_t
   M=1024*1024
   for available,budget in [(0,64*M),(100*M,64*M),(160*M,64*M),(403*M,176*M),(448*M,208*M),(800*M,480*M),(4096*M,512*M)]:self.assertEqual(l.memory_budget_choose(available),budget,available//M)
 def test_direct_memory_blocks_leave_the_flexible_share_to_the_heap(self):
  # 2026-10-29: a 512 MiB budget on PS5 needs large blocks outside the title's 448 MiB flexible memory.
  with tempfile.TemporaryDirectory() as d:
   work=Path(d);helper=work/'direct.c';helper.write_text('''
#include <stddef.h>
#include <sys/mman.h>
#include <stdint.h>
#include <errno.h>
int direct_fail,direct_maps,direct_unmaps;
void *budget_direct_map(size_t n,intptr_t *ph){if(direct_fail){direct_fail=0;return NULL;}void *p=mmap(NULL,n,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);if(p==MAP_FAILED)return NULL;*ph=(intptr_t)0x1000000+direct_maps;++direct_maps;return p;}
int budget_direct_unmap(void *p,size_t n,intptr_t ph){if(ph<0x1000000)return -1;++direct_unmaps;return munmap(p,n);}
''');out=work/'memory.dylib'
   subprocess.run(['/usr/bin/clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-dynamiclib','-DPS5PCGL_MAPPED_BUFFERS=1','-DPS5PCGL_DIRECT_BUFFERS=1',str(ROOT/'src/memory_budget.c'),str(helper),'-o',str(out)],check=True)
   l=C.CDLL(str(out));l.memory_alloc.argtypes=[C.c_size_t];l.memory_alloc.restype=C.c_void_p;l.memory_free.argtypes=[C.c_void_p];l.memory_flexible_current.restype=C.c_size_t
   l.memory_set_flexible_limit.argtypes=[C.c_size_t];l.memory_direct_enable.argtypes=[C.c_int];l.memory_realloc.argtypes=[C.c_void_p,C.c_size_t];l.memory_realloc.restype=C.c_void_p
   maps=C.c_int.in_dll(l,'direct_maps');unmaps=C.c_int.in_dll(l,'direct_unmaps');fail=C.c_int.in_dll(l,'direct_fail');stats=Stats();backend=Backends();M=1024*1024
   # Off: mappings and heap both count as flexible memory (unlimited until a limit is set).
   p=l.memory_alloc(100000);self.assertTrue(p);self.assertEqual((maps.value,l.memory_flexible_current()),(0,114688));l.memory_free(p);self.assertEqual(l.memory_flexible_current(),0)
   l.memory_set_flexible_limit(4*M);l.memory_direct_enable(1)
   big=[l.memory_alloc(3*M) for _ in range(20)];self.assertTrue(all(big));self.assertEqual((maps.value,l.memory_flexible_current()),(20,0))   # 60 MiB: none flexible
   C.memset(big[0],7,3*M);self.assertEqual(C.string_at(big[0]+3*M-1,1),bytes([7]))
   small=l.memory_alloc(1000);self.assertTrue(small);self.assertGreater(l.memory_flexible_current(),1000)
   heap=[];
   while True:
    q=l.memory_alloc(60000)
    if not q:break
    heap.append(q)
   self.assertLessEqual(l.memory_flexible_current(),4*M);self.assertGreater(len(heap),60)   # the heap stops at the flexible limit
   self.assertTrue(l.memory_alloc(3*M))   # direct blocks still fit (budget 512 MiB)
   for q in heap:l.memory_free(q)
   fail.value=1;fb=l.memory_alloc(200000);self.assertTrue(fb);l.memory_backend_stats(C.byref(backend));self.assertEqual(backend.map_failures,1)
   self.assertGreaterEqual(l.memory_flexible_current(),200000)   # the fallback mapping is flexible memory
   g=l.memory_realloc(big[1],5*M);self.assertTrue(g);big[1]=g
   for q in [*big,small,fb]:l.memory_free(q)
   l.memory_stats(C.byref(stats));l.memory_backend_stats(C.byref(backend))
   self.assertEqual((stats.current,l.memory_flexible_current(),backend.mapped_current),(3*M+65536,0,3*M+65536))   # the extra 3 MiB block above
 def test_ps5_builds_start_at_the_mvp_cap_until_probed(self):
  # Review: console payloads that never call memory_budget_probe ran with 512 MiB instead of the 64 MiB MVP cap.
  with tempfile.TemporaryDirectory() as d:
   out=Path(d)/'memory.dylib';subprocess.run(['/usr/bin/clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-dynamiclib','-D__PROSPERO__=1','-DPS5PCGL_MAPPED_BUFFERS=0',str(ROOT/'src/memory_budget.c'),'-o',str(out)],check=True)
   l=C.CDLL(str(out));l.memory_limit.restype=C.c_size_t;l.memory_alloc.argtypes=[C.c_size_t];l.memory_alloc.restype=C.c_void_p;l.memory_free.argtypes=[C.c_void_p]
   self.assertEqual(l.memory_limit(),64*1024*1024);self.assertFalse(l.memory_alloc(64*1024*1024))
   l.memory_budget_probe.argtypes=[C.c_void_p];l.memory_budget_probe.restype=C.c_size_t;self.assertEqual(l.memory_budget_probe(None),64*1024*1024)
if __name__=='__main__':unittest.main()
