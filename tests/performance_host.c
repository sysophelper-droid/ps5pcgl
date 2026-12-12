/* Same diagnostic worker as PS5; public synthetic data only. */
#include "performance.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <stdio.h>
#include <unistd.h>
static int failures;
void diag_emit(diag_event event,int result,int error){
 const char *name=event==DIAG_PERF_PROBE_SIZE?"size":event==DIAG_PERF_PROBE_BUILD?"build":event==DIAG_PERF_PROBE_QUERY?"query":event==DIAG_PERF_PROBE_PAGE?"page":event==DIAG_PERF_PROBE_SORT?"sort":event==DIAG_PERF_PROBE_DONE?"done":"failed";
 if(event==DIAG_PERF_PROBE_FAILED)++failures;
 printf("{\"event\":\"%s\",\"result\":%d,\"value\":%d}\n",name,result,error);fflush(stdout);
}
int main(void){PerformanceProbe *p=performance_probe_start();if(!p)return 1;uint64_t end=perf_clock_us()+60000000;
 while(!performance_probe_done(p)&&perf_clock_us()<end)usleep(1000);
 int done=performance_probe_done(p);performance_probe_finish(p);MemoryStats m;memory_stats(&m);
 printf("{\"managed_current\":%llu,\"managed_peak\":%llu,\"allocation_rejections\":%llu}\n",(unsigned long long)m.current,(unsigned long long)m.peak,(unsigned long long)m.rejections);
 return !done||failures||m.current||m.rejections;
}
