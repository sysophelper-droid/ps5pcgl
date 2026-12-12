/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Managed memory budget (64-512 MiB) for large mapped buffers | Zarządzany budżet pamięci (64-512 MiB) dla dużych buforów mapowanych */
#include "memory_budget.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#ifndef PS5PCGL_MAPPED_BUFFERS
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#define PS5PCGL_MAPPED_BUFFERS 1
#else
#define PS5PCGL_MAPPED_BUFFERS 0
#endif
#endif
/* Direct memory (2026-10-29): large blocks from the title's direct memory (like the VideoOut buffers) instead of its
 * flexible memory (448 MiB configured, ~436 free at start), so the budget can reach APP_MEMORY_LIMIT_MAX. Native app
 * only; tests enable it with -DPS5PCGL_DIRECT_BUFFERS=1 and their own budget_direct_map / budget_direct_unmap. */
#ifndef PS5PCGL_DIRECT_BUFFERS
#if PS5PCGL_MAPPED_BUFFERS && defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#define PS5PCGL_DIRECT_BUFFERS 1
#else
#define PS5PCGL_DIRECT_BUFFERS 0
#endif
#endif
#if PS5PCGL_MAPPED_BUFFERS
#include <sys/mman.h>
#define BUFFER_PAGE 16384u
#define MAPPED_THRESHOLD 65536u
#endif
#if PS5PCGL_DIRECT_BUFFERS
#include <stdint.h>
#define DIRECT_PAGE 65536u
void *budget_direct_map(size_t bytes,intptr_t *physical);   /* NULL on failure */
int budget_direct_unmap(void *address,size_t bytes,intptr_t physical);
#endif
typedef union {max_align_t align;unsigned char minimum_alignment[16];struct {size_t bytes,mapping;intptr_t physical;unsigned direct;} block;} Header;
/* PS5 builds start at the proven MVP cap: only memory_budget_probe (native app start-up) raises it, so console
 * payloads that never probe (performance, steam_probe, headless main) still prove the 64 MiB fit. Host: MAX. */
#ifndef APP_MEMORY_LIMIT_START
#if defined(__PROSPERO__)
#define APP_MEMORY_LIMIT_START APP_MEMORY_LIMIT_MIN
#else
#define APP_MEMORY_LIMIT_START APP_MEMORY_LIMIT_MAX
#endif
#endif
static _Atomic uint64_t current,peak,allocations,rejections,limit=APP_MEMORY_LIMIT_START;
static _Atomic uint64_t mapped_current,mapped_peak,map_failures,heap_failures;
/* Flexible memory (libc heap + anonymous mappings) has its own cap once large blocks come from direct memory;
 * until then it is unlimited here and the budget alone decides. */
static _Atomic uint64_t flex_current,flex_limit=UINT64_MAX;static _Atomic int direct_on;
size_t memory_limit(void){return (size_t)atomic_load(&limit);}
void memory_set_flexible_limit(size_t bytes){atomic_store(&flex_limit,bytes?(uint64_t)bytes:UINT64_MAX);}
void memory_direct_enable(int on){atomic_store(&direct_on,on?1:0);}
size_t memory_flexible_current(void){return (size_t)atomic_load(&flex_current);}
size_t memory_budget_choose(uint64_t available){
 if(available<=APP_MEMORY_RESERVE)return APP_MEMORY_LIMIT_MIN;
 uint64_t b=(available-APP_MEMORY_RESERVE)/APP_MEMORY_FRACTION_DEN*APP_MEMORY_FRACTION_NUM;b&=~(uint64_t)(16u*1024u*1024u-1u);
 return b<APP_MEMORY_LIMIT_MIN?APP_MEMORY_LIMIT_MIN:b>APP_MEMORY_LIMIT_MAX?APP_MEMORY_LIMIT_MAX:(size_t)b;
}
size_t memory_set_limit(size_t bytes){
 uint64_t b=bytes<APP_MEMORY_LIMIT_MIN?APP_MEMORY_LIMIT_MIN:bytes>APP_MEMORY_LIMIT_MAX?APP_MEMORY_LIMIT_MAX:bytes;
 b&=~(uint64_t)(16u*1024u*1024u-1u);uint64_t used=atomic_load(&current);if(b<used)b=used;
 atomic_store(&limit,b);return (size_t)b;
}
static int reserve(size_t bytes){
 uint64_t old=atomic_load(&current),cap=atomic_load(&limit);
 do{if(bytes>cap||old>cap-bytes){atomic_fetch_add(&rejections,1);errno=ENOMEM;return -1;}}
 while(!atomic_compare_exchange_weak(&current,&old,old+bytes));
 uint64_t high=atomic_load(&peak);while(high<old+bytes&&!atomic_compare_exchange_weak(&peak,&high,old+bytes)){}
 return 0;
}
/* The flexible-memory share of a heap block or an anonymous mapping (rejected like the budget). */
static int reserve_flex(size_t bytes){
 uint64_t old=atomic_load(&flex_current),cap=atomic_load(&flex_limit);
 do{if(bytes>cap||old>cap-bytes){atomic_fetch_add(&rejections,1);errno=ENOMEM;return -1;}}
 while(!atomic_compare_exchange_weak(&flex_current,&old,old+bytes));
 return 0;
}
static int reserve_both(size_t bytes){if(reserve(bytes))return -1;if(reserve_flex(bytes)){atomic_fetch_sub(&current,bytes);return -1;}return 0;}
static void release_both(size_t bytes){atomic_fetch_sub(&current,bytes);atomic_fetch_sub(&flex_current,bytes);}
#if PS5PCGL_MAPPED_BUFFERS
static void mapped_add(size_t mapping){uint64_t now=atomic_fetch_add(&mapped_current,mapping)+mapping,high=atomic_load(&mapped_peak);while(high<now&&!atomic_compare_exchange_weak(&mapped_peak,&high,now)){}}
#endif
void *memory_alloc(size_t size){
 if(size>memory_limit()-sizeof(Header)){errno=ENOMEM;atomic_fetch_add(&rejections,1);return NULL;}
 size_t charge=size+sizeof(Header),mapping=0;Header *p=NULL;intptr_t physical=0;unsigned direct=0;
#if PS5PCGL_DIRECT_BUFFERS
 if(charge>=MAPPED_THRESHOLD&&atomic_load(&direct_on)){
  mapping=(charge+DIRECT_PAGE-1)&~(size_t)(DIRECT_PAGE-1);if(reserve(mapping))return NULL;
  p=budget_direct_map(mapping,&physical);
  if(!p){atomic_fetch_sub(&current,mapping);atomic_fetch_add(&map_failures,1);mapping=0;}else{direct=1;mapped_add(mapping);}
 }
#endif
#if PS5PCGL_MAPPED_BUFFERS
 /* Keep large image/frame/catalog buffers out of the native libc heap. Its
  * failures are independent of our managed budget and TLS/runtime allocations. */
 if(!p&&charge>=MAPPED_THRESHOLD){
  mapping=(charge+BUFFER_PAGE-1)&~(size_t)(BUFFER_PAGE-1);if(reserve_both(mapping))return NULL;
  p=mmap(NULL,mapping,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
  if(p==MAP_FAILED){p=NULL;release_both(mapping);atomic_fetch_add(&map_failures,1);mapping=0;}
  else mapped_add(mapping);
 }
#endif
 /* A platform mapping failure preserves the prior heap behavior; diagnostics
  * expose that fallback, rather than preventing the app from opening. */
 if(!p){if(reserve_both(charge))return NULL;p=malloc(charge);if(!p){release_both(charge);atomic_fetch_add(&heap_failures,1);atomic_fetch_add(&rejections,1);return NULL;}}
 p->block.bytes=size;p->block.mapping=mapping;p->block.physical=physical;p->block.direct=direct;atomic_fetch_add(&allocations,1);return p+1;
}
void *memory_calloc(size_t count,size_t size){
 if(size&&count>SIZE_MAX/size){errno=ENOMEM;atomic_fetch_add(&rejections,1);return NULL;}
 size_t bytes=count*size;void *p=memory_alloc(bytes);if(p)memset(p,0,bytes);return p;
}
void memory_free(void *pointer){if(pointer){Header *p=(Header *)pointer-1;size_t charge=p->block.bytes+sizeof(Header);
#if PS5PCGL_MAPPED_BUFFERS
 if(p->block.mapping){size_t mapping=p->block.mapping;
#if PS5PCGL_DIRECT_BUFFERS
  if(p->block.direct){if(budget_direct_unmap(p,mapping,p->block.physical)){atomic_fetch_add(&map_failures,1);return;}atomic_fetch_sub(&mapped_current,mapping);atomic_fetch_sub(&current,mapping);return;}
#endif
  if(munmap(p,mapping)){atomic_fetch_add(&map_failures,1);return;}atomic_fetch_sub(&mapped_current,mapping);release_both(mapping);return;}
#endif
 free(p);release_both(charge);}}
void *memory_realloc(void *pointer,size_t size){
 if(!pointer)return memory_alloc(size);if(!size){memory_free(pointer);return NULL;}
 Header *p=(Header *)pointer-1;size_t old=p->block.bytes;
 if(size>memory_limit()-sizeof(Header)){errno=ENOMEM;atomic_fetch_add(&rejections,1);return NULL;}
#if PS5PCGL_MAPPED_BUFFERS
 if(p->block.mapping||size+sizeof(Header)>=MAPPED_THRESHOLD){
  if(p->block.mapping&&size+sizeof(Header)<=p->block.mapping&&size+sizeof(Header)>=MAPPED_THRESHOLD){p->block.bytes=size;return pointer;}
  /* Bounded transactional replacement: allocation failure keeps the original
   * bytes and pointer intact, including when both mappings exceed the cap. */
  void *next=memory_alloc(size);if(!next)return NULL;memcpy(next,pointer,old<size?old:size);memory_free(pointer);return next;
 }
#endif
 if(size>old&&reserve_both(size-old))return NULL;
 Header *next=realloc(p,sizeof(Header)+size);
 if(!next){if(size>old)release_both(size-old);atomic_fetch_add(&heap_failures,1);return NULL;}
 if(size<old)release_both(old-size);next->block.bytes=size;next->block.mapping=0;next->block.direct=0;return next+1;
}
void memory_stats(MemoryStats *out){if(out)*out=(MemoryStats){atomic_load(&current),atomic_load(&peak),atomic_load(&allocations),atomic_load(&rejections)};}
void memory_backend_stats(MemoryBackendStats *out){if(out)*out=(MemoryBackendStats){atomic_load(&mapped_current),atomic_load(&mapped_peak),atomic_load(&map_failures),atomic_load(&heap_failures)};}
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#include "diagnostics.h"
int sceKernelAvailableFlexibleMemorySize(size_t *available);
int sceKernelConfiguredFlexibleMemorySize(size_t *configured);
#if PS5PCGL_DIRECT_BUFFERS
int sceKernelAllocateMainDirectMemory(size_t,size_t,int,intptr_t *);
int sceKernelMapDirectMemory(void **,size_t,int,int,intptr_t,size_t);
int sceKernelReleaseDirectMemory(intptr_t,size_t);
/* CPU read/write (0x3), write-back memory type (0): plain cached RAM for buffers only the CPU touches. */
void *budget_direct_map(size_t bytes,intptr_t *physical){
 intptr_t ph=0;void *a=NULL;if(sceKernelAllocateMainDirectMemory(bytes,DIRECT_PAGE,0,&ph))return NULL;
 if(sceKernelMapDirectMemory(&a,bytes,0x3,0,ph,DIRECT_PAGE)||!a){(void)sceKernelReleaseDirectMemory(ph,bytes);return NULL;}
 *physical=ph;return a;
}
int budget_direct_unmap(void *address,size_t bytes,intptr_t physical){if(munmap(address,bytes))return -1;return sceKernelReleaseDirectMemory(physical,bytes);}
#endif
static int mib(uint64_t bytes){return (int)(bytes>>20);}
size_t memory_budget_probe(MemoryProbe *out){
 /* Managed blocks >= 64 KiB come from direct memory when one test block maps (then the budget is
  * APP_MEMORY_LIMIT_MAX and only the libc heap and fallback mappings count against the flexible share);
 * else they are anonymous mappings and the whole budget is a fraction of the free flexible memory. */
 size_t available=0,configured=0;int ok=!sceKernelAvailableFlexibleMemorySize(&available)&&available;
 int known=!sceKernelConfiguredFlexibleMemorySize(&configured);
 size_t flexible=memory_budget_choose(ok?available:0);int direct=0;
#if PS5PCGL_DIRECT_BUFFERS
 {intptr_t ph=0;void *a=budget_direct_map(DIRECT_PAGE,&ph);if(a){memset(a,0xa5,DIRECT_PAGE);direct=!budget_direct_unmap(a,DIRECT_PAGE,ph);}}
#endif
 if(direct){memory_set_flexible_limit(flexible);memory_direct_enable(1);}
 size_t budget=memory_set_limit(direct?APP_MEMORY_LIMIT_MAX:flexible);
 diag_emit(DIAG_UI_RENDERER,MEMORY_DIAG_AVAILABLE,ok?mib(available):-1);
 diag_emit(DIAG_UI_RENDERER,MEMORY_DIAG_CONFIGURED,known?mib(configured):-1);
 diag_emit(DIAG_UI_RENDERER,MEMORY_DIAG_DIRECT,direct?mib(flexible):0);
 diag_emit(DIAG_UI_RENDERER,MEMORY_DIAG_BUDGET,mib(budget));
 if(out)*out=(MemoryProbe){budget,ok?available:0,known?configured:0,ok};
 return budget;
}
#else
size_t memory_budget_probe(MemoryProbe *out){
 /* Payload flavours share another process's heap: keep the proven MVP cap. */
 size_t budget=memory_set_limit(APP_MEMORY_LIMIT_MIN);if(out)*out=(MemoryProbe){budget,0,0,0};return budget;
}
#endif
