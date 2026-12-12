/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Synthetic library index performance worker (diagnostics only) | Syntetyczny wątek wydajności indeksu biblioteki (tylko diagnostyka) */
#include "performance.h"
#include "library_index.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
struct PerformanceProbe {pthread_t thread;atomic_int stopping,done;};
static void *probe_worker(void *arg){
 PerformanceProbe *p=arg;const unsigned sizes[]={1000,10000,20000};
 for(unsigned cycle=0;cycle<3&&!atomic_load(&p->stopping);++cycle)for(unsigned k=0;k<3&&!atomic_load(&p->stopping);++k){
  unsigned n=sizes[k];ContractApp *apps=memory_calloc(n,sizeof(*apps));if(!apps){diag_emit(DIAG_PERF_PROBE_FAILED,1,0);goto finished;}
  for(unsigned i=0;i<n;++i){ContractApp *a=&apps[i];a->appid=i+1;a->app_type=i%6;a->has_playtime=i%3!=0;a->playtime_minutes=i*61;
   memset(a->name,'a',230);snprintf(a->name+230,27," %08u",n-i);strcpy(a->source_type,"game");}
  uint64_t begin=perf_clock_us();LibraryIndex *index=library_index_build(apps,n);uint64_t build_us=perf_clock_us()-begin;
  if(!index){memory_free(apps);diag_emit(DIAG_PERF_PROBE_FAILED,2,0);goto finished;}
  diag_emit(DIAG_PERF_PROBE_SIZE,(int)n,(int)(n*sizeof(*apps)+library_index_bytes(index)));
  diag_emit(DIAG_PERF_PROBE_BUILD,(int)n,(int)(build_us>INT_MAX?INT_MAX:build_us));
  PerfHistogram query={0},page={0},sort={0};int valid=1;ContractApp rows[8];char worst[65];memset(worst,'a',63);worst[63]='z';worst[64]=0;
  for(unsigned i=0;i<10;++i){begin=perf_clock_us();(void)library_index_select(index,i%2?worst:"a",-1,SORT_NAME_ASC);perf_observe(&query,perf_clock_us()-begin);
   valid&=library_index_count(index)==(i%2?0:n);}
  (void)library_index_select(index,"",-1,SORT_APPID);
  for(unsigned i=0;i<(n+7)/8;++i){begin=perf_clock_us();uint32_t count=library_index_page(index,i,rows);perf_observe(&page,perf_clock_us()-begin);
   valid&=count==(n-i*8<8?n-i*8:8)&&rows[0].appid==i*8+1;}
  for(unsigned i=0;i<40;++i){begin=perf_clock_us();(void)library_index_select(index,"",-1,1+(int)(i%4));int at=library_index_find(index,n);perf_observe(&sort,perf_clock_us()-begin);valid&=at>=0;}
  diag_emit(DIAG_PERF_PROBE_QUERY,(int)perf_p95(&query),(int)perf_max(&query));
  diag_emit(DIAG_PERF_PROBE_PAGE,(int)perf_p95(&page),(int)perf_max(&page));
  diag_emit(DIAG_PERF_PROBE_SORT,(int)perf_p95(&sort),(int)perf_max(&sort));
  library_index_destroy(index);memory_free(apps);diag_emit(valid?DIAG_PERF_PROBE_DONE:DIAG_PERF_PROBE_FAILED,(int)n,0);
  for(unsigned i=0;i<10&&!atomic_load(&p->stopping);++i)usleep(100000);
 }
 finished:
 atomic_store(&p->done,1);return NULL;
}
PerformanceProbe *performance_probe_start(void){
 PerformanceProbe *p=memory_calloc(1,sizeof(*p));if(!p)return NULL;atomic_init(&p->stopping,0);atomic_init(&p->done,0);
 pthread_attr_t attr;if(pthread_attr_init(&attr)){memory_free(p);return NULL;}
 int rc=pthread_attr_setstacksize(&attr,512*1024);if(!rc)rc=pthread_create(&p->thread,&attr,probe_worker,p);pthread_attr_destroy(&attr);
 if(rc){memory_free(p);return NULL;}return p;
}
int performance_probe_done(const PerformanceProbe *p){return !p||atomic_load(&p->done);}
void performance_probe_finish(PerformanceProbe *p){if(p){atomic_store(&p->stopping,1);pthread_join(p->thread,NULL);memory_free(p);}}
