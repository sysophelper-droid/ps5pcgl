/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for the runtime .19 app modules: src/session_state.c (M2 state file) and src/redist_pool.c (M1 pool). */
#include "diagnostics.h"
#include "redist_pool.h"
#include "session_reason.h"
#include "session_state.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static void print_state(int rc,const SessionState *s)
{
    uint32_t seconds=0;int guard=session_state_guard(s,&seconds);
    printf("{\"rc\":%d,\"errno\":%d,\"state\":%u,\"reason\":%u,\"warning\":%u,\"end\":%u,\"model\":%u,\"resident\":%lld,\"direct\":%lld,\"flexible\":%lld,"
           "\"warnings\":%u,\"suspensions\":%u,\"gap\":%u,\"frames\":%u,\"uptime\":%u,\"guard\":%d,\"seconds\":%u,\"diag\":%d}\n",
           rc,rc<0?errno:0,s->state,s->reason,s->warning,s->end,s->model,
           s->resident_peak_mib==SESSION_STATE_UNKNOWN?-1ll:(long long)s->resident_peak_mib,s->direct_free_min_mib==SESSION_STATE_UNKNOWN?-1ll:(long long)s->direct_free_min_mib,
           s->flexible_free_min_mib==SESSION_STATE_UNKNOWN?-1ll:(long long)s->flexible_free_min_mib,s->warnings,s->suspensions,s->longest_frame_gap_s,s->frames,
           s->uptime_s,guard,seconds,session_state_diag(s));
}
int main(int argc,char **argv)
{
    if(argc<3) return 2;
    if(!strcmp(argv[1],"state")) {   /* state <path>: session_state_read */
        SessionState s;memset(&s,0x5a,sizeof(s));errno=0;int rc=session_state_read(argv[2],&s);
        if(rc)memset(&s,0,sizeof(s));print_state(rc,&s);return 0;
    }
    if(!strcmp(argv[1],"guard")&&argc>=4) {   /* guard <kind> <seconds>: session_reason_guard on a classified crash */
        SessionReason r;session_reason_from_outcome(3,&r);session_reason_guard(&r,atoi(argv[2]),(uint32_t)strtoul(argv[3],NULL,10));
        printf("{\"code\":%u,\"seconds\":%u}\n",r.code,r.seconds);return 0;
    }
    if(!strcmp(argv[1],"add")&&argc>=5) {    /* add <pool> <src> <name> [builtin_dir] */
        errno=0;int rc=redist_pool_add(argv[2],argv[3],argv[4],argc>=6?argv[5]:NULL);
        printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc<0?errno:0);return 0;
    }
    if(!strcmp(argv[1],"has")&&argc>=5) {    /* has <pool> <arch> <name> */
        printf("{\"has\":%d}\n",redist_pool_has(argv[2],atoi(argv[3]),argv[4]));return 0;
    }
    if(!strcmp(argv[1],"machine")) {         /* machine <path> */
        printf("{\"machine\":%d}\n",redist_pool_machine(argv[2]));return 0;
    }
    return 2;
}
