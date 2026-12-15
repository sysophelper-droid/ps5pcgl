/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for src/session_reason.c (docs/SESSION_REASON_VERIFICATION.md). */
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "runtime_launch.h"
#include "runtime_prospero.h"
#include "session_reason.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static unsigned long long managed(void){MemoryStats m;memory_stats(&m);return (unsigned long long)m.current;}
static void json(int rc,int error,const SessionReason *r)
{
    char label[24];session_reason_vc_label(r->vc_year,label);
    printf("{\"rc\":%d,\"errno\":%d,\"code\":%u,\"token\":\"%s\",\"outcome\":%u,\"name\":\"%s\",\"vc\":%u,\"vc_label\":\"%s\",\"offset\":%llu,"
           "\"seconds\":%u,\"at\":%llu,\"managed_end\":%llu}\n",rc,rc?error:0,r->code,session_reason_token(r->code),r->outcome,r->name,r->vc_year,label,
           (unsigned long long)r->offset,r->seconds,(unsigned long long)r->at,managed());
}
int main(int argc,char **argv)
{
    if(argc<2) return 2;
    const char *c=argv[1];SessionReason r;memset(&r,0xA5,sizeof(r));
    if(!strcmp(c,"classify")&&argc>=5) {
        /* classify <file> <outcome> <content> [guard seconds] */
        char *doc=NULL;size_t n=0;if(runtime_read_file(argv[2],1<<24,&doc,&n)) return 3;
        int rc=session_reason_classify(doc,n,atoi(argv[3]),atoi(argv[4]),&r),error=errno;memory_free(doc);
        if(argc>=7) session_reason_guard(&r,atoi(argv[5]),(uint32_t)strtoul(argv[6],NULL,10));
        json(rc,error,&r);return 0;
    }
    if(!strcmp(c,"readlog")&&argc>=6) {
        /* readlog <logs_dir> <index> <outcome> <content> */
        int rc=session_reason_read_log(argv[2],(unsigned)strtoul(argv[3],NULL,10),atoi(argv[4]),atoi(argv[5]),&r),error=errno;
        json(rc,error,&r);return 0;
    }
    if(!strcmp(c,"outcome")&&argc>=3) {session_reason_from_outcome(atoi(argv[2]),&r);json(0,0,&r);return 0;}
    if(!strcmp(c,"mfc")) {for(int i=2;i<argc;++i) printf("%s%u",i>2?" ":"",session_reason_mfc_year(argv[i]));printf("\n");return 0;}
    if(!strcmp(c,"tokens")) {for(int i=0;i<=SESSION_REASON_COUNT;++i) printf("%s\"%s\"",i?",":"[",session_reason_token(i));printf("]\n");return 0;}
    if(!strcmp(c,"store")&&argc>=10) {
        /* store <private> <appid> <code> <outcome> <at> <vc> <offset> <name> */
        app_paths_set_roots_for_test(argv[2],NULL,NULL,NULL,NULL);
        memset(&r,0,sizeof(r));r.code=(uint8_t)atoi(argv[4]);r.outcome=(uint8_t)atoi(argv[5]);r.at=strtoull(argv[6],NULL,10);
        r.vc_year=(uint16_t)atoi(argv[7]);r.offset=strtoull(argv[8],NULL,10);snprintf(r.name,sizeof(r.name),"%s",argv[9]);
        int rc=session_reason_store((uint32_t)strtoul(argv[3],NULL,0),&r),error=errno;
        printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc?error:0);return 0;
    }
    if(!strcmp(c,"load")&&argc>=4) {
        app_paths_set_roots_for_test(argv[2],NULL,NULL,NULL,NULL);
        int rc=session_reason_load((uint32_t)strtoul(argv[3],NULL,0),&r),error=errno;
        json(rc,error,&r);return 0;
    }
    /* 1.4.5 memory fix offer */
    if(!strcmp(c,"memfix_line")&&argc>=3) {
        char *doc=NULL;size_t n=0;if(runtime_read_file(argv[2],1<<24,&doc,&n)) return 3;
        int rc=session_reason_memfix_line(doc,n);memory_free(doc);printf("{\"rc\":%d,\"managed_end\":%llu}\n",rc,managed());return 0;
    }
    if(!strcmp(c,"memfix_log")&&argc>=4) {
        errno=0;int rc=session_reason_memfix_log(argv[2],(unsigned)strtoul(argv[3],NULL,10)),error=errno;
        printf("{\"rc\":%d,\"errno\":%d,\"managed_end\":%llu}\n",rc,rc<0?error:0,managed());return 0;
    }
    if(!strcmp(c,"memfix_window")&&argc>=4) {
        printf("%d\n",session_reason_memfix_window(strtoull(argv[2],NULL,10),strtoull(argv[3],NULL,10)));return 0;
    }
    if(!strcmp(c,"memfix_runtime")) {
        printf("[");for(int i=2;i<argc;++i) printf("%s%d",i>2?",":"",session_reason_memfix_runtime(argv[i][0]=='-'?NULL:argv[i]));printf("]\n");return 0;
    }
    if(!strcmp(c,"memfix_store")&&argc>=5) {
        app_paths_set_roots_for_test(argv[2],NULL,NULL,NULL,NULL);
        int rc=session_reason_memfix_store((uint32_t)strtoul(argv[3],NULL,0),atoi(argv[4])),error=errno;
        printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc?error:0);return 0;
    }
    if(!strcmp(c,"memfix_load")&&argc>=4) {
        app_paths_set_roots_for_test(argv[2],NULL,NULL,NULL,NULL);
        int answer=77,rc=session_reason_memfix_load((uint32_t)strtoul(argv[3],NULL,0),&answer),error=errno;
        printf("{\"rc\":%d,\"errno\":%d,\"answer\":%d}\n",rc,rc<0?error:0,answer);return 0;
    }
    if(!strcmp(c,"memfix_forget")&&argc>=4) {
        app_paths_set_roots_for_test(argv[2],NULL,NULL,NULL,NULL);
        int rc=session_reason_memfix_forget((uint32_t)strtoul(argv[3],NULL,0)),error=errno;
        printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc?error:0);return 0;
    }
    if(!strcmp(c,"parse")&&argc>=3) {
        char *doc=NULL;size_t n=0;if(runtime_read_file(argv[2],1<<20,&doc,&n)) return 3;
        int rc=session_reason_parse(doc,n,&r),error=errno;memory_free(doc);
        if(rc) memset(&r,0,sizeof(r));
        json(rc,error,&r);return 0;
    }
    return 2;
}
