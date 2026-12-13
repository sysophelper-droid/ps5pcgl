/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_batch.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <stdio.h>
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
int main(int argc,char **argv){
    if(argc!=3)return 2;
    LocalBatch result;int rc=local_batch_resolve(argv[1],argv[2],"",&result);
    MemoryStats stats;memory_stats(&stats);
    printf("%d\n%s\n%s\n%s\n%llu\n",rc,result.executable,result.working_dir,result.arguments,(unsigned long long)stats.current);
    return 0;
}
