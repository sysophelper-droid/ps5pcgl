/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for src/prefix_reset.c (docs/WINDOWS_RESET_VERIFICATION.md). */
#include "diagnostics.h"
#include "memory_budget.h"
#include "prefix_reset.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static unsigned long long managed(void){MemoryStats m;memory_stats(&m);return (unsigned long long)m.current;}
int main(int argc,char **argv)
{
    if(argc<3) return 2;
    const char *c=argv[1],*p=argv[2];int rc=0,error=0;PrefixResetReport r;memset(&r,0,sizeof(r));
    errno=0;
    if(!strcmp(c,"begin")) rc=prefix_reset_begin(p);
    else if(!strcmp(c,"pending")) rc=prefix_reset_pending(p);
    else if(!strcmp(c,"finish")) rc=prefix_reset_finish(p,&r);
    else if(!strcmp(c,"discard")) rc=prefix_reset_discard(p);
    else return 2;
    error=rc<0?errno:0;
    printf("{\"rc\":%d,\"errno\":%d,\"kept\":%u,\"filled\":%u,\"skipped\":%u,\"removed\":%llu,\"error\":%d,\"left_over\":%u,\"managed_end\":%llu}\n",
           rc,error,r.kept,r.filled,r.skipped,(unsigned long long)r.removed,r.error,r.left_over,managed());
    return 0;
}
