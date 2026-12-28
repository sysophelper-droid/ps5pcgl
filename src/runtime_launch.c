/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Wine host via LoadExec or legacy title, launch journal and session recovery | Host Wine przez LoadExec lub osobny tytuł, dziennik startu i odzyskiwanie sesji
 * Launch sequencing after Playden's TitleBackend (GPL-3.0-or-later, pattern
 * only) and the prospero-win argv/session-log contracts (LGPL-2.1-or-later). */
#include "runtime_launch.h"
#include "steam_online_stage.h"
#include "game_id.h"
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

_Static_assert(sizeof(RuntimeLaunchParameters)==32,"LaunchParameters ABI");
_Static_assert(offsetof(RuntimeLaunchParameters,crash_report)==16,"LaunchParameters crash_report");
_Static_assert(offsetof(RuntimeLaunchParameters,check_flag)==24,"LaunchParameters check_flag");
enum { LOG_LIMIT=4*1024*1024, SESSIONS=8, PATH=APP_PATHS_MAX };

int runtime_launch_title_valid(const char *t)
{
    if(!t||strlen(t)!=9) return 0;
    for(unsigned i=0;i<9;++i) if(i<4?(t[i]<'A'||t[i]>'Z'):(t[i]<'0'||t[i]>'9')) return 0;
    return 1;
}
static int session_valid(const char *s)
{
    if(!s||strlen(s)!=36) return 0;
    for(unsigned i=0;i<36;++i) {
        char c=s[i];
        if(i==8||i==13||i==18||i==23){if(c!='-')return 0;}
        else if(!((c>='0'&&c<='9')||(c>='a'&&c<='f'))) return 0;
    }
    return 1;
}
int runtime_launch_build_argv(uint32_t appid,int origin,const char *session,const char *return_title,
                              char storage[RUNTIME_LAUNCH_ARGS][RUNTIME_LAUNCH_ARG_SIZE],const char *argv[RUNTIME_LAUNCH_ARGS+1])
{
    if(!appid||!storage||!argv||(origin!=RUNTIME_ORIGIN_LIBRARY&&origin!=RUNTIME_ORIGIN_TILE)||!session_valid(session)) return -1;
    if(!return_title) return_title=APP_PATHS_TITLE_ID;
    if(!runtime_launch_title_valid(return_title)) return -1;
    int n=0;
    char stem[GAME_ID_STEM_MAX];if(game_id_stem(appid,stem,sizeof(stem))<0) return -1;
    snprintf(storage[n++],RUNTIME_LAUNCH_ARG_SIZE,"profile=%s",stem);
    snprintf(storage[n++],RUNTIME_LAUNCH_ARG_SIZE,"session=%s",session);
    if(origin==RUNTIME_ORIGIN_LIBRARY) snprintf(storage[n++],RUNTIME_LAUNCH_ARG_SIZE,"return=%s",return_title);
    else snprintf(storage[n++],RUNTIME_LAUNCH_ARG_SIZE,"exit=1");
    for(int i=0;i<n;++i) argv[i]=storage[i];
    argv[n]=NULL;
    return n;
}
static int accepted_code(uint32_t code){return !(code&0x80000000u)||code==RUNTIME_LAUNCH_QUEUED;}
static void make_session(const RuntimeLaunchBackend *b,char out[37])
{
    unsigned char r[16];static const char x[]="0123456789abcdef";
    if(!b->random||b->random(b->context,r,sizeof(r))) {
        /* No entropy source: the session id only correlates our own journal
         * with the runtime log, it is not a secret. */
        uint64_t t=b->now?b->now(b->context):0;static unsigned counter;
        for(unsigned i=0;i<16;++i) r[i]=(unsigned char)((t>>(8*(i&7)))^(++counter*131u)^(i*29u));
    }
    r[6]=(unsigned char)((r[6]&0x0f)|0x40);r[8]=(unsigned char)((r[8]&0x3f)|0x80);
    for(unsigned i=0,k=0;i<16;++i){if(i==4||i==6||i==8||i==10)out[k++]='-';out[k++]=x[r[i]>>4];out[k++]=x[r[i]&15];}
    out[36]=0;
}
static uint64_t now_of(const RuntimeLaunchBackend *b){if(b&&b->now)return b->now(b->context);time_t t=time(NULL);return t>0?(uint64_t)t:0;}

int runtime_launch_init(void)
{
    char app0[PATH],host[PATH],dir[PATH];struct stat st;
    /* The host is found through /app0 or the first sandbox, else in the installed folder itself (after the grant
     * /app0 is hidden and the console may use a later sandbox number); LoadExec still gets the literal /app0/pw.bin. */
    int found=!app_paths_app0(app0,sizeof(app0))&&snprintf(host,sizeof(host),"%s/pw.bin",app0)<(int)sizeof(host)&&
              !stat(host,&st)&&S_ISREG(st.st_mode);
    if(!found)found=!stat(APP_PATHS_HOMEBREW "/" APP_PATHS_TITLE_ID "/pw.bin",&st)&&S_ISREG(st.st_mode);
    /* Repair exec bits: a deploy over the web file manager may not set them (the old runtime check does the same). */
    if(app_paths_root_kind()!=APP_ROOT_DATA||!found||
       app_paths_build(APP_PATH_RUNTIME_PRIVATE,0,PS5PCGL_PRIVATE_RUNTIME_VERSION,dir,sizeof(dir))||
       runtime_check(dir,RUNTIME_CHECK_PRIVATE|RUNTIME_CHECK_REPAIR_EXEC,NULL)!=RUNTIME_STATUS_OK)return app_paths_select_runtime(NULL);
    return app_paths_select_runtime(PS5PCGL_PRIVATE_RUNTIME_VERSION);
}

int runtime_launch_start(const RuntimeLaunchBackend *b,const RuntimeLaunchRequest *q,RuntimeLaunchResult *out)
{
    RuntimeLaunchResult local;RuntimeLaunchResult *r=out?out:&local;memset(r,0,sizeof(*r));
    if(!b||!q||!q->appid||(q->origin!=RUNTIME_ORIGIN_LIBRARY&&q->origin!=RUNTIME_ORIGIN_TILE)){errno=EINVAL;return -1;}
    const char *title=q->runtime_title?q->runtime_title:APP_PATHS_RUNTIME_TITLE_ID;
    if(!runtime_launch_title_valid(title)||(q->return_title&&!runtime_launch_title_valid(q->return_title))){errno=EINVAL;return -1;}
    if(q->runtime_dir&&(!app_paths_runtime_valid(q->runtime_dir)||(q->return_title&&strcmp(q->return_title,APP_PATHS_TITLE_ID)))){errno=EINVAL;return -1;}
    make_session(b,r->session);
    char storage[RUNTIME_LAUNCH_ARGS][RUNTIME_LAUNCH_ARG_SIZE];const char *argv[RUNTIME_LAUNCH_ARGS+1];
    /* In-title host: a game a Home tile started comes back to the app too (2026-12-13), which settles the session at once
     * (playtime, Cloud) and stays open; ending the title from a tile session left the shell refusing later tile starts. */
    int argc=runtime_launch_build_argv(q->appid,q->runtime_dir?RUNTIME_ORIGIN_LIBRARY:q->origin,r->session,q->return_title,storage,argv);
    if(argc<0){errno=EINVAL;return -1;}
    RuntimeJournal j;memset(&j,0,sizeof(j));
    memcpy(j.session,r->session,sizeof(j.session));j.appid=q->appid;j.origin=q->origin;j.state=RUNTIME_STATE_LAUNCHING;
    if(q->runtime_dir){
        int n=snprintf(storage[argc],sizeof(storage[argc]),"runtime=%s",q->runtime_dir);
        if(n<0||n>=RUNTIME_LAUNCH_ARG_SIZE){errno=E2BIG;return -1;}
        argv[argc]=storage[argc];argv[argc+1]=NULL;
        j.state=RUNTIME_STATE_LAUNCHED;j.method=RUNTIME_METHOD_LOADEXEC;
    }
    j.started_at=now_of(b);
    if(memchr(q->profile_sha256,0,sizeof(q->profile_sha256))) memcpy(j.profile_sha256,q->profile_sha256,sizeof(j.profile_sha256));
    (void)runtime_journal_prune();
    /* The journal entry must exist before the system closes this app. */
    if(runtime_journal_write(&j)) {int error=errno;diag_emit(DIAG_RUNTIME_FAILED,501,error);errno=error;return -1;}
    diag_emit(DIAG_RUNTIME_STAGE,500,q->origin);
    if(q->runtime_dir){
        /* R1b: the sandbox path is for stat only. The literal /app0 path is mandatory. */
        r->method=j.method;
        if(b->load_exec&&q->on_launch)q->on_launch(q->launch_context,r->session);
        diag_emit(DIAG_RUNTIME_STAGE,504,q->origin);
        uint32_t code=b->load_exec?b->load_exec(b->context,"/app0/pw.bin",argv):0x80000001u;
        r->codes[3]=j.codes[3]=code;j.state=RUNTIME_STATE_FAILED;j.outcome=RUNTIME_OUTCOME_START_FAILED;j.ended_at=now_of(b);
        if(runtime_journal_write(&j))diag_emit(DIAG_RUNTIME_FAILED,502,errno);
        diag_emit(DIAG_RUNTIME_FAILED,504,(int)code);errno=b->load_exec?EIO:ENOSYS;return -1;
    }
    int32_t user=-1;
    r->user_code=b->foreground_user?b->foreground_user(b->context,&user):0x80000001u;
    int have_user=!r->user_code&&user>=0;
    if(have_user&&b->lnc_launch) {
        uint32_t init=b->lnc_initialize?b->lnc_initialize(b->context):0;
        if(init&&init!=RUNTIME_LAUNCH_ALREADY_INITIALIZED) r->codes[0]=init;
        else {
            RuntimeLaunchParameters p={sizeof(RuntimeLaunchParameters),(uint32_t)user,0,0,0};
            r->codes[0]=b->lnc_launch(b->context,title,argv,&p);
            if(accepted_code(r->codes[0])) r->method=RUNTIME_METHOD_LNC;
        }
    }
    if(!r->method&&have_user&&b->system_launch) {
        /* Native big-app handoff needs SkipLaunchCheck after a root grant (Playden). */
        RuntimeLaunchParameters p={sizeof(RuntimeLaunchParameters),(uint32_t)user,0,0,1};
        r->codes[1]=b->system_launch(b->context,title,argv,&p);
        if(accepted_code(r->codes[1])) r->method=RUNTIME_METHOD_SYSTEM;
    }
    if(!r->method&&b->psfwd_launch) {
        uint32_t stage=0xffffffffu,codes[2]={0,0};
        if(!b->psfwd_launch(b->context,title,argc,argv,&stage,codes)) {
            r->codes[2]=stage==0?0:codes[1]?codes[1]:codes[0];
            if(stage==0||(stage==3&&codes[0]==RUNTIME_LAUNCH_QUEUED&&codes[1]==RUNTIME_LAUNCH_QUEUED)) r->method=RUNTIME_METHOD_PSFWD;
            if(stage==3&&codes[0]==RUNTIME_LAUNCH_QUEUED) r->codes[2]=RUNTIME_LAUNCH_QUEUED;
        } else r->codes[2]=0xffffffffu;
    }
    r->accepted=r->method!=RUNTIME_METHOD_NONE;
    r->queued=r->accepted&&r->codes[r->method-1]==RUNTIME_LAUNCH_QUEUED;
    j.method=r->method;memcpy(j.codes,r->codes,sizeof(j.codes));
    j.state=r->accepted?RUNTIME_STATE_LAUNCHED:RUNTIME_STATE_FAILED;
    if(!r->accepted) {j.ended_at=now_of(b);j.outcome=RUNTIME_OUTCOME_START_FAILED;}
    int journal=runtime_journal_write(&j),error=errno;
    if(r->accepted&&q->on_launch)q->on_launch(q->launch_context,r->session);
    if(r->accepted) {diag_emit(DIAG_RUNTIME_STAGE,500+r->method,r->queued);if(journal)diag_emit(DIAG_RUNTIME_FAILED,502,error);return 0;}
    uint32_t last=r->codes[2]?r->codes[2]:r->codes[1]?r->codes[1]:r->codes[0]?r->codes[0]:r->user_code;
    diag_emit(DIAG_RUNTIME_FAILED,500,(int)last);
    errno=have_user?EPERM:ESRCH;return -1;
}

/* ---- argv of our app ------------------------------------------------------------- */
static int parse_appid(const char *s,uint32_t *out)
{
    uint64_t v=0;
    if(!s||!*s||*s=='0'||strlen(s)>10) return -1;
    for(;*s;++s){if(*s<'0'||*s>'9')return -1;v=v*10+(uint64_t)(*s-'0');}
    if(!v||v>0xffffffffu) return -1;
    *out=(uint32_t)v;return 0;
}
int runtime_launch_parse_app_args(int argc,char *const *argv,RuntimeAppArgs *out)
{
    if(!out) return -1;
    memset(out,0,sizeof(*out));int launch=0;
    for(int i=0;argv&&i<argc;++i) {
        const char *w=argv[i];
        if(!w) continue;
        if(!strcmp(w,"--exit-after-game")) out->exit_after_game=1;
        else if(!strcmp(w,"--launch")||!strncmp(w,"--launch=",9)) {
            const char *v=w[8]=='='?w+9:(i+1<argc?argv[++i]:NULL);
            /* <key>:<local id> of a provider (psfwd_forwarder_json): steam:<appid>, epic:/gog:/local:<n>. */
            const char *colon=v?strchr(v,':'):NULL;unsigned provider=PROVIDER_COUNT;uint32_t local=0;
            for(unsigned p=0;colon&&p<PROVIDER_COUNT;++p){const char *k=game_id_provider_key(p);if(strlen(k)==(size_t)(colon-v)&&!strncmp(v,k,(size_t)(colon-v)))provider=p;}
            if(provider==PROVIDER_COUNT||parse_appid(colon+1,&local)||local>GAME_ID_LOCAL_MAX){memset(out,0,sizeof(*out));return -1;}
            out->appid=((uint32_t)provider<<28)|local;
            launch=1;
        }
    }
    if(!launch) out->exit_after_game=0;
    return launch;
}
int runtime_launch_parse_return(int argc,char *const *argv,RuntimeReturnArgs *out)
{
    if(!out) return -1;
    memset(out,0,sizeof(*out));
    for(int i=0;argv&&i<argc;++i) {
        const char *w=argv[i];
        if(!w) continue;
        if(!strcmp(w,"from=prospero-win")) out->from_runtime=1;
        else if(!strcmp(w,"home=1")) out->home=1;
        else if(!strncmp(w,"session=",8)&&session_valid(w+8)) memcpy(out->session,w+8,37);
        else if(!strncmp(w,"exit=",5)) {
            const char *v=w+5;char *end=NULL;
            if(!strcmp(v,"unknown")) continue;
            long code=strtol(v,&end,10);
            if(*v&&end&&!*end&&code>=-2147483647L&&code<=2147483647L){out->has_exit=1;out->exit_code=(int)code;}
        }
    }
    if(!out->from_runtime) {out->session[0]=0;out->has_exit=0;out->home=0;}
    return out->from_runtime;
}

/* ---- journal ----------------------------------------------------------------------- */
static const char *const states[]={"launching","launched","failed","ended"};
static const char *const methods[]={"none","lnc","system","psfwd","loadexec"};
static const char *const outcomes[RUNTIME_OUTCOME_COUNT]={"unknown","clean","crash","no-frame","close-timeout","start-failed","no-log"};
const char *runtime_outcome_name(int o){return o>=0&&o<RUNTIME_OUTCOME_COUNT?outcomes[o]:"unknown";}
static int lookup(const char *const *names,int count,const char *value){for(int i=0;i<count;++i)if(!strcmp(names[i],value))return i;return -1;}
static int journal_dir(char out[PATH])
{
    if(app_paths_build(APP_PATH_LAUNCH,0,NULL,out,PATH)) return -1;
    struct stat st;
    if(lstat(out,&st)) {if(errno!=ENOENT||mkdir(out,0700))return errno==EEXIST?0:-1;return 0;}
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    return 0;
}
int runtime_journal_write(const RuntimeJournal *j)
{
    char dir[PATH],path[PATH],text[1024];size_t used=0;
    if(!j||!session_valid(j->session)||!j->appid||j->state<0||j->state>3||j->method<0||j->method>RUNTIME_METHOD_LOADEXEC||j->outcome<0||j->outcome>=RUNTIME_OUTCOME_COUNT){errno=EINVAL;return -1;}
    if(journal_dir(dir)||snprintf(path,sizeof(path),"%s/%s.json",dir,j->session)>=(int)sizeof(path)) return -1;
    int n=snprintf(text,sizeof(text),"{\"format\":\"ps5pcgl-launch/1\",\"session\":\"%s\",\"appid\":%u,\"origin\":\"%s\",\"profile_sha256\":",
                   j->session,j->appid,j->origin==RUNTIME_ORIGIN_TILE?"tile":"library");
    if(n<0||(size_t)n>=sizeof(text)){errno=E2BIG;return -1;}
    used=(size_t)n;
    if(runtime_json_put_string(text,sizeof(text),&used,j->profile_sha256)){errno=E2BIG;return -1;}
    char extra[16]="";if(j->method==RUNTIME_METHOD_LOADEXEC)snprintf(extra,sizeof(extra),",%u",j->codes[3]);
    n=snprintf(text+used,sizeof(text)-used,",\"started_at\":%llu,\"state\":\"%s\",\"method\":\"%s\",\"codes\":[%u,%u,%u%s],\"ended_at\":%llu,\"outcome\":\"%s\"}\n",
               (unsigned long long)j->started_at,states[j->state],methods[j->method],j->codes[0],j->codes[1],j->codes[2],extra,
               (unsigned long long)j->ended_at,outcomes[j->outcome]);
    if(n<0||(size_t)n>=sizeof(text)-used){errno=E2BIG;return -1;}
    used+=(size_t)n;
    return runtime_write_atomic(path,text,used,0600)<0?-1:0;
}
static int journal_parse(const char *s,size_t n,RuntimeJournal *j)
{
    size_t v,cursor,item;char text[80];uint64_t u;
    memset(j,0,sizeof(*j));
    if(runtime_json_validate(s,n)) return -1;
    if(runtime_json_find(s,n,0,"format",&v)||runtime_json_string(s,n,v,text,sizeof(text))||
       (strcmp(text,"ps5pcgl-launch/1")&&strcmp(text,"ps5steam-launch/1"))) return -1;   /* the old name: journals of builds before item 67 */
    if(runtime_json_find(s,n,0,"session",&v)||runtime_json_string(s,n,v,j->session,sizeof(j->session))||!session_valid(j->session)) return -1;
    if(runtime_json_find(s,n,0,"appid",&v)||runtime_json_u64(s,n,v,&u)||!u||u>0xffffffffu) return -1;
    j->appid=(uint32_t)u;
    if(runtime_json_find(s,n,0,"origin",&v)||runtime_json_string(s,n,v,text,sizeof(text))) return -1;
    if(!strcmp(text,"tile")) j->origin=RUNTIME_ORIGIN_TILE; else if(strcmp(text,"library")) return -1;
    if(runtime_json_find(s,n,0,"profile_sha256",&v)||runtime_json_string(s,n,v,j->profile_sha256,sizeof(j->profile_sha256))) return -1;
    if(runtime_json_find(s,n,0,"started_at",&v)||runtime_json_u64(s,n,v,&j->started_at)) return -1;
    if(runtime_json_find(s,n,0,"ended_at",&v)||runtime_json_u64(s,n,v,&j->ended_at)) return -1;
    if(runtime_json_find(s,n,0,"state",&v)||runtime_json_string(s,n,v,text,sizeof(text))||(j->state=lookup(states,4,text))<0) return -1;
    if(runtime_json_find(s,n,0,"method",&v)||runtime_json_string(s,n,v,text,sizeof(text))||(j->method=lookup(methods,RUNTIME_METHOD_LOADEXEC+1,text))<0) return -1;
    if(runtime_json_find(s,n,0,"outcome",&v)||runtime_json_string(s,n,v,text,sizeof(text))||(j->outcome=lookup(outcomes,RUNTIME_OUTCOME_COUNT,text))<0) return -1;
    if(runtime_json_find(s,n,0,"codes",&v)||s[v]!='[') return -1;
    cursor=v;
    for(unsigned i=0;i<(j->method==RUNTIME_METHOD_LOADEXEC?4u:3u);++i){if(runtime_json_next(s,n,&cursor,&item)!=1||runtime_json_u64(s,n,item,&u)||u>0xffffffffu)return -1;j->codes[i]=(uint32_t)u;}
    return runtime_json_next(s,n,&cursor,&item)==0?0:-1;
}
int runtime_journal_read(const char *session,RuntimeJournal *j)
{
    char dir[PATH],path[PATH],*doc=NULL;size_t n=0;
    if(!j||!session_valid(session)){errno=EINVAL;return -1;}
    if(app_paths_build(APP_PATH_LAUNCH,0,NULL,dir,sizeof(dir))||snprintf(path,sizeof(path),"%s/%s.json",dir,session)>=(int)sizeof(path)) return -1;
    int rc=runtime_read_file(path,RUNTIME_LAUNCH_JOURNAL_LIMIT,&doc,&n);
    if(rc) return rc;
    rc=journal_parse(doc,n,j)||strcmp(j->session,session)?-1:0;
    if(rc) errno=EINVAL;
    memory_free(doc);return rc;
}
typedef struct {char session[37];uint64_t started_at;} Listed;
static int list_journal(Listed *items,unsigned capacity,unsigned *count,char dir[PATH])
{
    *count=0;
    if(app_paths_build(APP_PATH_LAUNCH,0,NULL,dir,PATH)) return -1;
    AppDir *d=app_dir_open(dir);
    if(!d) return errno==ENOENT?0:-1;
    const char *e;
    while((e=app_dir_next(d,NULL))) {
        size_t k=strlen(e);
        if(k!=41||strcmp(e+36,".json")) continue;
        char session[37];memcpy(session,e,36);session[36]=0;
        RuntimeJournal j;
        if(!session_valid(session)||runtime_journal_read(session,&j)) continue;
        if(*count<capacity){memcpy(items[*count].session,session,37);items[*count].started_at=j.started_at;++*count;}
        else {
            /* Keep the newest: replace the oldest listed if this one is newer. */
            unsigned oldest=0;for(unsigned i=1;i<capacity;++i) if(items[i].started_at<items[oldest].started_at) oldest=i;
            if(j.started_at>items[oldest].started_at){memcpy(items[oldest].session,session,37);items[oldest].started_at=j.started_at;}
        }
    }
    app_dir_close(d);return 0;
}
int runtime_journal_pending(RuntimeJournal *out)
{
    Listed items[64];unsigned count=0;char dir[PATH];
    if(!out){errno=EINVAL;return -1;}
    if(list_journal(items,64,&count,dir)) return -1;
    int found=0;
    for(unsigned i=0;i<count;++i) {
        RuntimeJournal j;
        if(runtime_journal_read(items[i].session,&j)||(j.state!=RUNTIME_STATE_LAUNCHING&&j.state!=RUNTIME_STATE_LAUNCHED)) continue;
        if(!found||j.started_at>out->started_at){*out=j;found=1;}
    }
    return found?0:1;
}
int runtime_journal_prune(void)
{
    char dir[PATH];
    AppDir *d;
    if(app_paths_build(APP_PATH_LAUNCH,0,NULL,dir,sizeof(dir))) return -1;
    for(int round=0;round<64;++round) {
        unsigned total=0;char oldest[37]="";uint64_t oldest_at=UINT64_MAX;
        if(!(d=app_dir_open(dir))) return errno==ENOENT?0:-1;
        const char *e;
        while((e=app_dir_next(d,NULL))) {
            size_t k=strlen(e);
            if(k!=41||strcmp(e+36,".json")) continue;
            char session[37];memcpy(session,e,36);session[36]=0;
            if(!session_valid(session)) continue;
            RuntimeJournal j;uint64_t at=0;
            if(!runtime_journal_read(session,&j)) at=j.started_at;
            ++total;
            if(at<oldest_at){oldest_at=at;memcpy(oldest,session,37);}
        }
        app_dir_close(d);
        if(total<RUNTIME_LAUNCH_JOURNAL_KEEP||!oldest[0]) return 0;
        char path[PATH];
        if(snprintf(path,sizeof(path),"%s/%s.json",dir,oldest)>=(int)sizeof(path)||unlink(path)) return -1;
    }
    return 0;
}

/* ---- session logs ------------------------------------------------------------------- */
static const char *field(const char *line,size_t n,const char *key,size_t *length)
{
    size_t k=strlen(key);
    for(size_t i=0;i+k<=n;++i) {
        if((i==0||line[i-1]==' ')&&!memcmp(line+i,key,k)) {
            size_t e=i+k;while(e<n&&line[e]!=' ')++e;
            *length=e-i-k;return line+i+k;
        }
    }
    return NULL;
}
static int number_of(const char *s,size_t n,uint64_t *out)
{
    uint64_t v=0;if(!n||n>19) return -1;
    for(size_t i=0;i<n;++i){if(s[i]<'0'||s[i]>'9')return -1;v=v*10+(uint64_t)(s[i]-'0');}
    *out=v;return 0;
}
static const char *contains(const char *line,size_t n,const char *word)
{
    size_t k=strlen(word);
    for(size_t i=0;i+k<=n;++i) if(!memcmp(line+i,word,k)) return line+i;
    return NULL;
}
/* "PW_WINE64 dualsense summary reads=<u> writes=<u> touch=<u> motion=<u> effects=0x<hex> light=<0/1> motors=<0/1> unknown=<u>"
 * (runtime .5, ds_summary): every field present and well formed, else the line is ignored. 0 parsed, -1 damaged.
 * effects: runtime .5 writes 1-8 hex digits (bit = code & 31), .6 exactly 16 (bit = code; docs/RUNTIME_06.md section 0). */
static int ds_summary_line(const char *m,size_t n,uint32_t *mask,uint64_t *unknown,uint64_t *effects_out,uint8_t *effects_v6)
{
    static const char *const keys[]={"reads=","writes=","touch=","motion=","light=","motors=","unknown="};
    uint64_t v[7];const char *x;size_t k;
    for(unsigned i=0;i<7;++i) if(!(x=field(m,n,keys[i],&k))||number_of(x,k,&v[i])) return -1;
    if(v[4]>1||v[5]>1) return -1;
    if(!(x=field(m,n,"effects=",&k))||k<3||(k>10&&k!=18)||x[0]!='0'||(x[1]!='x'&&x[1]!='X')) return -1;
    uint64_t effects=0;
    for(size_t i=2;i<k;++i){char c=x[i];int d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;if(d<0)return -1;effects=effects<<4|(uint64_t)d;}
    *mask=(v[0]?1u:0)|(v[1]?2u:0)|(v[5]?4u:0)|(v[4]?8u:0)|(effects?16u:0)|(v[2]?32u:0)|(v[3]?64u:0);*unknown=v[6];
    *effects_out=effects;*effects_v6=k==18;
    return 0;
}
/* Only complete records produced by pw_diagnostics.format_record. In
 * particular a Wine/child message containing the same words is not a record. */
static const char *online_record(const char *line,size_t length)
{
    const char *end=line+length;
    if(length<8||memcmp(line,"REC seq=",8))return NULL;
    const char *p=line+8,*start=p;
    while(p<end&&*p>='0'&&*p<='9')++p;
    if(p==start||*start=='0'||p-start>20||end-p<3||memcmp(p," t=",3))return NULL;
    start=p+=3;
    while(p<end&&*p>='0'&&*p<='9')++p;
    if(p==start||p-start>19||end-p<21||*p++!='.')return NULL;
    for(int i=0;i<9;++i)if(p[i]<'0'||p[i]>'9')return NULL;
    return memcmp(p+9," PW_ONLINE ",11)?NULL:p+20;
}
static int online_number(const char *p,const char *end,const char *key,unsigned max,unsigned *out)
{
    size_t n=strlen(key);uint64_t value;
    if((size_t)(end-p)<=n||memcmp(p,key,n))return 0;
    p+=n;
    if((*p=='0'&&end-p>1)||number_of(p,(size_t)(end-p),&value)||value>max)return 0;
    *out=(unsigned)value;return 1;
}
typedef struct {unsigned stage;int released,failed;} OnlineStartup;
static void online_progress(OnlineStartup *o,RuntimeSessionReport *r,const char *p,const char *end)
{
    unsigned v;
    if(o->released||r->online_failure)return;
    /* Existing status records remain authoritative even without milestones.
     * Never encode an inferred failure in the host stage field. */
    if(end-p>=16&&online_number(p,p+8,"status=",9,&v)&&online_number(p+8,end," stage=",13,&v)){
        r->online_failure=(uint8_t)(v+1);
        return;
    }
    if(online_number(p,end,"game=",1,&v)&&v==1){o->released=1;o->stage=0;return;}
    if(!o->stage){
        if(online_number(p,end,"begin=",1,&v)&&v==1)o->stage=SO_STAGE_TITLE;
        return;
    }
    if(o->stage==SO_STAGE_TITLE&&online_number(p,end,"sud=",1,&v)&&!v){o->stage=SO_STAGE_SUD;o->failed=1;}
    else if(online_number(p,end,"channel=",4095,&v))o->stage=SO_STAGE_CHANNEL;
    else if(online_number(p,end,"request=",1,&v)&&v==1)o->stage=SO_STAGE_REQUEST;
    else if(online_number(p,end,"spawned=",1,&v))o->stage=v?SO_STAGE_WAIT:SO_STAGE_LOADER;
    else if(online_number(p,end,"helper=",9,&v)){
        static const uint8_t statuses[]={SO_STAGE_READY,SO_STAGE_WAIT,SO_STAGE_WAIT,SO_STAGE_TIMEOUT,
            SO_STAGE_PROGRAM,SO_STAGE_SERVER,SO_STAGE_ENV,SO_STAGE_LOADER,SO_STAGE_PATH,SO_STAGE_EXITED};
        if(!(v==8&&o->stage==SO_STAGE_CHANNEL))o->stage=statuses[v];
    }else if(end-p>=11&&online_number(p,p+6,"wait=",5,&v)){
        unsigned ms;
        if(!online_number(p+6,end," ms=",120000,&ms))return;
        if(v==5)o->stage=SO_STAGE_RESPONSE;
        else if(v==1)o->stage=SO_STAGE_READY;
    }else if(online_number(p,end,"end=",4,&v)&&v==2)o->failed=1;
}
int runtime_session_classify(const char *text,size_t size,uint32_t appid,uint64_t not_before,RuntimeSessionReport *out)
{
    if(!text||!out||!appid) return -1;
    RuntimeSessionReport r;memset(&r,0,sizeof(r));
    size_t end=0;while(end<size&&text[end]!='\n')++end;
    size_t head=end;if(head&&text[head-1]=='\r')--head;
    const char *v;size_t k;uint64_t when=0;char id[32];
    if(game_id_stem(appid,id,sizeof(id))<0) return -1;
    if(head<12||memcmp(text,"PW_REPORT/1 ",12)) {*out=r;return 0;}
    if(!(v=field(text,head,"profile=",&k))||k!=strlen(id)||memcmp(v,id,k)) {*out=r;return 0;}
    if(!(v=field(text,head,"time=",&k))||number_of(v,k,&when)) {*out=r;return 0;}
    /* The console clock may be adjusted; a session must not predate the launch
     * by more than a few seconds, nor start long after it. */
    if(not_before&&(when+5<not_before||when>not_before+900)) {*out=r;return 0;}
    r.found=1;r.report_time=when;
    int exit_seen=0,done_failed=0,sud_refused=0;
    OnlineStartup online={0};
    for(size_t at=end+1;at<size;) {
        size_t e=at;while(e<size&&text[e]!='\n')++e;
        const char *line=text+at;size_t n=e-at;at=e+1;
        if(n&&line[n-1]=='\r') --n;
        if(n>4096) continue;
        const char *m;
        if(e<size&&(m=online_record(line,n)))online_progress(&online,&r,m,line+n);
        else if(contains(line,n,"PW_WINE64 fault signal=")) r.faults++;
        /* 1.4.5 (docs/DENUVO.md): Wine 1290 closed the game through the ordinary exit; never a clean session */
        else if(runtime_sud_refusal_line(line,n)) sud_refused=1;
        else if((m=contains(line,n,"wine-ps5: hand-off to "))) {
            static const char ended[]=": this program ends and the title starts it";
            if((size_t)(line+n-m)>=sizeof(ended)-1&&!memcmp(line+n-(sizeof(ended)-1),ended,sizeof(ended)-1))
                r.launcher_exit=1;
        } else if((m=contains(line,n,"PW_WINE64 alive "))) {
            /* Frames reach the screen through the title's sink (shown=) or, for a game that presents with Vulkan (DXVK,
             * VKD3D, Zink on RADV), straight from the driver (vk_shown= / vk_flips=, runtime .16+): any of them is a picture. */
            static const char *const counters[]={"shown=","vk_shown=","vk_flips="};uint64_t shown;size_t rest=n-(size_t)(m-line);
            for(unsigned c=0;c<3;++c) if((v=field(m,rest,counters[c],&k))&&!number_of(v,k,&shown)&&shown>r.frames_shown) r.frames_shown=shown;
        } else if((m=contains(line,n,"PW_WINE64 loading done by="))) {
            if(!contains(m,n-(size_t)(m-line),"by=no-memory")) r.content=1;
        } else if((m=contains(line,n,"PW_WINE64 session_end reason="))) {
            v=m+29;size_t rest=n-(size_t)(v-line),len=0;
            while(len<rest&&len<sizeof(r.reason)-1&&v[len]!=' '&&v[len]!='\r') ++len;
            memcpy(r.reason,v,len);r.reason[len]=0;
            for(size_t i=0;i<len;++i) if(!((r.reason[i]>='a'&&r.reason[i]<='z')||(r.reason[i]>='0'&&r.reason[i]<='9')||r.reason[i]=='-')) r.reason[i]='?';
        } else if((m=contains(line,n,"PW_WINE64 dualsense summary "))) {
            uint32_t mask=0;uint64_t unknown=0;size_t rest=n-(size_t)(m-line);
            uint64_t effects;uint8_t v6;
            if(!ds_summary_line(m+28,rest-28,&mask,&unknown,&effects,&v6)){r.ds_summary=1;r.ds_mask=mask;r.ds_unknown=unknown;r.ds_effects=effects;r.ds_effects_v6=v6;}
        } else if((m=contains(line,n,"PW_WINE64 input switch count="))) {
            uint64_t count;size_t rest=n-(size_t)(m-line);
            if((v=field(m+23,rest-23,"count=",&k))&&!number_of(v,k,&count)){r.switch_seen=1;r.switch_count=count;}
        } else if(contains(line,n,"PW_WINE64 exit ")) exit_seen=1;
        else if((m=contains(line,n,"PW_WINE64 done status="))) {
            const char *s=m+22;size_t rest=n-(size_t)(s-line);
            if(!(rest>=1&&s[0]=='0'&&(rest==1||s[1]==' '||s[1]=='\r'))) done_failed=1;
        }
    }
    if(r.frames_shown) r.content=1;
    if(online.stage&&r.online_failure<=1&&(r.faults||r.online_failure||online.failed||!strcmp(r.reason,"start-failed")))
        r.online_start_stage=(uint8_t)online.stage;
    if(r.online_failure||r.online_start_stage)r.outcome=RUNTIME_OUTCOME_START_FAILED;
    else if(r.faults||sud_refused) r.outcome=RUNTIME_OUTCOME_CRASH;   /* session_reason.c then names it "sud-refused" */
    else if(!strcmp(r.reason,"start-failed")||(done_failed&&!r.content)) r.outcome=RUNTIME_OUTCOME_START_FAILED;
    else if(!strcmp(r.reason,"close-timeout")) r.outcome=RUNTIME_OUTCOME_CLOSE_TIMEOUT;
    else if(exit_seen||!strcmp(r.reason,"wine-exit")||!strcmp(r.reason,"wine64-exit")) r.outcome=r.content?RUNTIME_OUTCOME_CLEAN:RUNTIME_OUTCOME_NO_FRAME;
    else r.outcome=RUNTIME_OUTCOME_UNKNOWN;
    *out=r;return 0;
}
int runtime_session_find(const char *logs_dir,uint32_t appid,uint64_t started_at,RuntimeSessionReport *out)
{
    char dir[PATH],path[PATH],*doc=NULL;size_t n=0;unsigned next=0;
    if(!out||!appid){errno=EINVAL;return -1;}
    memset(out,0,sizeof(*out));
    if(logs_dir){if(strlen(logs_dir)>=sizeof(dir)){errno=ENAMETOOLONG;return -1;}strcpy(dir,logs_dir);}
    else if(app_paths_build(APP_PATH_PW_LOGS,0,NULL,dir,sizeof(dir))) return -1;
    if(snprintf(path,sizeof(path),"%s/next.txt",dir)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    if(!runtime_read_file(path,32,&doc,&n)) {
        uint64_t v=0;size_t k=0;while(k<n&&doc[k]>='0'&&doc[k]<='9')++k;
        if(!number_of(doc,k,&v)) next=(unsigned)(v%SESSIONS);
        memory_free(doc);doc=NULL;
    }
    for(unsigned step=1;step<=SESSIONS;++step) {
        unsigned index=(next+SESSIONS-step)%SESSIONS;
        if(snprintf(path,sizeof(path),"%s/session-%u.log",dir,index)>=(int)sizeof(path)) continue;
        /* Read the identity line first: most logs belong to other games. */
        int fd=open(path,O_RDONLY|O_NOFOLLOW);
        if(fd<0) continue;
        char head[256];ssize_t got=read(fd,head,sizeof(head)-1);close(fd);
        if(got<=0) continue;
        RuntimeSessionReport probe;
        if(runtime_session_classify(head,(size_t)got,appid,started_at,&probe)||!probe.found) continue;
        int rc=runtime_read_file(path,LOG_LIMIT,&doc,&n);
        if(rc<0&&errno==EFBIG) {
            /* Oversized (foreign build): classify only what the head says. */
            *out=probe;out->index=index;out->outcome=RUNTIME_OUTCOME_UNKNOWN;return 0;
        }
        if(rc) continue;
        (void)runtime_session_classify(doc,n,appid,started_at,out);
        memory_free(doc);
        out->index=index;return 0;
    }
    return 0;
}
int runtime_launch_recover(const RuntimeLaunchBackend *b,const RuntimeReturnArgs *returned,RuntimeJournal *journal,RuntimeSessionReport *report)
{
    RuntimeJournal j;RuntimeSessionReport s;memset(&s,0,sizeof(s));
    int rc=1;
    if(returned&&returned->from_runtime&&returned->session[0]) rc=runtime_journal_read(returned->session,&j);
    if(rc) rc=runtime_journal_pending(&j);
    if(rc) return rc<0?-1:1;
    if(j.state==RUNTIME_STATE_LAUNCHING||j.state==RUNTIME_STATE_LAUNCHED) {
        if(runtime_session_find(NULL,j.appid,j.started_at,&s)) memset(&s,0,sizeof(s));
        j.outcome=s.found?s.outcome:RUNTIME_OUTCOME_NO_LOG;
        if(j.outcome==RUNTIME_OUTCOME_UNKNOWN&&returned&&returned->from_runtime&&returned->has_exit)
            j.outcome=returned->exit_code==0?RUNTIME_OUTCOME_CLEAN:RUNTIME_OUTCOME_CRASH;
        j.state=RUNTIME_STATE_ENDED;j.ended_at=now_of(b);
        if(runtime_journal_write(&j)) diag_emit(DIAG_RUNTIME_FAILED,602,errno);
        diag_emit(DIAG_RUNTIME_STAGE,600+j.outcome,(int)(s.frames_shown>1000000?1000000:s.frames_shown));
    }
    if(journal) *journal=j;
    if(report) *report=s;
    return 0;
}

/* ---- console backend ------------------------------------------------------------------- */
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#include "lapy_client.h"
#include "psfwd_tile.h"
#include <sys/sysctl.h>
int sceSysmoduleLoadModuleInternal(uint32_t id);
int sceSysmoduleGetModuleHandleInternal(uint32_t id,int32_t *handle);
int sceKernelDlsym(int handle,const char *symbol,void **address);
int sceUserServiceGetForegroundUser(int32_t *user);
/* Same SystemService import as the native exit and the R1b probe. */
int sceSystemServiceLoadExec(const char *path,const char **argv);
static uint32_t native_load_exec(void *c,const char *path,const char **argv){(void)c;return (uint32_t)sceSystemServiceLoadExec(path,argv);}
typedef uint32_t (*LncInit)(void);
typedef uint32_t (*Launch)(const char *,const char **,RuntimeLaunchParameters *);
static LncInit lnc_init;static Launch lnc_launch,system_launch;static int resolved;
static void resolve(void)
{
    if(resolved) return;
    resolved=1;
    /* The static SystemService imports are null for this call path: resolve
     * from the internal module handle (0x80000010), as Playden does. */
    int (*volatile load)(uint32_t)=sceSysmoduleLoadModuleInternal;
    int (*volatile handle_of)(uint32_t,int32_t *)=sceSysmoduleGetModuleHandleInternal;
    int (*volatile lookup)(int,const char *,void **)=sceKernelDlsym;
    if(!load||!handle_of||!lookup) return;
    (void)load(0x80000010u);
    int32_t handle=-1;
    if(handle_of(0x80000010u,&handle)||handle<0) return;
    void *a=NULL,*b=NULL,*c=NULL;
    if(!lookup(handle,"sceLncUtilInitialize",&a)&&!lookup(handle,"sceLncUtilLaunchApp",&b)&&a&&b){lnc_init=(LncInit)a;lnc_launch=(Launch)b;}
    if(!lookup(handle,"sceSystemServiceLaunchApp",&c)&&c) system_launch=(Launch)c;
    diag_emit(DIAG_RUNTIME_STAGE,510,(lnc_launch?1:0)|(system_launch?2:0));
}
static uint32_t native_lnc_initialize(void *c){(void)c;resolve();return lnc_init?lnc_init():0x80000001u;}
static uint32_t native_lnc_launch(void *c,const char *t,const char **v,RuntimeLaunchParameters *p){(void)c;resolve();return lnc_launch?lnc_launch(t,v,p):0x80000001u;}
static uint32_t native_system_launch(void *c,const char *t,const char **v,RuntimeLaunchParameters *p){(void)c;resolve();return system_launch?system_launch(t,v,p):0x80000001u;}
static uint32_t native_user(void *c,int32_t *u){(void)c;return (uint32_t)sceUserServiceGetForegroundUser(u);}
static int native_psfwd(void *c,const char *t,int argc,const char *const *argv,uint32_t *stage,uint32_t codes[2])
{
    (void)c;char app0[PATH],path[PATH];char *elf=NULL;size_t n=0;
    if(!app_paths_app0(app0,sizeof(app0))&&snprintf(path,sizeof(path),"%s/psfwd/launcher.elf",app0)<(int)sizeof(path)) (void)runtime_read_file(path,PSFWD_LAUNCHER_ELF_LIMIT,&elf,&n);
    if(elf) {
        /* elfldr runs whatever it gets: only the pinned launcher build is sent. */
        unsigned char d[32];char hex[65];runtime_sha256(elf,n,d);runtime_sha256_hex(d,hex);
        if(strcmp(hex,PSFWD_LAUNCHER_SHA256)){diag_emit(DIAG_RUNTIME_FAILED,503,EBADMSG);memory_free(elf);elf=NULL;n=0;}
    }
    PsfwdReply reply;
    int rc=psfwd_launcher_launch(local_net_default(),t,argc,argv,(const unsigned char *)elf,n,&reply);
    memory_free(elf);
    if(rc&&!reply.received) return -1;
    *stage=reply.stage;codes[0]=reply.first_code;codes[1]=reply.second_code;return 0;
}
static uint64_t native_now(void *c){(void)c;time_t t=time(NULL);return t>0?(uint64_t)t:0;}
static int native_random(void *c,unsigned char *data,size_t size)
{
    (void)c;int mib[2]={CTL_KERN,KERN_ARND};
    while(size){size_t chunk=size>256?256:size,got=chunk;if(sysctl(mib,2,data,&got,NULL,0)||!got||got>chunk)return -1;data+=got;size-=got;}
    return 0;
}
static const RuntimeLaunchBackend native={NULL,native_lnc_initialize,native_lnc_launch,native_system_launch,native_user,native_psfwd,native_now,native_random,native_load_exec};
const RuntimeLaunchBackend *runtime_launch_native_backend(void){return &native;}
#else
const RuntimeLaunchBackend *runtime_launch_native_backend(void){return NULL;}
#endif
