/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for src/runtime_launch.c with an injected fake backend. */
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "runtime_launch.h"
#include "runtime_prospero.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static unsigned long long managed(void){MemoryStats m;memory_stats(&m);return (unsigned long long)m.current;}

typedef struct {
    int has_lnc,has_init,has_system,has_user,psfwd_mode,random_fail;
    uint32_t init_code,lnc_code,system_code,user_code,psfwd_stage,psfwd_codes[2];
    uint64_t now;int32_t user;
} Fake;
static Fake fake={1,1,1,1,0,0,0,0,0,0,0,{0,0},1700000000,7,};
static char calls[8192];static size_t calls_used;
static void record(const char *fn,const char *title,const char *const *argv,int argc,const RuntimeLaunchParameters *p)
{
    calls_used+=(size_t)snprintf(calls+calls_used,sizeof(calls)-calls_used,"%s{\"fn\":\"%s\",\"title\":\"%s\",\"argv\":[",calls_used?",":"",fn,title);
    for(int i=0;argv&&(argc<0?argv[i]!=NULL:i<argc);++i) calls_used+=(size_t)snprintf(calls+calls_used,sizeof(calls)-calls_used,"%s\"%s\"",i?",":"",argv[i]);
    if(p) {
        const unsigned char *b=(const unsigned char *)p;
        calls_used+=(size_t)snprintf(calls+calls_used,sizeof(calls)-calls_used,"],\"size\":%u,\"user\":%u,\"options\":%u,\"crash\":%llu,\"check\":%u,\"raw_check\":%u}",
            p->size,p->user_id,p->app_options,(unsigned long long)p->crash_report,p->check_flag,b[24]);
    } else calls_used+=(size_t)snprintf(calls+calls_used,sizeof(calls)-calls_used,"]}");
}
static uint32_t f_init(void *c){(void)c;record("lnc_initialize","",NULL,0,NULL);return fake.init_code;}
static uint32_t f_lnc(void *c,const char *t,const char **v,RuntimeLaunchParameters *p){(void)c;record("lnc_launch",t,v,-1,p);return fake.lnc_code;}
static uint32_t f_system(void *c,const char *t,const char **v,RuntimeLaunchParameters *p){(void)c;record("system_launch",t,v,-1,p);return fake.system_code;}
static uint32_t f_user(void *c,int32_t *u){(void)c;*u=fake.user;return fake.user_code;}
static int f_psfwd(void *c,const char *t,int argc,const char *const *argv,uint32_t *stage,uint32_t codes[2])
{
    (void)c;record("psfwd_launch",t,argv,argc,NULL);
    if(fake.psfwd_mode==1) return -1;
    *stage=fake.psfwd_stage;codes[0]=fake.psfwd_codes[0];codes[1]=fake.psfwd_codes[1];return 0;
}
static uint64_t f_now(void *c){(void)c;return fake.now;}
static int f_random(void *c,unsigned char *d,size_t n){(void)c;if(fake.random_fail)return -1;for(size_t i=0;i<n;++i)d[i]=(unsigned char)(i*37+11);return 0;}
static int before_exec,replace_image;
static uint32_t exec_code;
static uint32_t f_exec(void *c,const char *path,const char **argv)
{
    (void)c;RuntimeJournal j;
    before_exec=!runtime_journal_read(argv[1]+8,&j)&&j.method==RUNTIME_METHOD_LOADEXEC&&j.state==RUNTIME_STATE_LAUNCHED&&
                j.outcome==RUNTIME_OUTCOME_UNKNOWN&&!j.ended_at&&!j.codes[3];
    record("load_exec",path,argv,-1,NULL);
    if(replace_image)exit(before_exec?0:3);
    return exec_code;
}
static RuntimeLaunchBackend backend(void)
{
    RuntimeLaunchBackend b={NULL,fake.has_init?f_init:NULL,fake.has_lnc?f_lnc:NULL,fake.has_system?f_system:NULL,
                            fake.has_user?f_user:NULL,fake.psfwd_mode>=0?f_psfwd:NULL,f_now,f_random,f_exec};
    return b;
}
static void journal_json(const RuntimeJournal *j)
{
    printf("{\"session\":\"%s\",\"appid\":%u,\"origin\":%d,\"state\":%d,\"method\":%d,\"outcome\":%d,\"codes\":[%u,%u,%u],\"started_at\":%llu,\"ended_at\":%llu,\"sha\":\"%s\"}",
           j->session,j->appid,j->origin,j->state,j->method,j->outcome,j->codes[0],j->codes[1],j->codes[2],
           (unsigned long long)j->started_at,(unsigned long long)j->ended_at,j->profile_sha256);
}
static void session_json(const RuntimeSessionReport *s)
{
    printf("{\"outcome\":%d,\"name\":\"%s\",\"found\":%d,\"index\":%u,\"frames\":%llu,\"faults\":%u,\"content\":%d,\"reason\":\"%s\",\"time\":%llu,"
           "\"ds\":[%u,%u,%llu],\"switch\":[%u,%llu],\"fx\":[%llu,%u],\"launcher_exit\":%u,\"online_failure\":%u,\"online_start_stage\":%u}",
           s->outcome,runtime_outcome_name(s->outcome),s->found,s->index,(unsigned long long)s->frames_shown,s->faults,s->content,s->reason,
           (unsigned long long)s->report_time,s->ds_summary,s->ds_mask,(unsigned long long)s->ds_unknown,s->switch_seen,(unsigned long long)s->switch_count,
           (unsigned long long)s->ds_effects,s->ds_effects_v6,(unsigned)s->launcher_exit,s->online_failure,s->online_start_stage);
}
static void options(int argc,char **argv,int from)
{
    for(int i=from;i<argc;++i) {
        const char *a=argv[i];
        if(!strcmp(a,"--no-lnc")) fake.has_lnc=0;
        else if(!strcmp(a,"--no-init")) fake.has_init=0;
        else if(!strcmp(a,"--no-system")) fake.has_system=0;
        else if(!strcmp(a,"--no-user")) fake.has_user=0;
        else if(!strcmp(a,"--no-psfwd")) fake.psfwd_mode=-1;
        else if(!strcmp(a,"--psfwd-silent")) fake.psfwd_mode=1;
        else if(!strcmp(a,"--random-fail")) fake.random_fail=1;
        else if(!strncmp(a,"--init=",7)) fake.init_code=(uint32_t)strtoul(a+7,NULL,0);
        else if(!strncmp(a,"--lnc=",6)) fake.lnc_code=(uint32_t)strtoul(a+6,NULL,0);
        else if(!strncmp(a,"--system=",9)) fake.system_code=(uint32_t)strtoul(a+9,NULL,0);
        else if(!strncmp(a,"--user-code=",12)) fake.user_code=(uint32_t)strtoul(a+12,NULL,0);
        else if(!strncmp(a,"--user=",7)) fake.user=(int32_t)strtol(a+7,NULL,0);
        else if(!strncmp(a,"--now=",6)) fake.now=strtoull(a+6,NULL,0);
        else if(!strncmp(a,"--psfwd=",8)) {unsigned s,x,y;sscanf(a+8,"%u:%x:%x",&s,&x,&y);fake.psfwd_stage=s;fake.psfwd_codes[0]=x;fake.psfwd_codes[1]=y;}
    }
}
int main(int argc,char **argv)
{
    if(argc<2) return 2;
    const char *c=argv[1];
    if(!strcmp(c,"start")&&argc>=5) {
        /* start <private_root> <appid> <origin> [options] */
        app_paths_set_roots_for_test(argv[2],NULL,NULL,NULL,NULL);
        options(argc,argv,5);
        RuntimeLaunchBackend b=backend();
        RuntimeLaunchRequest q;memset(&q,0,sizeof(q));q.appid=(uint32_t)strtoul(argv[3],NULL,10);q.origin=atoi(argv[4]);
        strcpy(q.profile_sha256,"ab");
        for(int i=5;i<argc;++i) if(!strncmp(argv[i],"--title=",8)) q.runtime_title=argv[i]+8; else if(!strncmp(argv[i],"--return=",9)) q.return_title=argv[i]+9;
        for(int i=5;i<argc;++i){
            if(!strncmp(argv[i],"--dir=",6))q.runtime_dir=argv[i]+6;
            if(!strncmp(argv[i],"--exec=",7))exec_code=(uint32_t)strtoul(argv[i]+7,NULL,0);
            if(!strcmp(argv[i],"--replace"))replace_image=1;
            if(!strcmp(argv[i],"--no-exec"))b.load_exec=NULL;
        }
        RuntimeLaunchResult r;errno=0;int rc=runtime_launch_start(&b,&q,&r);int error=errno;
        RuntimeJournal j;memset(&j,0,sizeof(j));int jr=r.session[0]?runtime_journal_read(r.session,&j):1;
        printf("{\"rc\":%d,\"errno\":%d,\"accepted\":%d,\"queued\":%d,\"method\":%d,\"codes\":[%u,%u,%u],\"user_code\":%u,\"session\":\"%s\",\"calls\":[%s],\"journal_rc\":%d,\"journal\":",
               rc,rc?error:0,r.accepted,r.queued,r.method,r.codes[0],r.codes[1],r.codes[2],r.user_code,r.session,calls,jr);
        journal_json(&j);printf(",\"before_exec\":%d,\"exec_code\":%u,\"stored_code\":%u",before_exec,r.codes[3],j.codes[3]);printf(",\"managed_end\":%llu}\n",managed());return 0;
    }
    if(!strcmp(c,"argv")&&argc>=5) {
        char storage[RUNTIME_LAUNCH_ARGS][RUNTIME_LAUNCH_ARG_SIZE];const char *words[RUNTIME_LAUNCH_ARGS+1];
        int n=runtime_launch_build_argv((uint32_t)strtoul(argv[2],NULL,10),atoi(argv[3]),argv[4],argc>5?argv[5]:NULL,storage,words);
        printf("{\"n\":%d,\"words\":[",n);for(int i=0;i<n;++i) printf("%s\"%s\"",i?",":"",words[i]);
        printf("],\"terminated\":%d}\n",n>=0?words[n]==NULL:1);return 0;
    }
    if(!strcmp(c,"titles")) {for(int i=2;i<argc;++i) printf("%s%d",i>2?" ":"",runtime_launch_title_valid(argv[i]));printf("\n");return 0;}
    if(!strcmp(c,"appargs")) {
        RuntimeAppArgs a;int rc=runtime_launch_parse_app_args(argc-2,argv+2,&a);
        printf("{\"rc\":%d,\"appid\":%u,\"exit\":%d}\n",rc,a.appid,a.exit_after_game);return 0;
    }
    if(!strcmp(c,"returnargs")) {
        RuntimeReturnArgs a;int rc=runtime_launch_parse_return(argc-2,argv+2,&a);
        printf("{\"rc\":%d,\"from\":%d,\"session\":\"%s\",\"has_exit\":%d,\"exit\":%d,\"home\":%d}\n",rc,a.from_runtime,a.session,a.has_exit,a.exit_code,a.home);return 0;
    }
    if(!strcmp(c,"classify")&&argc>=5) {
        char *doc=NULL;size_t n=0;if(runtime_read_file(argv[2],1<<24,&doc,&n)) return 3;
        RuntimeSessionReport s;int rc=runtime_session_classify(doc,n,(uint32_t)strtoul(argv[3],NULL,10),strtoull(argv[4],NULL,10),&s);
        memory_free(doc);printf("{\"rc\":%d,\"report\":",rc);session_json(&s);printf(",\"managed_end\":%llu}\n",managed());return 0;
    }
    if(!strcmp(c,"find")&&argc>=5) {
        RuntimeSessionReport s;int rc=runtime_session_find(argv[2],(uint32_t)strtoul(argv[3],NULL,10),strtoull(argv[4],NULL,10),&s);
        printf("{\"rc\":%d,\"report\":",rc);session_json(&s);printf(",\"managed_end\":%llu}\n",managed());return 0;
    }
    if(!strcmp(c,"recover")&&argc>=4) {
        /* recover <private_root> <prospero_root> [now] [return words...] */
        app_paths_set_roots_for_test(argv[2],NULL,NULL,argv[3],NULL);
        if(argc>=5) fake.now=strtoull(argv[4],NULL,10);
        RuntimeLaunchBackend b=backend();RuntimeReturnArgs a;int from=argc>5?runtime_launch_parse_return(argc-5,argv+5,&a):0;
        RuntimeJournal j;RuntimeSessionReport s;memset(&j,0,sizeof(j));memset(&s,0,sizeof(s));
        int rc=runtime_launch_recover(&b,from?&a:NULL,&j,&s);
        printf("{\"rc\":%d,\"journal\":",rc);journal_json(&j);printf(",\"session\":");session_json(&s);printf(",\"managed_end\":%llu}\n",managed());return 0;
    }
    if(!strcmp(c,"journal")&&argc>=4) {
        /* journal <private_root> <count>: write count entries (appid i, started i), prune, list */
        app_paths_set_roots_for_test(argv[2],NULL,NULL,NULL,NULL);
        int count=atoi(argv[3]),ok=0;
        for(int i=1;i<=count;++i) {
            RuntimeJournal j;memset(&j,0,sizeof(j));
            snprintf(j.session,sizeof(j.session),"%08x-0000-4000-8000-000000000000",(unsigned)i);
            j.appid=(uint32_t)i;j.started_at=(uint64_t)(1000+i);j.state=i==3?RUNTIME_STATE_LAUNCHED:RUNTIME_STATE_ENDED;
            ok+=runtime_journal_write(&j)==0;
            if(i%4==0) (void)runtime_journal_prune();
        }
        int pruned=runtime_journal_prune();
        RuntimeJournal p;int pending=runtime_journal_pending(&p);
        printf("{\"written\":%d,\"pruned\":%d,\"pending\":%d,\"pending_appid\":%u,\"managed_end\":%llu}\n",ok,pruned,pending,pending?0:p.appid,managed());
        return 0;
    }
    if(!strcmp(c,"journal-read")&&argc>=4) {
        app_paths_set_roots_for_test(argv[2],NULL,NULL,NULL,NULL);
        RuntimeJournal j;int rc=runtime_journal_read(argv[3],&j);
        printf("{\"rc\":%d,\"journal\":",rc);if(!rc)journal_json(&j);else printf("null");printf(",\"managed_end\":%llu}\n",managed());return 0;
    }
    return 2;
}
