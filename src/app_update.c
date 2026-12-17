/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): App self-update from GitHub releases: check, download, journaled swap of the app folder, rollback | Samoaktualizacja aplikacji z wydań GitHuba: sprawdzenie, pobranie, podmiana folderu aplikacji z dziennikiem, wycofanie */
/* Design, states, on-disk files and known limits: app_update.h. Every app-folder change is a rename(2) on /data; the journal
 * (<work>/journal) is written with runtime_write_atomic before each state, so a power cut leaves either the old or the new
 * file at every path and the next start finishes (state 2/3), restores (state 4) or discards (state 1) the swap. Staged
 * and backup files are checked against SHA-256 lists written by this module before they are activated or restored. No names
 * or paths reach diagnostics. */
#include "app_update.h"
#include "app_paths.h"
#include "app_version.h"
#include "memory_budget.h"
#include "release_fetch.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PARAM_REL "sce_sys/param.json"
#define PARAM_LIMIT (64u*1024u)
#define JOURNAL_MAGIC "PS5PCGL-UPDATE 1\n"
#define PROBE_NAME ".ps5pcgl-update-probe"
#define RESTORE_TMP ".ps5pcgl-update.tmp"
#define COPY_CHUNK (1u<<20)
#define LIST_FILE_LIMIT (APP_UPDATE_FILES_MAX*(APP_UPDATE_REL_MAX+88u))
#define ZIP_CD_MAX (4u*1024u*1024u)
#define NET_RETRY_SECONDS 60
#define RATE_MAX_AHEAD (24*3600)

typedef struct {char app[APP_PATHS_MAX],work[APP_PATHS_MAX];} Dirs;
/* Relative file names of a tree with sizes and (hash lists) SHA-256. */
typedef struct {char (*name)[APP_UPDATE_REL_MAX];char (*sha)[65];uint64_t *size;unsigned count;uint64_t bytes;} List;
typedef struct {AppUpdateProgress fn;void *ctx;int stage;} Relay;

static pthread_mutex_t cache_lock=PTHREAD_MUTEX_INITIALIZER,status_lock=PTHREAD_MUTEX_INITIALIZER;
static struct {int valid,rc[2];int64_t at,net_fail_at;AppUpdateInfo info[2];} cache;
static AppUpdateStatus last;
static atomic_int busy;
static char test_app[APP_PATHS_MAX],test_work[APP_PATHS_MAX];
#ifdef APP_UPDATE_TEST
static unsigned crash_at,crash_count;static int64_t clock_override;
void app_update_crash_at_for_test(unsigned n){crash_at=n;crash_count=0;}
void app_update_set_clock_for_test(int64_t seconds){clock_override=seconds;}
#define CRASH() do{if(crash_at&&++crash_count==crash_at)_exit(77);}while(0)
static int64_t now_s(void){return clock_override?clock_override:(int64_t)time(NULL);}
#else
#define CRASH() ((void)0)
static int64_t now_s(void){return (int64_t)time(NULL);}
#endif

static void status_set(int stage,int result,int error,int fetch,int http){
    pthread_mutex_lock(&status_lock);last.stage=stage;last.result=result;last.error=error;last.fetch=fetch;last.http=http;pthread_mutex_unlock(&status_lock);
}
void app_update_last_status(AppUpdateStatus *out){if(!out)return;pthread_mutex_lock(&status_lock);*out=last;pthread_mutex_unlock(&status_lock);}
static int fail(int stage,int rc){status_set(stage,rc,rc==APP_UPDATE_E_IO||rc==APP_UPDATE_E_XDEV?errno:0,0,0);return rc;}

void app_update_set_dirs_for_test(const char *app_dir,const char *work_dir){
    snprintf(test_app,sizeof(test_app),"%s",app_dir?app_dir:"");snprintf(test_work,sizeof(test_work),"%s",work_dir?work_dir:"");
    pthread_mutex_lock(&cache_lock);memset(&cache,0,sizeof(cache));pthread_mutex_unlock(&cache_lock);
}
static int join(char *out,size_t cap,const char *a,const char *b){int n=snprintf(out,cap,"%s/%s",a,b);if(n<0||(size_t)n>=cap){errno=ENAMETOOLONG;return -1;}return 0;}
static int app_dir_path(char out[APP_PATHS_MAX]){
    if(test_app[0]){snprintf(out,APP_PATHS_MAX,"%s",test_app);return 0;}
    char hb[APP_PATHS_MAX];if(app_paths_build(APP_PATH_HOMEBREW,0,NULL,hb,sizeof(hb)))return -1;
    return join(out,APP_PATHS_MAX,hb,APP_PATHS_TITLE_ID);
}
/* The work folder must be on /data next to the app folder: without a /data grant the private root is /download0. */
static int dirs_get(Dirs *d){
    if(app_dir_path(d->app))return APP_UPDATE_E_ARG;
    if(test_work[0]){snprintf(d->work,sizeof(d->work),"%s",test_work);return 0;}
    if(app_paths_root_kind()!=APP_ROOT_DATA)return APP_UPDATE_E_ROOT;
    return join(d->work,sizeof(d->work),app_paths_private_root(),APP_UPDATE_WORK_NAME)?APP_UPDATE_E_ARG:0;
}
static int wpath(char out[APP_PATHS_MAX],const Dirs *d,const char *name){return join(out,APP_PATHS_MAX,d->work,name);}

/* ---- small safe file helpers ------------------------------------------------------------------------------------ */
static int is_dir(const char *p){struct stat st;return !lstat(p,&st)&&S_ISDIR(st.st_mode);}
static int exists(const char *p){struct stat st;return !lstat(p,&st);}
/* A real folder (lstat: not a link). 0, or -1 (ENOTDIR / errno). */
static int real_dir(const char *p){struct stat st;if(lstat(p,&st))return -1;if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}return 0;}
/* Every folder between root and the last component of rel is a real folder (created 0755 with create); root too. */
static int safe_parents(const char *root,const char *rel,int create){
    char p[APP_PATHS_MAX];size_t rl=strlen(root);
    if(real_dir(root)||join(p,sizeof(p),root,rel))return -1;
    for(char *q=p+rl+1;(q=strchr(q,'/'));++q){
        *q='\0';struct stat st;
        if(lstat(p,&st)){if(errno!=ENOENT||!create||mkdir(p,0755)||lstat(p,&st))return -1;}
        if(!S_ISDIR(st.st_mode)){errno=S_ISLNK(st.st_mode)?ELOOP:ENOTDIR;return -1;}
        *q='/';
    }
    return 0;
}
/* Whole small regular file (no link, no FIFO: O_NONBLOCK) of at most limit bytes, NUL-terminated. 0, 1 absent, -1. */
static int read_small(const char *path,size_t limit,char **data,size_t *size){
    *data=NULL;*size=0;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);if(fd<0)return errno==ENOENT?1:-1;
    struct stat st;char *b=NULL;int rc=-1;
    if(fstat(fd,&st))goto done;
    if(!S_ISREG(st.st_mode)||st.st_size<0||(uint64_t)st.st_size>limit){errno=EFBIG;goto done;}
    if(!(b=memory_alloc((size_t)st.st_size+1)))goto done;
    for(size_t got=0;got<(size_t)st.st_size;){ssize_t n=read(fd,b+got,(size_t)st.st_size-got);if(n<0&&errno==EINTR)continue;if(n<=0){if(!n)errno=EIO;goto done;}got+=(size_t)n;}
    b[st.st_size]='\0';*data=b;*size=(size_t)st.st_size;b=NULL;rc=0;
    done:{int e=errno;memory_free(b);close(fd);errno=e;}return rc;
}
/* fsync of a folder; file systems that cannot sync folders (EINVAL/ENOTSUP) count as done. 0 or -1. */
static int fsync_dir(const char *p){
    int fd=open(p,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);if(fd<0)return -1;
    int rc=fsync(fd);if(rc&&(errno==EINVAL||errno==ENOTSUP||errno==EOPNOTSUPP))rc=0;
    int e=errno;close(fd);errno=e;return rc;
}
/* root and every distinct parent folder (all levels) of the listed files under root; folders that no longer exist are
 * skipped. 0, or -1 (first fsync failure). */
static int fsync_parents(const char *root,const List *l){
    char last[APP_UPDATE_REL_MAX]="";int rc=fsync_dir(root);
    for(unsigned i=0;i<l->count;++i){
        const char *slash=strrchr(l->name[i],'/');if(!slash)continue;
        size_t n=(size_t)(slash-l->name[i]);if(strlen(last)==n&&!strncmp(last,l->name[i],n))continue;
        memcpy(last,l->name[i],n);last[n]='\0';
        char a[APP_PATHS_MAX];
        for(char *q=last;(q=strchr(q,'/'));++q){*q='\0';if(!join(a,sizeof(a),root,last)&&is_dir(a)&&fsync_dir(a))rc=-1;*q='/';}
        if(!join(a,sizeof(a),root,last)&&is_dir(a)&&fsync_dir(a))rc=-1;
    }
    return rc;
}

/* ---- versions --------------------------------------------------------------------------------------------- */
static int number(const char **p,unsigned max_digits,int leading_zero_ok,uint32_t limit,uint32_t *out){
    const char *s=*p;uint32_t v=0;unsigned n=0;
    while(*s>='0'&&*s<='9'){if(++n>max_digits)return -1;v=v*10u+(uint32_t)(*s-'0');++s;}
    if(!n||v>limit||(!leading_zero_ok&&n>1&&**p=='0'))return -1;
    *p=s;*out=v;return 0;
}
static int parse3(const char *t,uint32_t *packed,int content){
    uint32_t a,b,c;const char *p=t;if(!t||!packed)return -1;
    if(number(&p,2,content,99,&a)||*p++!='.'||number(&p,3,content,999,&b)||*p++!='.'||number(&p,3,content,999,&c)||*p)return -1;
    if(content&&(p-t)!=10)return -1;   /* "MM.mmm.ppp" exactly */
    *packed=a*1000000u+b*1000u+c;return 0;
}
int app_update_parse_version(const char *text,uint32_t *packed){return parse3(text,packed,0);}
int app_update_parse_content_version(const char *text,uint32_t *packed){return parse3(text,packed,1);}
void app_update_format_version(uint32_t v,char out[16]){snprintf(out,16,"%u.%u.%u",(unsigned)(v/1000000u%100u),(unsigned)(v/1000u%1000u),(unsigned)(v%1000u));}

/* param.json of a package folder: 0 ok (title id checked, *version packed), APP_UPDATE_E_TITLE, APP_UPDATE_E_PACKAGE. */
static int read_param(const char *dir,uint32_t *version){
    char p[APP_PATHS_MAX],v[32];char *s=NULL;size_t n=0;int rc=APP_UPDATE_E_PACKAGE;size_t at,va;
    if(join(p,sizeof(p),dir,PARAM_REL)||read_small(p,PARAM_LIMIT,&s,&n))return APP_UPDATE_E_PACKAGE;
    if(runtime_json_validate(s,n))goto done;
    at=0;while(at<n&&(s[at]==' '||s[at]=='\n'||s[at]=='\r'||s[at]=='\t'))++at;
    if(at>=n||s[at]!='{')goto done;
    if(runtime_json_find(s,n,at,"titleId",&va)||runtime_json_string(s,n,va,v,sizeof(v)))goto done;
    if(strcmp(v,APP_PATHS_TITLE_ID)){rc=APP_UPDATE_E_TITLE;goto done;}
    if(runtime_json_find(s,n,at,"contentVersion",&va)||runtime_json_string(s,n,va,v,sizeof(v))||app_update_parse_content_version(v,version))goto done;
    rc=0;
    done:memory_free(s);return rc;
}
int app_update_folder_read(uint32_t *version){
    char app[APP_PATHS_MAX];uint32_t v=0;
    if(!version||app_dir_path(app)||read_param(app,&v))return -1;
    *version=v;return 0;
}
uint32_t app_update_folder_version(void){uint32_t v=0;return app_update_folder_read(&v)?0:v;}
uint32_t app_update_installed_version(void){
    uint32_t built=0,folder=0;char app[APP_PATHS_MAX];
    if(app_update_parse_version(PS5PCGL_VERSION,&built))built=0;
    if(app_dir_path(app)||read_param(app,&folder))folder=0;
    return built>folder?built:folder;
}

/* ---- release list ---------------------------------------------------------------------------------------------- */
static size_t skip_ws(const char *s,size_t n,size_t at){while(at<n&&(s[at]==' '||s[at]=='\n'||s[at]=='\r'||s[at]=='\t'))++at;return at;}
/* Required boolean: 0 read, -1 absent / not a boolean. */
static int get_bool(const char *s,size_t n,size_t obj,const char *key,int *out){
    size_t va;*out=0;return runtime_json_find(s,n,obj,key,&va)||runtime_json_bool(s,n,va,out)?-1:0;
}
static int get_string(const char *s,size_t n,size_t obj,const char *key,char *out,size_t cap){
    size_t va;return runtime_json_find(s,n,obj,key,&va)||runtime_json_string(s,n,va,out,cap)?-1:0;
}
/* Raw length of the JSON string at s[at] (decoded text is never longer). */
static int string_span(const char *s,size_t n,size_t at,size_t *raw){
    if(at>=n||s[at]!='"')return -1;
    for(size_t i=at+1;i<n;++i){if(s[i]=='\\'){++i;continue;}if(s[i]=='"'){*raw=i-at-1;return 0;}}
    return -1;
}
/* End of the (already validated) JSON value at s[at]. */
static size_t value_end(const char *s,size_t n,size_t at){
    size_t raw;if(s[at]=='"')return string_span(s,n,at,&raw)?n:at+raw+2;
    if(s[at]=='{'||s[at]=='['){
        unsigned depth=0;
        for(size_t i=at;i<n;++i){
            if(s[i]=='"'){if(string_span(s,n,i,&raw))return n;i+=raw+1;continue;}
            if(s[i]=='{'||s[i]=='[')++depth;else if((s[i]=='}'||s[i]==']')&&!--depth)return i+1;
        }
        return n;
    }
    while(at<n&&!strchr(",}] \t\r\n",s[at]))++at;
    return at;
}
/* 1 when one of keys appears more than once among the members of the object at obj (validated JSON). */
static int duplicate_keys(const char *s,size_t n,size_t obj,const char *const *keys,unsigned nkeys){
    unsigned seen[8]={0};size_t at=skip_ws(s,n,obj+1);
    while(at<n&&s[at]=='"'){
        size_t raw;char name[32];if(string_span(s,n,at,&raw))return 1;
        int named=raw<sizeof(name)&&!runtime_json_string(s,n,at,name,sizeof(name));
        for(unsigned k=0;named&&k<nkeys&&k<8;++k)if(!strcmp(name,keys[k])&&++seen[k]>1)return 1;
        at=skip_ws(s,n,at+raw+2);if(at>=n||s[at]!=':')return 1;
        at=skip_ws(s,n,value_end(s,n,skip_ws(s,n,at+1)));
        if(at<n&&s[at]==',')at=skip_ws(s,n,at+1);
    }
    return 0;
}
/* Release notes: markdown/HTML from the API -> plain UTF-8 with '\n' line breaks; tags, '\r', control characters and
 * Unicode bidi controls (U+200E/F, U+202A..E, U+2066..9) removed, invalid UTF-8 -> '?', cut on a character boundary. */
static void notes_clean(const unsigned char *in,size_t n,char *out,size_t cap,int *truncated){
    size_t o=0;*truncated=0;
    for(size_t i=0;i<n;){
        unsigned c=in[i];size_t len=1;
        if(c=='<'&&i+1<n&&(((in[i+1]|32)>='a'&&(in[i+1]|32)<='z')||in[i+1]=='/'||in[i+1]=='!')){
            size_t j=i+1;while(j<n&&in[j]!='>')++j;i=j<n?j+1:n;continue;   /* a tag: dropped (unterminated: the rest) */
        }
        if(c=='\r'){++i;continue;}
        if(c=='\t')c=' ';
        if(c<0x20&&c!='\n'){++i;continue;}
        if(c==0x7f){++i;continue;}
        if(c>=0x80){
            size_t need=c>=0xf0&&c<0xf5?4:c>=0xe0&&c<0xf0?3:c>=0xc2&&c<0xe0?2:0;int ok=need&&i+need<=n;
            for(size_t k=1;ok&&k<need;++k)if((in[i+k]&0xc0)!=0x80)ok=0;
            if(ok&&need==3&&((c==0xe0&&in[i+1]<0xa0)||(c==0xed&&in[i+1]>=0xa0)))ok=0;
            if(ok&&need==4&&((c==0xf0&&in[i+1]<0x90)||(c==0xf4&&in[i+1]>=0x90)))ok=0;
            if(ok&&need==3&&c==0xe2&&((in[i+1]==0x80&&((in[i+2]>=0xaa&&in[i+2]<=0xae)||in[i+2]==0x8e||in[i+2]==0x8f))||
                                      (in[i+1]==0x81&&in[i+2]>=0xa6&&in[i+2]<=0xa9))){i+=3;continue;}
            /* C1 controls U+0080..U+009F and U+061C ARABIC LETTER MARK (the rest of Bidi_Control is above): dropped */
            if(ok&&need==2&&((c==0xc2&&in[i+1]<=0x9f)||(c==0xd8&&in[i+1]==0x9c))){i+=2;continue;}
            if(!ok){c='?';len=1;}else len=need;
        }
        if(o+len>=cap){*truncated=1;break;}
        if(len==1)out[o++]=(char)c;else{memcpy(out+o,in+i,len);o+=len;}
        i+=len;
    }
    while(o&&(out[o-1]=='\n'||out[o-1]==' '))--o;
    out[cap?o:0]='\0';
}
static int hexdigest(const char *d,char out[65]){
    if(strncmp(d,"sha256:",7)||strlen(d)!=71)return -1;
    for(int i=0;i<64;++i){char c=d[7+i];if(c>='A'&&c<='F')c=(char)(c+32);if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return -1;out[i]=c;}
    out[64]='\0';return 0;
}
static const char *const RELEASE_KEYS[]={"tag_name","draft","prerelease","assets"},*const ASSET_KEYS[]={"name","digest","size","state"};
/* The asset named want: 0 found (info filled: asset, size, sha256), 1 no asset of that name, else APP_UPDATE_E_ASSET/E_DIGEST/E_SIZE/E_JSON. */
static int release_asset_named(const char *s,size_t n,size_t obj,const char *want,AppUpdateInfo *info){
    size_t arr,el,cur;int r;char name[64];
    if(runtime_json_find(s,n,obj,"assets",&arr)||s[arr]!='[')return APP_UPDATE_E_ASSET;
    for(cur=arr;(r=runtime_json_next(s,n,&cur,&el))==1;){
        if(s[el]!='{'||get_string(s,n,el,"name",name,sizeof(name))||strcmp(name,want))continue;
        if(duplicate_keys(s,n,el,ASSET_KEYS,4))return APP_UPDATE_E_JSON;
        char state[24],digest[96];size_t va;uint64_t size=0;
        if(get_string(s,n,el,"state",state,sizeof(state))||strcmp(state,"uploaded"))return APP_UPDATE_E_ASSET;
        if(runtime_json_find(s,n,el,"size",&va)||runtime_json_u64(s,n,va,&size)||!size)return APP_UPDATE_E_ASSET;
        if(size>APP_UPDATE_ZIP_MAX)return APP_UPDATE_E_SIZE;
        if(get_string(s,n,el,"digest",digest,sizeof(digest))||hexdigest(digest,info->sha256))return APP_UPDATE_E_DIGEST;
        snprintf(info->asset,sizeof(info->asset),"%s",want);info->size=size;return 0;
    }
    return 1;
}
/* Asset names of version v: PPSA99587-X.Y.Z.zip (stable) and PPSA99587-X.Y.Z-test.zip (prereleases: a catalogue bot that
 * follows the stable name never picks a test build, docs/APP_UPDATE.md). */
static void asset_name(char *out,size_t cap,const char *v,int test){snprintf(out,cap,"%s-%s%s.zip",APP_PATHS_TITLE_ID,v,test?"-test":"");}
/* The asset of release version v: a prerelease prefers the -test name and still takes the plain one (releases before
 * 1.4.0); a stable release only the plain one. 0 found (info filled), else APP_UPDATE_E_ASSET/E_DIGEST/E_SIZE/E_JSON. */
static int release_asset(const char *s,size_t n,size_t obj,const char *v,int pre,AppUpdateInfo *info){
    char want[48];int r=1;
    if(pre){asset_name(want,sizeof(want),v,1);r=release_asset_named(s,n,obj,want,info);}
    if(r==1){asset_name(want,sizeof(want),v,0);r=release_asset_named(s,n,obj,want,info);}
    return r==1?APP_UPDATE_E_ASSET:r;
}
int app_update_select(const char *json,size_t length,int channel,uint32_t baseline,AppUpdateInfo *info){
    if(info)memset(info,0,sizeof(*info));
    if(!json||!info||(channel!=APP_UPDATE_CHANNEL_STABLE&&channel!=APP_UPDATE_CHANNEL_TEST))return APP_UPDATE_E_ARG;
    app_update_format_version(baseline,info->current);
    if(length>APP_UPDATE_LIST_MAX)return APP_UPDATE_E_SIZE;
    if(runtime_json_validate(json,length))return APP_UPDATE_E_JSON;
    size_t at=skip_ws(json,length,0),cur=at,el,best_at=0;int r,problem=0;uint32_t best=0,problem_v=0;
    if(at>=length||json[at]!='[')return APP_UPDATE_E_JSON;
    AppUpdateInfo tmp;
    while((r=runtime_json_next(json,length,&cur,&el))==1){
        int draft,pre;char tag[24];uint32_t v;
        /* draft and prerelease must be present booleans; a repeated key makes the release ambiguous: skipped */
        if(json[el]!='{'||get_bool(json,length,el,"draft",&draft)||get_bool(json,length,el,"prerelease",&pre))continue;
        if(draft||(pre&&channel!=APP_UPDATE_CHANNEL_TEST))continue;
        if(get_string(json,length,el,"tag_name",tag,sizeof(tag))||tag[0]!='v'||app_update_parse_version(tag+1,&v)||v<=baseline)continue;
        int q=duplicate_keys(json,length,el,RELEASE_KEYS,4)?APP_UPDATE_E_JSON:0;
        if(!q)q=release_asset(json,length,el,tag+1,pre,&tmp);
        if(q){if(v>problem_v){problem=q;problem_v=v;}continue;}
        if(v>best){best=v;best_at=el;}
    }
    if(r<0)return APP_UPDATE_E_JSON;
    if(!best)return problem?problem:APP_UPDATE_NONE;
    int pre=0;(void)get_bool(json,length,best_at,"prerelease",&pre);info->prerelease=pre;
    app_update_format_version(best,info->version);snprintf(info->tag,sizeof(info->tag),"v%s",info->version);
    if(release_asset(json,length,best_at,info->version,pre,info))return APP_UPDATE_E_ASSET;
    snprintf(info->path,sizeof(info->path),"/%s/%s/releases/download/%s/%s",RELEASE_FETCH_OWNER,RELEASE_FETCH_REPO,info->tag,info->asset);
    size_t va,raw;
    if(!runtime_json_find(json,length,best_at,"body",&va)&&!string_span(json,length,va,&raw)){
        char *text=memory_alloc(raw+1);
        if(text&&!runtime_json_string(json,length,va,text,raw+1))notes_clean((const unsigned char*)text,strlen(text),info->notes,sizeof(info->notes),&info->notes_truncated);
        memory_free(text);
    }
    return APP_UPDATE_OK;
}
static int map_fetch(int rc){
    switch(rc){
    case RELEASE_FETCH_OK:return 0;
    case RELEASE_FETCH_E_NET:return APP_UPDATE_E_NET;
    case RELEASE_FETCH_E_HTTP:return APP_UPDATE_E_HTTP;
    case RELEASE_FETCH_E_SIZE:case RELEASE_FETCH_E_LIMIT:return APP_UPDATE_E_SIZE;
    case RELEASE_FETCH_E_DIGEST:return APP_UPDATE_E_DIGEST;
    case RELEASE_FETCH_E_SPACE:return APP_UPDATE_E_SPACE;
    case RELEASE_FETCH_E_CANCELLED:return APP_UPDATE_E_CANCELLED;
    case RELEASE_FETCH_E_MEMORY:return APP_UPDATE_E_MEMORY;
    case RELEASE_FETCH_E_JSON:return APP_UPDATE_E_JSON;
    default:return APP_UPDATE_E_DOWNLOAD;
    }
}
/* The work root: created 0700, must be a real folder (not a link), mode forced to 0700. */
static int work_ready(const Dirs *d){
    if(app_paths_mkdirs(d->work,0700)||real_dir(d->work)||chmod(d->work,0700))return APP_UPDATE_E_IO;
    return 0;
}
/* <work>/check.next: next allowed API request after a rate-limit answer (survives restarts). 0 when none/ignored. */
static int64_t rate_next(const Dirs *d,int64_t now){
    char p[APP_PATHS_MAX],*s=NULL,*end;size_t n;int64_t v=0;
    if(wpath(p,d,APP_UPDATE_RATE_FILE)||read_small(p,32,&s,&n))return 0;
    long long x=strtoll(s,&end,10);if(end!=s&&(*end=='\n'||!*end))v=(int64_t)x;
    memory_free(s);
    return v>now&&v<=now+RATE_MAX_AHEAD?v:0;   /* in the past or absurd (clock change, damage): ignored */
}
static atomic_int detached;   /* app_update_detached: an exit left a check running - it writes nothing any more */
void app_update_detached(void){atomic_store(&detached,1);}
static void rate_store(const Dirs *d,int64_t next){
    char p[APP_PATHS_MAX],t[32];int k=snprintf(t,sizeof(t),"%lld\n",(long long)next);
    if(atomic_load(&detached))return;
    if(!work_ready(d)&&!wpath(p,d,APP_UPDATE_RATE_FILE))(void)runtime_write_atomic(p,t,(size_t)k,0600);
}
int app_update_check(int channel,int force,AppUpdateInfo *info){
    if(info)memset(info,0,sizeof(*info));
    if(!info||(channel!=APP_UPDATE_CHANNEL_STABLE&&channel!=APP_UPDATE_CHANNEL_TEST))return APP_UPDATE_E_ARG;
    pthread_mutex_lock(&cache_lock);
    int64_t now=now_s(),age=now-cache.at;Dirs d;int dirs_rc=dirs_get(&d),have_dirs=!dirs_rc;
    /* No /data root (legacy start): no update can be installed, so no request either. */
    if(dirs_rc==APP_UPDATE_E_ROOT){pthread_mutex_unlock(&cache_lock);app_update_format_version(app_update_installed_version(),info->current);
        status_set(APP_UPDATE_STAGE_CHECK,APP_UPDATE_E_ROOT,0,0,0);return APP_UPDATE_E_ROOT;}
    if(cache.valid&&age>=0&&((cache.rc[0]==APP_UPDATE_E_RATE&&age<APP_UPDATE_RATE_BLOCK_SECONDS)||!force||age<APP_UPDATE_RECHECK_SECONDS)){
        int rc=cache.rc[channel];*info=cache.info[channel];pthread_mutex_unlock(&cache_lock);return rc;
    }
    uint32_t baseline=app_update_installed_version();
    int64_t blocked=have_dirs?rate_next(&d,now):0;
    if(blocked||(!force&&cache.net_fail_at&&now>=cache.net_fail_at&&now-cache.net_fail_at<NET_RETRY_SECONDS)){
        int rc=blocked?APP_UPDATE_E_RATE:APP_UPDATE_E_NET;app_update_format_version(baseline,info->current);
        pthread_mutex_unlock(&cache_lock);status_set(APP_UPDATE_STAGE_CHECK,rc,0,0,0);return rc;
    }
    char *body=NULL;size_t length=0;int status=0;
    status_set(APP_UPDATE_STAGE_CHECK,0,0,0,0);
    int f=release_fetch_get(RELEASE_FETCH_API_HOST,APP_UPDATE_API_PATH,APP_UPDATE_LIST_MAX,NULL,&body,&length,&status),rc;
    if(status==403||status==429)rc=APP_UPDATE_E_RATE;
    else if(f)rc=map_fetch(f);
    else if(status!=200)rc=APP_UPDATE_E_HTTP;
    else if(!body||length>APP_UPDATE_LIST_MAX)rc=APP_UPDATE_E_SIZE;
    else rc=0;
    /* release_fetch exposes no Retry-After / X-RateLimit-Reset: the fixed block applies */
    if(rc==APP_UPDATE_E_RATE&&have_dirs)rate_store(&d,now+APP_UPDATE_RATE_BLOCK_SECONDS);
    for(int c=0;c<2;++c){
        memset(&cache.info[c],0,sizeof(cache.info[c]));app_update_format_version(baseline,cache.info[c].current);
        cache.rc[c]=rc?rc:app_update_select(body,length,c,baseline,&cache.info[c]);
    }
    if(body)release_fetch_free(body);
    /* no network yet (start-up): not cached, the next automatic check waits NET_RETRY_SECONDS */
    cache.valid=rc!=APP_UPDATE_E_NET;cache.at=now;cache.net_fail_at=rc==APP_UPDATE_E_NET?now:0;
    status_set(APP_UPDATE_STAGE_CHECK,cache.rc[channel],0,f,status);
    rc=cache.rc[channel];*info=cache.info[channel];pthread_mutex_unlock(&cache_lock);return rc;
}

/* ---- trees and lists --------------------------------------------------------------------------------------------- */
static int name_ok(const char *s){
    size_t n=strlen(s);if(!n||n>=128||!strcmp(s,".")||!strcmp(s,".."))return 0;
    for(;*s;++s)if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||*s=='.'||*s=='_'||*s=='-'||*s=='+'||*s==' '))return 0;
    return 1;
}
static int rel_ok(const char *rel){
    char c[APP_UPDATE_REL_MAX];size_t n=strlen(rel);unsigned depth=0;
    if(!n||n>=sizeof(c)||rel[0]=='/')return 0;
    memcpy(c,rel,n+1);
    for(char *p=c,*q;p;p=q){q=strchr(p,'/');if(q)*q++='\0';if(!name_ok(p)||++depth>APP_UPDATE_DEPTH_MAX)return 0;}
    return 1;
}
static void list_free(List *l){memory_free(l->name);memory_free(l->sha);memory_free(l->size);memset(l,0,sizeof(*l));}
static int list_init(List *l){
    memset(l,0,sizeof(*l));
    l->name=memory_calloc(APP_UPDATE_FILES_MAX,APP_UPDATE_REL_MAX);l->sha=memory_calloc(APP_UPDATE_FILES_MAX,65);
    l->size=memory_calloc(APP_UPDATE_FILES_MAX,sizeof(uint64_t));
    if(l->name&&l->sha&&l->size)return 0;
    list_free(l);return -1;
}
static int list_find(const List *l,const char *rel){for(unsigned i=0;i<l->count;++i)if(!strcmp(l->name[i],rel))return (int)i;return -1;}
static int list_add(List *l,const char *rel,uint64_t size,const char *sha){
    if(l->count>=APP_UPDATE_FILES_MAX||!rel_ok(rel))return -1;
    snprintf(l->name[l->count],APP_UPDATE_REL_MAX,"%s",rel);l->size[l->count]=size;snprintf(l->sha[l->count],65,"%s",sha?sha:"");
    l->bytes+=size;++l->count;return 0;
}
/* Files of a tree (root must be a real folder; links are never followed). strict (staged/backup package): a link, odd
 * name or too deep -> E_PACKAGE. Otherwise (the live app folder) such entries and our own probe/temporary names are
 * skipped. Too many files -> E_LIMIT. */
static int list_tree(const char *root,const char *rel,unsigned depth,List *l,int strict){
    char dir[APP_PATHS_MAX];
    if(!rel[0]&&real_dir(root))return APP_UPDATE_E_IO;
    if(rel[0]?join(dir,sizeof(dir),root,rel):snprintf(dir,sizeof(dir),"%s",root)>=(int)sizeof(dir))return APP_UPDATE_E_LIMIT;
    AppDir *d=app_dir_open(dir);if(!d)return APP_UPDATE_E_IO;
    int rc=0;const char *e;unsigned type;
    while(!rc&&(errno=0,e=app_dir_next(d,&type))){
        if(!strcmp(e,".")||!strcmp(e,".."))continue;
        char child[APP_UPDATE_REL_MAX],full[APP_PATHS_MAX];struct stat st;
        int n=rel[0]?snprintf(child,sizeof(child),"%s/%s",rel,e):snprintf(child,sizeof(child),"%s",e);
        if(!strncmp(e,".ps5pcgl-update",15))continue;
        if(n<0||(size_t)n>=sizeof(child)||!name_ok(e)||depth>=APP_UPDATE_DEPTH_MAX){if(strict)rc=APP_UPDATE_E_PACKAGE;continue;}
        if(join(full,sizeof(full),root,child)){rc=APP_UPDATE_E_LIMIT;break;}
        if(lstat(full,&st)){rc=APP_UPDATE_E_IO;break;}
        if(S_ISDIR(st.st_mode))rc=list_tree(root,child,depth+1,l,strict);
        else if(S_ISREG(st.st_mode)){if(list_add(l,child,(uint64_t)st.st_size,NULL)){rc=APP_UPDATE_E_LIMIT;break;}}
        else if(strict)rc=APP_UPDATE_E_PACKAGE;
    }
    if(!rc&&errno)rc=APP_UPDATE_E_IO;
    int err=errno;app_dir_close(d);errno=err;return rc;
}
/* rm -r without following links (lstat; bounded depth); ENOENT is success. */
static int rm_tree(const char *path,unsigned depth){
    struct stat st;if(lstat(path,&st))return errno==ENOENT?0:-1;
    if(!S_ISDIR(st.st_mode))return unlink(path)&&errno!=ENOENT?-1:0;
    if(depth>APP_UPDATE_DEPTH_MAX+2){errno=ELOOP;return -1;}
    for(int removed=1,rounds=0;removed&&rounds<64;++rounds){   /* re-read after removals: no unlink while iterating */
        char (*names)[256]=memory_alloc(32*256);AppDir *d=names?app_dir_open(path):NULL;
        if(!d){int e=names?errno:ENOMEM;memory_free(names);errno=e;return -1;}
        unsigned k=0;const char *e;unsigned type;removed=0;
        while(k<32&&(e=app_dir_next(d,&type)))if(strcmp(e,".")&&strcmp(e,"..")&&strlen(e)<256)snprintf(names[k++],256,"%s",e);
        app_dir_close(d);
        for(unsigned i=0;i<k;++i){char c[APP_PATHS_MAX];if(join(c,sizeof(c),path,names[i])||rm_tree(c,depth+1)){int x=errno;memory_free(names);errno=x;return -1;}removed=1;}
        memory_free(names);
    }
    return rmdir(path)&&errno!=ENOENT?-1:0;
}
/* SHA-256 of a regular file (no link, no FIFO), optionally of an exact size, fsynced with sync. cancel is honoured.
 * 0, APP_UPDATE_E_PACKAGE (not a regular file / other size), APP_UPDATE_E_CANCELLED, APP_UPDATE_E_IO, E_MEMORY. */
static int hash_file(const char *path,uint64_t want_size,atomic_int *cancel,int sync,char hex[65],uint64_t *size){
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);if(fd<0)return errno==ELOOP?APP_UPDATE_E_PACKAGE:APP_UPDATE_E_IO;
    struct stat st;unsigned char *buf=NULL,digest[32];RuntimeSha256 c;int rc=APP_UPDATE_E_IO;uint64_t total=0;
    if(fstat(fd,&st))goto done;
    if(!S_ISREG(st.st_mode)||(want_size!=UINT64_MAX&&(uint64_t)st.st_size!=want_size)){rc=APP_UPDATE_E_PACKAGE;goto done;}
    if(!(buf=memory_alloc(COPY_CHUNK))){rc=APP_UPDATE_E_MEMORY;goto done;}
    runtime_sha256_init(&c);
    for(ssize_t n;(n=read(fd,buf,COPY_CHUNK))!=0;){
        if(n<0){if(errno==EINTR)continue;goto done;}
        if(cancel&&atomic_load(cancel)){rc=APP_UPDATE_E_CANCELLED;goto done;}
        runtime_sha256_update(&c,buf,(size_t)n);total+=(uint64_t)n;
    }
    if(total!=(uint64_t)st.st_size){rc=APP_UPDATE_E_PACKAGE;goto done;}
    if(sync&&fsync(fd))goto done;
    runtime_sha256_final(&c,digest);runtime_sha256_hex(digest,hex);if(size)*size=total;rc=0;
    done:{int e=errno;memory_free(buf);close(fd);errno=e;}return rc;
}
/* Copy into a new file (O_EXCL|O_NOFOLLOW), mode kept, fsynced; hex receives the SHA-256 of the bytes copied. */
static int copy_file(const char *from,const char *to,unsigned char *buf,char hex[65]){
    int in=open(from,O_RDONLY|O_NOFOLLOW|O_NONBLOCK),out=-1,rc=-1;struct stat st;RuntimeSha256 c;unsigned char digest[32];
    if(in<0||fstat(in,&st))goto done;
    if(!S_ISREG(st.st_mode)){errno=EINVAL;goto done;}
    out=open(to,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,st.st_mode&0777);if(out<0)goto done;
    runtime_sha256_init(&c);
    for(ssize_t n;(n=read(in,buf,COPY_CHUNK))!=0;){
        if(n<0){if(errno==EINTR)continue;goto done;}
        runtime_sha256_update(&c,buf,(size_t)n);
        for(ssize_t w=0,k;w<n;w+=k)if((k=write(out,buf+w,(size_t)(n-w)))<=0){if(k<0&&errno==EINTR){k=0;continue;}if(!k)errno=EIO;goto done;}
    }
    if(fchmod(out,st.st_mode&0777)||fsync(out))goto done;
    runtime_sha256_final(&c,digest);runtime_sha256_hex(digest,hex);rc=0;
    done:{int e=errno;if(in>=0)close(in);if(out>=0&&close(out)&&!rc){rc=-1;e=errno;}errno=e;}return rc;
}
/* A listed file is removed; already gone or replaced by a folder (not ours to delete): left as it is. */
static int remove_file(const char *root,const char *rel){
    char p[APP_PATHS_MAX];struct stat st;
    if(safe_parents(root,rel,0))return errno==ENOENT||errno==ELOOP||errno==ENOTDIR?0:-1;   /* not inside our tree: kept */
    if(join(p,sizeof(p),root,rel))return -1;
    if(lstat(p,&st))return errno==ENOENT?0:-1;
    return S_ISDIR(st.st_mode)?0:unlink(p);
}
/* Plain list "rel\n" or hash list "sha256 size rel\n", written atomically. */
static int list_write(const char *path,const List *l,int hashed){
    size_t cap=(size_t)l->count*(APP_UPDATE_REL_MAX+88u)+1,used=0;char *t=memory_alloc(cap);if(!t)return -1;
    for(unsigned i=0;i<l->count;++i){
        int n=hashed?snprintf(t+used,cap-used,"%s %llu %s\n",l->sha[i],(unsigned long long)l->size[i],l->name[i]):snprintf(t+used,cap-used,"%s\n",l->name[i]);
        if(n<0||(size_t)n>=cap-used){memory_free(t);errno=EOVERFLOW;return -1;}
        used+=(size_t)n;
    }
    int rc=runtime_write_atomic(path,t,used,0600)<0?-1:0;memory_free(t);return rc;
}
/* Absent file: 1 (empty list). A bad line: -1 (EINVAL). */
static int list_read(const char *path,List *l,int hashed){
    char *s=NULL;size_t n=0;l->count=0;l->bytes=0;int r=read_small(path,LIST_FILE_LIMIT,&s,&n);
    if(r)return r==1?1:-1;
    int rc=0;
    for(char *p=s,*q;!rc&&p<s+n;p=q+1){
        q=memchr(p,'\n',(size_t)(s+n-p));if(!q){rc=-1;break;}*q='\0';
        if(!hashed){if(list_add(l,p,0,NULL))rc=-1;continue;}
        char *sp=strchr(p,' '),*end;unsigned long long size;
        if(!sp||sp-p!=64){rc=-1;break;}*sp='\0';
        for(char *h=p;*h;++h)if(!((*h>='0'&&*h<='9')||(*h>='a'&&*h<='f')))rc=-1;
        size=strtoull(sp+1,&end,10);if(rc||end==sp+1||*end!=' '||list_add(l,end+1,(uint64_t)size,p))rc=-1;
    }
    memory_free(s);if(rc){errno=EINVAL;return -1;}return 0;
}
/* Executables 0755, everything else 0644 (install and rollback alike). */
static mode_t package_mode(const char *name){
    const char *dot=strrchr(name,'.');
    return dot&&(!strcmp(dot,".bin")||!strcmp(dot,".elf")||!strcmp(dot,".prx")||!strcmp(dot,".sprx"))?0755:0644;
}
static int normalize_modes(const char *dir,const List *l){
    for(unsigned i=0;i<l->count;++i){
        char p[APP_PATHS_MAX];
        if(join(p,sizeof(p),dir,l->name[i])||chmod(p,package_mode(l->name[i])))return -1;
    }
    return 0;
}

/* ---- journal ------------------------------------------------------------------------------------------------------ */
static int journal_write(const Dirs *d,int op,int state){
    char p[APP_PATHS_MAX],t[96];if(wpath(p,d,"journal"))return -1;
    int n=snprintf(t,sizeof(t),JOURNAL_MAGIC "op=%d\nstate=%d\n",op,state);
    if(runtime_write_atomic(p,t,(size_t)n,0600)<0)return -1;
    CRASH();return 0;
}
/* 0 no journal, 1 read (*op, *state), -1 unreadable/invalid. */
static int journal_read(const Dirs *d,int *op,int *state){
    char p[APP_PATHS_MAX],*s=NULL;size_t n=0;if(wpath(p,d,"journal"))return -1;
    int r=read_small(p,256,&s,&n);if(r==1)return 0;if(r)return -1;
    char tail;int rc=-1;size_t m=strlen(JOURNAL_MAGIC);
    if(n>m&&!memcmp(s,JOURNAL_MAGIC,m)&&sscanf(s+m,"op=%d\nstate=%d%c",op,state,&tail)==3&&tail=='\n'&&
       (*op==APP_UPDATE_OP_INSTALL||*op==APP_UPDATE_OP_ROLLBACK)&&*state>=1&&*state<=4)rc=1;
    memory_free(s);return rc;
}

/* ---- swap ------------------------------------------------------------------------------------------------------- */
static int staged(const Dirs *d,char out[APP_PATHS_MAX]){char s[APP_PATHS_MAX];return wpath(s,d,"staging")||join(out,APP_PATHS_MAX,s,APP_PATHS_TITLE_ID);}
/* Leftovers of a run that never wrote a journal, of a discarded state 1 or of a finished restore. The app folder is not
 * touched. 0 when nothing is left, -1 (errno of the first failure) otherwise. */
static int discard(const Dirs *d){
    static const char *const names[]={"staging","staging.lst","prev.tmp","prev.lst.tmp","prev.added.tmp","remove.lst",PROBE_NAME};
    char p[APP_PATHS_MAX];int rc=0,e=0;
    for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);++i)if(wpath(p,d,names[i])||rm_tree(p,0)||exists(p)){if(!rc)e=errno?errno:EIO;rc=-1;}
    if(!join(p,sizeof(p),d->app,PROBE_NAME))(void)unlink(p);
    if(!wpath(p,d,"journal"))(void)unlink(p);
    (void)fsync_dir(d->work);errno=e;return rc;
}
static int finish(const Dirs *d){
    static const char *const names[]={"staging","staging.lst","download","remove.lst"};char p[APP_PATHS_MAX];
    for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);++i)if(wpath(p,d,names[i])||rm_tree(p,0))return -1;
    CRASH();
    if(wpath(p,d,"journal")||(unlink(p)&&errno!=ENOENT))return -1;
    (void)fsync_dir(d->work);return 0;
}
/* State 2, step 1 (idempotent): the complete new backup and its lists replace the previous ones. */
static int rotate(const Dirs *d){
    static const char *const lists[][2]={{"prev.lst.tmp","prev.lst"},{"prev.added.tmp","prev.added"}};
    char tmp[APP_PATHS_MAX],prev[APP_PATHS_MAX],a[APP_PATHS_MAX],b[APP_PATHS_MAX];
    if(wpath(tmp,d,"prev.tmp")||wpath(prev,d,"prev"))return -1;
    if(exists(tmp)){if(rm_tree(prev,0))return -1;CRASH();if(rename(tmp,prev))return -1;CRASH();}
    for(unsigned i=0;i<2;++i){if(wpath(a,d,lists[i][0])||wpath(b,d,lists[i][1]))return -1;if(exists(a)&&rename(a,b))return -1;}
    return fsync_dir(d->work);
}
static int matches_mode(const char *path,const char *name){
    struct stat st;
    return !lstat(path,&st)&&S_ISREG(st.st_mode)&&st.st_nlink==1&&(st.st_mode&07777)==package_mode(name);
}
/* An identical staged file can become the independent backup. Both trees are still disposable in
 * state 1. This saves one write of its contents and keeps the installed inode, also on rollback. */
static int backup_file(const char *live,const char *backup,const char *src,const List *stage_l,
                       List *app,unsigned i,unsigned char *buf,atomic_int *cancel){
    const char *name=app->name[i];
    int k=list_find(stage_l,name);
    if(k>=0&&app->size[i]==stage_l->size[k]&&matches_mode(live,name)){
        int rc=hash_file(live,app->size[i],cancel,0,app->sha[i],NULL);
        if(rc)return rc;
        if(!strcmp(app->sha[i],stage_l->sha[k])){
            char file[APP_PATHS_MAX],hex[65];
            if(safe_parents(src,name,0)||join(file,sizeof(file),src,name)||!matches_mode(file,name))return APP_UPDATE_E_PACKAGE;
            rc=hash_file(file,app->size[i],cancel,0,hex,NULL);
            if(rc)return rc;
            if(strcmp(hex,app->sha[i]))return APP_UPDATE_E_PACKAGE;
            if(rename(file,backup))return APP_UPDATE_E_IO;
            CRASH();
            return 0;
        }
    }
    return copy_file(live,backup,buf,app->sha[i])?APP_UPDATE_E_IO:0;
}
/* State 2: every file not in staging (kept in place or already moved on a previous run)
 * must match the target in the app folder. Never trust a missing staged file as proof. */
static int verify_staged(const Dirs *d){
    char src[APP_PATHS_MAX],p[APP_PATHS_MAX];List want,have;int rc;
    if(staged(d,src)||wpath(p,d,"staging.lst"))return APP_UPDATE_E_IO;
    if(list_init(&want))return APP_UPDATE_E_MEMORY;
    if(list_init(&have)){list_free(&want);return APP_UPDATE_E_MEMORY;}
    rc=list_read(p,&want,1)?APP_UPDATE_E_PACKAGE:is_dir(src)?list_tree(src,"",0,&have,1):0;
    for(unsigned i=0;!rc&&i<have.count;++i)
        if(list_find(&want,have.name[i])<0)rc=APP_UPDATE_E_PACKAGE;
    for(unsigned i=0;!rc&&i<want.count;++i){
        const char *name=want.name[i],*root=list_find(&have,name)>=0?src:d->app;
        char hex[65],f[APP_PATHS_MAX];
        if(safe_parents(root,name,0)||join(f,sizeof(f),root,name)||!matches_mode(f,name)){rc=APP_UPDATE_E_PACKAGE;break;}
        rc=hash_file(f,want.size[i],NULL,0,hex,NULL);
        if(!rc&&strcmp(hex,want.sha[i]))rc=APP_UPDATE_E_PACKAGE;
    }
    list_free(&want);list_free(&have);return rc;
}
/* State 2, step 2 (idempotent): every file still staged is renamed into the app folder, then remove.lst is applied (only
 * names of the backup that the staged generation does not have). Every folder touched is fsynced. */
static int forward(const Dirs *d){
    char src[APP_PATHS_MAX],p[APP_PATHS_MAX];List l,stage_l,backup;int rc;
    if(staged(d,src))return APP_UPDATE_E_IO;
    if(list_init(&l))return APP_UPDATE_E_MEMORY;
    if(list_init(&stage_l)){list_free(&l);return APP_UPDATE_E_MEMORY;}
    if(list_init(&backup)){list_free(&l);list_free(&stage_l);return APP_UPDATE_E_MEMORY;}
    rc=is_dir(src)?list_tree(src,"",0,&l,1):0;
    if(!rc&&(wpath(p,d,"staging.lst")||list_read(p,&stage_l,1)))rc=APP_UPDATE_E_IO;
    for(unsigned i=0;!rc&&i<l.count;++i){
        char a[APP_PATHS_MAX],b[APP_PATHS_MAX];
        if(safe_parents(src,l.name[i],0)||safe_parents(d->app,l.name[i],1)||join(a,sizeof(a),src,l.name[i])||join(b,sizeof(b),d->app,l.name[i])||rename(a,b))rc=APP_UPDATE_E_IO;
        else CRASH();
    }
    /* A resumed swap also covers parents of files moved before the interruption. */
    int saved_error=errno;
    int sync_error=fsync_parents(d->app,&stage_l)|fsync_parents(src,&stage_l);
    if(rc)errno=saved_error;
    else if(sync_error)rc=APP_UPDATE_E_IO;
    if(!rc&&(wpath(p,d,"prev.lst")||list_read(p,&backup,1)))rc=APP_UPDATE_E_IO;
    if(!rc&&(wpath(p,d,"remove.lst")||list_read(p,&l,0)<0))rc=APP_UPDATE_E_IO;
    for(unsigned i=0;!rc&&i<l.count;++i){
        if(list_find(&backup,l.name[i])<0||list_find(&stage_l,l.name[i])>=0)continue;   /* not this transaction's: kept */
        if(remove_file(d->app,l.name[i]))rc=APP_UPDATE_E_IO;
    }
    if(!rc&&fsync_parents(d->app,&l))rc=APP_UPDATE_E_IO;
    list_free(&l);list_free(&stage_l);list_free(&backup);return rc;
}
/* Undo of a failed forward(): every backup file is copied to a temporary, checked against prev.lst, renamed over its place;
 * files this swap added (in staging.lst, not in prev.lst) are deleted. Idempotent. */
static int restore(const Dirs *d){
    char prev[APP_PATHS_MAX],p[APP_PATHS_MAX],tmp[APP_PATHS_MAX];List l,want,stage_l;int rc;
    if(wpath(prev,d,"prev")||join(tmp,sizeof(tmp),d->app,RESTORE_TMP))return APP_UPDATE_E_IO;
    if(list_init(&l))return APP_UPDATE_E_MEMORY;
    if(list_init(&want)){list_free(&l);return APP_UPDATE_E_MEMORY;}
    if(list_init(&stage_l)){list_free(&l);list_free(&want);return APP_UPDATE_E_MEMORY;}
    unsigned char *buf=memory_alloc(COPY_CHUNK);
    rc=!buf?APP_UPDATE_E_MEMORY:wpath(p,d,"prev.lst")||list_read(p,&want,1)?APP_UPDATE_E_IO:list_tree(prev,"",0,&l,1);
    /* Check the entire inventory before the first replacement. Iterating only the surviving
     * files would silently complete a partial restore and remove the recovery journal. */
    if(!rc&&l.count!=want.count){errno=EBADMSG;rc=APP_UPDATE_E_IO;}
    for(unsigned i=0;!rc&&i<l.count;++i){
        int k=list_find(&want,l.name[i]);
        if(k<0||l.size[i]!=want.size[k]){errno=EBADMSG;rc=APP_UPDATE_E_IO;break;}
        memcpy(l.sha[i],want.sha[k],65);
    }
    for(unsigned i=0;!rc&&i<l.count;++i){
        char a[APP_PATHS_MAX],b[APP_PATHS_MAX],hex[65];
        if(join(a,sizeof(a),prev,l.name[i])||join(b,sizeof(b),d->app,l.name[i])||safe_parents(d->app,l.name[i],1)||
           (unlink(tmp)&&errno!=ENOENT)||copy_file(a,tmp,buf,hex)){rc=APP_UPDATE_E_IO;break;}
        if(strcmp(hex,l.sha[i])){errno=EBADMSG;rc=APP_UPDATE_E_IO;break;}   /* damaged backup: journal kept */
        if(rename(tmp,b)){rc=APP_UPDATE_E_IO;break;}
        CRASH();
    }
    if(!rc&&fsync_parents(d->app,&l))rc=APP_UPDATE_E_IO;
    /* without a readable staging.lst nothing is deleted (extra files are harmless) */
    if(!rc&&!wpath(p,d,"staging.lst")&&!list_read(p,&stage_l,1)&&!wpath(p,d,"prev.added")&&list_read(p,&l,0)>=0){
        for(unsigned i=0;!rc&&i<l.count;++i){
            if(list_find(&stage_l,l.name[i])<0||list_find(&want,l.name[i])>=0)continue;
            if(remove_file(d->app,l.name[i]))rc=APP_UPDATE_E_IO;else CRASH();
        }
        if(!rc&&fsync_parents(d->app,&l))rc=APP_UPDATE_E_IO;
    }
    {int e=errno;(void)unlink(tmp);memory_free(buf);list_free(&l);list_free(&want);list_free(&stage_l);errno=e;}return rc;
}
/* State 4 (restoring; idempotent): the folder is restored from prev, the journal removed (durably) before the staged
 * files are cleaned, so a later start can never roll the swap forward again. */
static int restore_all(const Dirs *d){
    char p[APP_PATHS_MAX];
    if(restore(d))return APP_UPDATE_E_IO;
    int e=errno;
    if(wpath(p,d,"journal")||(unlink(p)&&errno!=ENOENT)||fsync_dir(d->work))return APP_UPDATE_E_IO;
    CRASH();
    (void)discard(d);errno=e;return APP_UPDATE_RESUME_ROLLED_BACK;
}
/* State 2 onwards: 0 swapped, APP_UPDATE_RESUME_ROLLED_BACK restored, negative: journal kept for the next start. */
static int complete(const Dirs *d,int op){
    if(rotate(d))return APP_UPDATE_E_IO;
    int rc=verify_staged(d);
    if(!rc)rc=forward(d);
    if(rc){int e=errno;if(journal_write(d,op,4)){errno=e;return APP_UPDATE_E_IO;}rc=restore_all(d);if(rc==APP_UPDATE_RESUME_ROLLED_BACK)errno=e;return rc;}
    if(journal_write(d,op,3))return APP_UPDATE_E_IO;   /* the folder is complete: state 2 is finished again next start */
    (void)finish(d);return 0;                            /* leftovers of a failed cleanup: state 3, cleaned next start */
}
/* The journaled swap of the staged tree (validated, staging.lst written) into the app folder. remove: names to delete
 * afterwards (rollback: what the version left added); only those of the backup that the staged generation lacks count. */
static int swap(const Dirs *d,int op,const List *remove,atomic_int *cancel,const Relay *r){
    char tmp[APP_PATHS_MAX],p[APP_PATHS_MAX];List app={0},stage_l={0},added={0},rm={0};int rc;unsigned char *buf=NULL;
    char src[APP_PATHS_MAX];
    if(wpath(tmp,d,"prev.tmp")||staged(d,src))return APP_UPDATE_E_IO;
    if(list_init(&app)||list_init(&stage_l)||list_init(&added)||list_init(&rm)||!(buf=memory_alloc(COPY_CHUNK))){rc=APP_UPDATE_E_MEMORY;goto out;}
    status_set(APP_UPDATE_STAGE_BACKUP,0,0,0,0);
    if(wpath(p,d,"staging.lst")||list_read(p,&stage_l,1)){rc=APP_UPDATE_E_IO;goto out;}
    if(journal_write(d,op,1)){rc=APP_UPDATE_E_IO;goto out;}
    if(rm_tree(tmp,0)||mkdir(tmp,0755)){rc=APP_UPDATE_E_IO;goto abort;}
    if((rc=list_tree(d->app,"",0,&app,0)))goto abort;
    uint64_t done=0;
    for(unsigned i=0;i<app.count;++i){
        char a[APP_PATHS_MAX],b[APP_PATHS_MAX];
        if(cancel&&atomic_load(cancel)){rc=APP_UPDATE_E_CANCELLED;goto abort;}
        if(safe_parents(d->app,app.name[i],0)||safe_parents(tmp,app.name[i],1)||join(a,sizeof(a),d->app,app.name[i])||
           join(b,sizeof(b),tmp,app.name[i])){rc=APP_UPDATE_E_IO;goto abort;}
        rc=backup_file(a,b,src,&stage_l,&app,i,buf,cancel);
        if(rc)goto abort;
        done+=app.size[i];if(r&&r->fn)r->fn(r->ctx,APP_UPDATE_STAGE_BACKUP,done,app.bytes);
    }
    for(unsigned i=0;i<stage_l.count;++i)if(list_find(&app,stage_l.name[i])<0)(void)list_add(&added,stage_l.name[i],0,NULL);
    for(unsigned i=0;remove&&i<remove->count;++i)if(list_find(&app,remove->name[i])>=0&&list_find(&stage_l,remove->name[i])<0)(void)list_add(&rm,remove->name[i],0,NULL);
    if(wpath(p,d,"prev.lst.tmp")||list_write(p,&app,1)||wpath(p,d,"prev.added.tmp")||list_write(p,&added,0)||
       wpath(p,d,"remove.lst")||list_write(p,&rm,0)){rc=APP_UPDATE_E_IO;goto abort;}
    if(fsync_parents(tmp,&app)||fsync_parents(src,&stage_l)||fsync_dir(d->work)){rc=APP_UPDATE_E_IO;goto abort;}
    CRASH();
    if(cancel&&atomic_load(cancel)){rc=APP_UPDATE_E_CANCELLED;goto abort;}
    status_set(APP_UPDATE_STAGE_SWAP,0,0,0,0);
    if(r&&r->fn)r->fn(r->ctx,APP_UPDATE_STAGE_SWAP,0,stage_l.count);
    /* Commit point: the caller's SWAP callback either saw a cancel already accepted (the flag is set: stop here) or refuses
     * every later one (system_update.c takes one lock for both), so the flag read here decides once. */
    if(cancel&&atomic_load(cancel)){rc=APP_UPDATE_E_CANCELLED;goto abort;}
    if(journal_write(d,op,2)){rc=APP_UPDATE_E_IO;goto abort;}
    rc=complete(d,op);
    if(rc==APP_UPDATE_RESUME_ROLLED_BACK)rc=APP_UPDATE_E_IO;
    goto out;
    abort:{int e=errno;(void)discard(d);errno=e;}
    out:{int e=errno;memory_free(buf);list_free(&app);list_free(&stage_l);list_free(&added);list_free(&rm);errno=e;}return rc;
}
/* Staged (or backup) package: regular files and folders only, param.json of this title, eboot.bin. With want != 0
 * (install) contentVersion must equal want and exceed baseline. l (may be NULL) receives the files. */
static int validate(const char *dir,uint32_t want,uint32_t baseline,List *out){
    struct stat st;char p[APP_PATHS_MAX];uint32_t cv=0;List l;
    if(real_dir(dir))return APP_UPDATE_E_PACKAGE;
    if(list_init(&l))return APP_UPDATE_E_MEMORY;
    int rc=list_tree(dir,"",0,&l,1);
    if(!rc)rc=read_param(dir,&cv);
    if(!rc&&want&&(cv!=want||cv<=baseline))rc=APP_UPDATE_E_VERSION;
    if(!rc&&(join(p,sizeof(p),dir,"eboot.bin")||lstat(p,&st)||!S_ISREG(st.st_mode)||!st.st_size))rc=APP_UPDATE_E_PACKAGE;
    if(!rc&&out){List t=*out;*out=l;l=t;}
    list_free(&l);return rc;
}
/* Staged generation ready for state 2: modes normalised, every file hashed and fsynced (hex compared with expect when given),
 * every folder fsynced, staging.lst written. Failures are returned, never ignored. */
static int seal_staged(const Dirs *d,List *l,const List *expect,atomic_int *cancel){
    char src[APP_PATHS_MAX],p[APP_PATHS_MAX];int rc=0;
    if(staged(d,src))return APP_UPDATE_E_IO;
    if(normalize_modes(src,l))return APP_UPDATE_E_IO;
    for(unsigned i=0;!rc&&i<l->count;++i){
        char f[APP_PATHS_MAX];if(join(f,sizeof(f),src,l->name[i]))return APP_UPDATE_E_IO;
        rc=hash_file(f,l->size[i],cancel,1,l->sha[i],NULL);
        if(!rc&&expect){int k=list_find(expect,l->name[i]);if(k<0||strcmp(expect->sha[k],l->sha[i]))rc=APP_UPDATE_E_NO_PREV;}
    }
    if(!rc&&fsync_parents(src,l))rc=APP_UPDATE_E_IO;
    {char s[APP_PATHS_MAX];if(!rc&&(wpath(s,d,"staging")||fsync_dir(s)))rc=APP_UPDATE_E_IO;}
    if(!rc&&(wpath(p,d,"staging.lst")||list_write(p,l,1)))rc=APP_UPDATE_E_IO;
    return rc;
}
/* Both folders on one file system (rename works): a probe file goes there and back. */
static int preflight(const Dirs *d){
    char a[APP_PATHS_MAX],b[APP_PATHS_MAX];
    if(wpath(a,d,PROBE_NAME)||join(b,sizeof(b),d->app,PROBE_NAME))return APP_UPDATE_E_IO;
    if(runtime_write_atomic(a,"1",1,0600)<0)return APP_UPDATE_E_IO;
    if(rename(a,b)){int e=errno;(void)unlink(a);errno=e;return e==EXDEV?APP_UPDATE_E_XDEV:APP_UPDATE_E_IO;}
    int rc=rename(b,a)?APP_UPDATE_E_IO:0;(void)unlink(rc?b:a);return rc;
}
static int space_ok(const Dirs *d,uint64_t need){
    uint64_t free_bytes=0;
    if(app_paths_free_bytes(d->work,&free_bytes))return APP_UPDATE_E_IO;
    return free_bytes<APP_PATHS_CONSOLE_RESERVE||free_bytes-APP_PATHS_CONSOLE_RESERVE<need?APP_UPDATE_E_SPACE:0;
}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint32_t le16(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8;}
/* Uncompressed total from the zip's central directory; APP_UPDATE_UNPACKED_MAX when it cannot be read (zip64, damage). */
static uint64_t zip_unpacked(const char *path){
    uint64_t total=APP_UPDATE_UNPACKED_MAX;int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);struct stat st;unsigned char *b=NULL;
    if(fd<0)return total;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<22)goto done;
    size_t tail=(size_t)(st.st_size<65557?st.st_size:65557);off_t at=st.st_size-(off_t)tail;
    if(!(b=memory_alloc(tail>ZIP_CD_MAX?tail:ZIP_CD_MAX))||pread(fd,b,tail,at)!=(ssize_t)tail)goto done;
    size_t e=tail-22;while(e>0&&le32(b+e)!=0x06054b50u)--e;
    if(le32(b+e)!=0x06054b50u)goto done;
    uint32_t entries=le16(b+e+10),cd_size=le32(b+e+12),cd_off=le32(b+e+16);
    if(entries==0xffffu||cd_size>ZIP_CD_MAX||(uint64_t)cd_off+cd_size>(uint64_t)st.st_size)goto done;
    if(pread(fd,b,cd_size,(off_t)cd_off)!=(ssize_t)cd_size)goto done;
    uint64_t sum=0;size_t p=0;
    for(uint32_t i=0;i<entries;++i){
        if(p+46>cd_size||le32(b+p)!=0x02014b50u)goto done;
        uint32_t u=le32(b+p+24);if(u==0xffffffffu)goto done;
        sum+=u;p+=46u+le16(b+p+28)+le16(b+p+30)+le16(b+p+32);
    }
    total=sum<APP_UPDATE_UNPACKED_MAX?sum:APP_UPDATE_UNPACKED_MAX;
    done:memory_free(b);close(fd);return total;
}
static void relay(void *ctx,uint64_t done,uint64_t total){const Relay *r=ctx;if(r&&r->fn)r->fn(r->ctx,r->stage,done,total);}
static int begin(Dirs *d){
    if(atomic_exchange(&busy,1))return APP_UPDATE_E_BUSY;
    int op,state,rc=dirs_get(d);
    if(!rc&&real_dir(d->app))rc=APP_UPDATE_E_IO;
    if(!rc)rc=work_ready(d);
    if(!rc&&journal_read(d,&op,&state))rc=APP_UPDATE_E_JOURNAL;
    if(!rc&&discard(d))rc=APP_UPDATE_E_IO;   /* leftovers that cannot be removed: never build on them */
    if(rc)atomic_store(&busy,0);
    return rc;
}
static int end(int stage,int rc){atomic_store(&busy,0);if(rc<0)return fail(stage,rc);status_set(APP_UPDATE_STAGE_DONE,rc,0,0,0);return rc;}
/* download/: everything except the current asset and its .part goes (rm_tree never follows links). */
static void prune_downloads(const char *dl,const char *want){
    char part[64];snprintf(part,sizeof(part),"%s.part",want);
    if(real_dir(dl))return;
    AppDir *dd=app_dir_open(dl);if(!dd)return;
    char (*names)[128]=memory_alloc(64*128);unsigned k=0;const char *e;unsigned type;
    while(names&&k<64&&(e=app_dir_next(dd,&type)))if(strcmp(e,".")&&strcmp(e,"..")&&strcmp(e,want)&&strcmp(e,part)&&strlen(e)<128)snprintf(names[k++],128,"%s",e);
    app_dir_close(dd);
    for(unsigned i=0;i<k;++i){char x[APP_PATHS_MAX];if(!join(x,sizeof(x),dl,names[i]))(void)rm_tree(x,0);}
    memory_free(names);
}

int app_update_install(const AppUpdateInfo *info,atomic_int *cancel,AppUpdateProgress progress,void *ctx){
    Dirs d;uint32_t v,baseline;char want[48],test[48],prefix[96];List app;int rc;
    if(!info||app_update_parse_version(info->version,&v)||!info->size||info->size>APP_UPDATE_ZIP_MAX||strnlen(info->sha256,65)!=64)return APP_UPDATE_E_ARG;
    for(int i=0;i<64;++i){char c=info->sha256[i];if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return APP_UPDATE_E_ARG;}
    /* the asset is one of the two fixed names of the version (-test only for a prerelease); the path is tag + that name */
    asset_name(want,sizeof(want),info->version,0);asset_name(test,sizeof(test),info->version,1);
    if(info->prerelease&&!strcmp(info->asset,test))memcpy(want,test,sizeof(want));
    snprintf(prefix,sizeof(prefix),"/%s/%s/releases/download/v%s/",RELEASE_FETCH_OWNER,RELEASE_FETCH_REPO,info->version);
    if(strcmp(info->asset,want)||strncmp(info->path,prefix,strlen(prefix))||strcmp(info->path+strlen(prefix),want))return APP_UPDATE_E_ARG;
    if((rc=begin(&d)))return rc==APP_UPDATE_E_BUSY?rc:fail(APP_UPDATE_STAGE_DOWNLOAD,rc);   /* busy: the running one's status stays */
    baseline=app_update_installed_version();
    if(v<=baseline)return end(APP_UPDATE_STAGE_VERIFY,APP_UPDATE_E_VERSION);
    Relay r={progress,ctx,APP_UPDATE_STAGE_DOWNLOAD};
    char dl[APP_PATHS_MAX],zip[APP_PATHS_MAX],stage_dir[APP_PATHS_MAX],src[APP_PATHS_MAX];
    if(wpath(dl,&d,"download")||join(zip,sizeof(zip),dl,want)||wpath(stage_dir,&d,"staging")||staged(&d,src))return end(APP_UPDATE_STAGE_DOWNLOAD,APP_UPDATE_E_IO);
    if(list_init(&app))return end(APP_UPDATE_STAGE_DOWNLOAD,APP_UPDATE_E_MEMORY);
    rc=list_tree(d.app,"",0,&app,0);uint64_t app_bytes=app.bytes;list_free(&app);
    if(rc)return end(APP_UPDATE_STAGE_BACKUP,rc);
    if(app_paths_mkdirs(dl,0700)||real_dir(dl))return end(APP_UPDATE_STAGE_DOWNLOAD,APP_UPDATE_E_IO);
    prune_downloads(dl,want);
    char hex[65];int h=hash_file(zip,info->size,cancel,0,hex,NULL),have=!h&&!strcmp(hex,info->sha256);
    if(h==APP_UPDATE_E_CANCELLED)return end(APP_UPDATE_STAGE_DOWNLOAD,h);
    /* before the download: the zip and the backup of the app folder (the unpacked total is checked once the zip is here) */
    if((rc=space_ok(&d,(have?0:info->size)+app_bytes)))return end(APP_UPDATE_STAGE_DOWNLOAD,rc);
    if(!have){
        int status=0;
        if(rm_tree(zip,0))return end(APP_UPDATE_STAGE_DOWNLOAD,APP_UPDATE_E_IO);
        int f=release_fetch_download(RELEASE_FETCH_HOST,info->path,zip,info->size,info->sha256,cancel,relay,&r,&status);
        if(f){atomic_store(&busy,0);rc=map_fetch(f);status_set(APP_UPDATE_STAGE_DOWNLOAD,rc,0,f,status);return rc;}
    }
    if(cancel&&atomic_load(cancel))return end(APP_UPDATE_STAGE_DOWNLOAD,APP_UPDATE_E_CANCELLED);
    uint64_t unpacked=zip_unpacked(zip);
    if((rc=space_ok(&d,unpacked+app_bytes)))return end(APP_UPDATE_STAGE_UNPACK,rc);
    r.stage=APP_UPDATE_STAGE_UNPACK;unsigned files=0;
    int f=release_fetch_unzip(zip,stage_dir,unpacked,APP_UPDATE_FILES_MAX,cancel,relay,&r,&files);
    if(f){(void)discard(&d);atomic_store(&busy,0);rc=f==RELEASE_FETCH_E_CANCELLED?APP_UPDATE_E_CANCELLED:f==RELEASE_FETCH_E_SPACE?APP_UPDATE_E_SPACE:APP_UPDATE_E_ZIP;
          if(f==RELEASE_FETCH_E_ZIP||f==RELEASE_FETCH_E_PATH)(void)unlink(zip);status_set(APP_UPDATE_STAGE_UNPACK,rc,0,f,0);return rc;}
    status_set(APP_UPDATE_STAGE_VERIFY,0,0,0,0);
    List l;if(list_init(&l))return end(APP_UPDATE_STAGE_VERIFY,APP_UPDATE_E_MEMORY);
    if(!(rc=validate(src,v,baseline,&l)))rc=seal_staged(&d,&l,NULL,cancel);
    list_free(&l);
    if(rc){int e=errno;(void)discard(&d);if(rc!=APP_UPDATE_E_IO&&rc!=APP_UPDATE_E_MEMORY&&rc!=APP_UPDATE_E_CANCELLED)(void)unlink(zip);errno=e;return end(APP_UPDATE_STAGE_VERIFY,rc);}
    if((rc=preflight(&d))){int e=errno;(void)discard(&d);errno=e;return end(APP_UPDATE_STAGE_VERIFY,rc);}
    rc=swap(&d,APP_UPDATE_OP_INSTALL,NULL,cancel,&r);
    return end(APP_UPDATE_STAGE_SWAP,rc);
}

int app_update_rollback(atomic_int *cancel,AppUpdateProgress progress,void *ctx){
    Dirs d;char prev[APP_PATHS_MAX],src[APP_PATHS_MAX],p[APP_PATHS_MAX];List l={0},want={0},remove={0};int rc;unsigned char *buf=NULL;
    if((rc=begin(&d)))return rc==APP_UPDATE_E_BUSY?rc:fail(APP_UPDATE_STAGE_ROLLBACK,rc);
    if(wpath(prev,&d,"prev")||staged(&d,src))return end(APP_UPDATE_STAGE_ROLLBACK,APP_UPDATE_E_IO);
    if(list_init(&l)||list_init(&want)||list_init(&remove)||!(buf=memory_alloc(COPY_CHUNK))){rc=APP_UPDATE_E_MEMORY;goto out;}
    if(validate(prev,0,0,&l)||wpath(p,&d,"prev.lst")||list_read(p,&want,1)||want.count!=l.count){rc=APP_UPDATE_E_NO_PREV;goto out;}
    if(wpath(p,&d,"prev.added")||list_read(p,&remove,0)<0){rc=APP_UPDATE_E_NO_PREV;goto out;}
    Relay r={progress,ctx,APP_UPDATE_STAGE_ROLLBACK};
    uint64_t app_bytes=0;{List a;if(!list_init(&a)){if(!list_tree(d.app,"",0,&a,0))app_bytes=a.bytes;list_free(&a);}}
    if((rc=space_ok(&d,l.bytes+app_bytes)))goto out;
    /* The staged copy keeps the backup intact until the new backup (of the version left) is complete; every copied file
     * must match prev.lst (written when the backup was taken). */
    if(app_paths_mkdirs(src,0755)||real_dir(src)){rc=APP_UPDATE_E_IO;goto out;}
    uint64_t done=0;
    for(unsigned i=0;!rc&&i<l.count;++i){
        char a[APP_PATHS_MAX],b[APP_PATHS_MAX],hex[65];int k=list_find(&want,l.name[i]);
        if(cancel&&atomic_load(cancel)){rc=APP_UPDATE_E_CANCELLED;break;}
        if(k<0){rc=APP_UPDATE_E_NO_PREV;break;}
        if(safe_parents(prev,l.name[i],0)||safe_parents(src,l.name[i],1)||join(a,sizeof(a),prev,l.name[i])||join(b,sizeof(b),src,l.name[i])||copy_file(a,b,buf,hex)){rc=APP_UPDATE_E_IO;break;}
        if(strcmp(hex,want.sha[k])){rc=APP_UPDATE_E_NO_PREV;break;}
        done+=l.size[i];if(r.fn)r.fn(r.ctx,APP_UPDATE_STAGE_ROLLBACK,done,l.bytes);
    }
    if(!rc)rc=seal_staged(&d,&l,&want,cancel);
    if(!rc)rc=preflight(&d);
    if(rc){int e=errno;(void)discard(&d);errno=e;}else rc=swap(&d,APP_UPDATE_OP_ROLLBACK,&remove,cancel,&r);
    out:{int e=errno;memory_free(buf);list_free(&l);list_free(&want);list_free(&remove);errno=e;}
    return end(APP_UPDATE_STAGE_ROLLBACK,rc);
}

int app_update_prev_version(char out[16]){
    Dirs d;char prev[APP_PATHS_MAX];uint32_t v;
    if(!out)return -1;out[0]='\0';
    if(dirs_get(&d)||wpath(prev,&d,"prev"))return 1;
    if(!is_dir(prev))return 1;
    if(read_param(prev,&v))return -1;
    app_update_format_version(v,out);return 0;
}

/* <work>/resume.failed: "<result> <count>" of the starts whose resume failed in a row (the UI stops blocking games after the
 * second one). Removed by a start without a failure. */
static int resume_failures;
static void failures_note(const Dirs *d,int rc){
    char p[APP_PATHS_MAX],*s=NULL,t[32];size_t n=0;int last=0,count=0;resume_failures=0;
    if(wpath(p,d,"resume.failed"))return;
    if(rc>=0){(void)unlink(p);return;}
    if(!read_small(p,32,&s,&n)&&sscanf(s,"%d %d",&last,&count)!=2)count=0;
    memory_free(s);
    count=last==rc&&count>0&&count<1000?count+1:1;resume_failures=count;
    int k=snprintf(t,sizeof(t),"%d %d\n",rc,count);
    if(work_ready(d)||runtime_write_atomic(p,t,(size_t)k,0600)<0)resume_failures=-1;   /* not counted: never block on it */
}
int app_update_resume_failures(void){return resume_failures;}
static int resume_body(Dirs *d0);
int app_update_resume_on_start(void){
    Dirs d;int rc=dirs_get(&d);resume_failures=0;
    if(rc==APP_UPDATE_E_ROOT)return APP_UPDATE_RESUME_NOTHING;
    if(rc)return fail(APP_UPDATE_STAGE_RESUME,rc);
    rc=resume_body(&d);
    if(rc!=APP_UPDATE_E_BUSY)failures_note(&d,rc);
    return rc;
}
static int resume_body(Dirs *d0){
    Dirs d=*d0;int op,state,rc;
    if(!exists(d.work))return APP_UPDATE_RESUME_NOTHING;
    if(real_dir(d.work)||real_dir(d.app))return fail(APP_UPDATE_STAGE_RESUME,APP_UPDATE_E_IO);
    if(atomic_exchange(&busy,1))return APP_UPDATE_E_BUSY;
    int j=journal_read(&d,&op,&state);
    if(j<0){
        /* Unreadable journal (writes are atomic, so only outside damage): finish the swap only when the backup is rotated
         * in (no prev.tmp, which could be incomplete) and staged files remain (verified against staging.lst before any is
         * activated); otherwise nothing of the app folder has changed yet or the swap is complete: leftovers discarded. */
        char a[APP_PATHS_MAX],b[APP_PATHS_MAX],c[APP_PATHS_MAX];
        if(!wpath(a,&d,"prev")&&!staged(&d,b)&&!wpath(c,&d,"prev.tmp")&&is_dir(a)&&is_dir(b)&&!exists(c)){
            op=APP_UPDATE_OP_INSTALL;rc=complete(&d,op);if(!rc)rc=APP_UPDATE_RESUME_COMPLETED;
        }else rc=discard(&d)?APP_UPDATE_RESUME_CLEANUP:APP_UPDATE_RESUME_ABORTED;
    }
    /* Leftovers only (the app folder is untouched or complete): CLEANUP, never a failure that would block games. */
    else if(!j){rc=discard(&d)?APP_UPDATE_RESUME_CLEANUP:APP_UPDATE_RESUME_NOTHING;}
    else if(state==1){rc=discard(&d)?APP_UPDATE_RESUME_CLEANUP:APP_UPDATE_RESUME_ABORTED;}
    else if(state==4)rc=restore_all(&d);
    else if(state==2){rc=complete(&d,op);if(!rc)rc=APP_UPDATE_RESUME_COMPLETED;}
    else rc=finish(&d)?APP_UPDATE_RESUME_CLEANUP:APP_UPDATE_RESUME_COMPLETED;
    atomic_store(&busy,0);
    if(rc<0)return fail(APP_UPDATE_STAGE_RESUME,rc);
    status_set(APP_UPDATE_STAGE_RESUME,rc,0,0,0);return rc;
}

#ifdef PS5PCGL_NATIVE_APP
int sceSystemServiceLoadExec(const char *,const char **);
int app_update_restart(void){
    const char *args[]={APP_UPDATE_RESTART_WORD,NULL};
    usleep(200000);   /* the diagnostics datagram leaves first */
    int rc=sceSystemServiceLoadExec(APP_UPDATE_RESTART_PATH,args);
    status_set(APP_UPDATE_STAGE_DONE,APP_UPDATE_E_IO,rc,0,0);return -1;
}
#else
int app_update_restart(void){errno=ENOSYS;return -1;}
#endif
