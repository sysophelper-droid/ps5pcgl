/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(epic): Epic installer engine: plan, parallel chunk fetch, verify, commit | Silnik instalatora Epic: plan, równoległe pobieranie fragmentów, weryfikacja, zatwierdzenie */
/* Epic Games installer engine (epic_install.h, docs/EPIC_INSTALL.md). Threads: the caller (download thread) plans,
 * verifies, commits and writes the journal; up to EPIC_INSTALL_WORKERS workers fetch, decode and scatter chunks (one
 * keep-alive CDN connection each, pwrite into distinct ranges of the staging files, or of the game's own files for a fresh
 * package: direct_eligible; at most EPIC_INSTALL_CREATE_SLOTS of them inside open() at once). Nothing is logged. */
#include "epic_install.h"
#include "game_id.h"
#include "i18n.h"
#include "md5_hash.h"
#include "app_paths.h"
#include "install_store.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "diagnostics.h"
#include <stdatomic.h>
#include "steam_cdn.h"
#include "steam_transport.h"
#include "storage_targets.h"
#include "../third_party/cjson/cJSON.h"
#include <mbedtls/sha1.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define UA "User-Agent: UELauncher/11.0.1-14907503+++Portal+Release-Live Windows/10.0.19041.1.256.64bit\r\n"
#define PATHBUF 1100u
#define URL_MAX 1600u
#define WORKER_STACK (256u*1024u)
#define IO_BLOCK (1024u*1024u)
#define JOURNAL_MAGIC "EPJ1"
static unsigned test_delay_ms;
#ifdef EPIC_INSTALL_TEST
void epic_install_test_delay(unsigned ms){test_delay_ms=ms;}
#endif
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static uint32_t crc32_update(uint32_t c,const unsigned char *p,size_t n){c=~c;while(n--){c^=*p++;for(int k=0;k<8;++k)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;}
static int fmt(char *out,size_t cap,const char *f,...) __attribute__((format(printf,3,4)));
static int fmt(char *out,size_t cap,const char *f,...){va_list a;va_start(a,f);int n=vsnprintf(out,cap,f,a);va_end(a);if(n<0||(size_t)n>=cap){if(cap)out[0]=0;errno=ENAMETOOLONG;return -1;}return 0;}
/* "<game>/.ps5steam/<what><pkg>[.bin]"; a GOG package's own files say "gog-" instead of "epic-" (commit- is shared). */
static int meta(char *out,const char *game,const char *what,uint32_t pkg){
    int gog=GAME_ID_PROVIDER(pkg)==PROVIDER_GOG&&!strncmp(what,"epic-",5);
    return fmt(out,PATHBUF,"%s/" INSTALL_META "/%s%s%u%s",game,gog?"gog-":"",gog?what+5:what,(unsigned)pkg,!strcmp(what,"epic-stage-")||!strcmp(what,"commit-")||!strcmp(what,"epic-direct-")?"":".bin");}
static int name_ok(const char *s){size_t n=0;if(!s)return 0;for(;s[n];++n){char c=s[n];if(n>=63||!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-'))return 0;}return n>0;}

unsigned epic_install_error_key_for(int code,unsigned provider){
    int gog=provider==PROVIDER_GOG;
    static const unsigned short t[EPIC_INSTALL_E_COUNT]={I18N_KEY_COUNT,I18N_MOD_EPIC_INSTALL_ARGUMENT,I18N_MOD_DOWNLOAD_STATE_CANCELLED,I18N_MOD_DOWNLOAD_ERROR_NETWORK,
        I18N_MOD_EPIC_INSTALL_AUTH,I18N_MOD_DOWNLOAD_ERROR_NO_DEPOTS,I18N_MOD_EPIC_INSTALL_SERVER,
        I18N_MOD_EPIC_INSTALL_RESPONSE,I18N_MOD_DOWNLOAD_ERROR_MANIFEST,I18N_MOD_EPIC_INSTALL_KEY,
        I18N_MOD_DOWNLOAD_ERROR_EPIC_CDN,I18N_MOD_DOWNLOAD_ERROR_SPACE,I18N_MOD_DOWNLOAD_ERROR_IO,
        I18N_MOD_DOWNLOAD_ERROR_PLAN,I18N_MOD_DOWNLOAD_ERROR_MEMORY,I18N_MOD_DOWNLOAD_ERROR_DAMAGED};
    if(code<0||code>=EPIC_INSTALL_E_COUNT)return I18N_MOD_DOWNLOAD_ERROR_UNKNOWN;
    if(gog)switch(code){
        case EPIC_INSTALL_E_ARGUMENT:return I18N_MOD_GOG_INSTALL_ARGUMENT;
        case EPIC_INSTALL_E_AUTH:return I18N_MOD_GOG_INSTALL_AUTH;
        case EPIC_INSTALL_E_NOT_FOUND:return I18N_MOD_GOG_INSTALL_NOT_FOUND;
        case EPIC_INSTALL_E_SERVER:return I18N_MOD_GOG_INSTALL_SERVER;
        case EPIC_INSTALL_E_RESPONSE:return I18N_MOD_GOG_INSTALL_RESPONSE;
        case EPIC_INSTALL_E_KEY:return I18N_MOD_GOG_INSTALL_KEY;
        case EPIC_INSTALL_E_CDN:return I18N_MOD_DOWNLOAD_ERROR_GOG_CDN;
        default:break;
    }
    return t[code];
}
unsigned epic_install_error_key(int code){return epic_install_error_key_for(code,PROVIDER_EPIC);}
const char *epic_install_error_text(int code){unsigned k=epic_install_error_key(code);return k<I18N_KEY_COUNT?i18n_text(k):"";}
const char *epic_install_error_text_for(int code,unsigned provider){unsigned k=epic_install_error_key_for(code,provider);return k<I18N_KEY_COUNT?i18n_text(k):"";}
uint64_t epic_install_gid(const EpicManifest *m){
    if(!m)return 0;uint64_t g=0;for(int i=7;i>=0;--i)g=g<<8|m->body_sha[i];return g?g:1;
}
uint32_t epic_install_build_id(const char *v){if(!v||!*v)return 0;uint32_t c=crc32_update(0,(const unsigned char *)v,strlen(v));return c?c:1;}

/* ------------------------------------------------------------------ assets/v2 */
void epic_assets_wipe(EpicAssets *a){if(a)wipe(a,sizeof(*a));}
static void wipe_json(cJSON *n){for(;n;n=n->next){if(n->valuestring)wipe(n->valuestring,strlen(n->valuestring));if(n->string)wipe(n->string,strlen(n->string));if(n->child)wipe_json(n->child);}}
static void secret_add(EpicAssets *a,const char *id,const char *key){
    if(a->secret_count>=EPIC_INSTALL_SECRETS||!id||!key)return;
    if(!epic_manifest_secret_parse(id,key,&a->secrets[a->secret_count]))++a->secret_count;
}
int epic_install_parse_assets(const char *json,size_t size,EpicAssets *out){
    if(!json||!out)return EPIC_INSTALL_E_ARGUMENT;memset(out,0,sizeof(*out));
    if(epic_cdn_parse(json,size,&out->cdn)||!out->cdn.has_sha1){epic_assets_wipe(out);return EPIC_INSTALL_E_RESPONSE;}
    cJSON *root=cJSON_ParseWithLength(json,size);if(!root){epic_assets_wipe(out);return EPIC_INSTALL_E_RESPONSE;}
    const cJSON *els=cJSON_GetObjectItemCaseSensitive(root,"elements"),*el=cJSON_IsArray(els)?cJSON_GetArrayItem(els,0):NULL;
    const cJSON *bv=cJSON_GetObjectItemCaseSensitive(el,"buildVersion");
    if(cJSON_IsString(bv)&&strlen(bv->valuestring)<sizeof(out->build_version)){int ok=1;for(const char *p=bv->valuestring;*p;++p)if((unsigned char)*p<0x20||(unsigned char)*p>0x7e||*p=='"')ok=0;
        if(ok)strcpy(out->build_version,bv->valuestring);}
    /* R2: sidecar.config is a JSON object in a string; deploymentId as Legendary reads it (core.py fetch_game_meta). */
    const cJSON *side=cJSON_GetObjectItemCaseSensitive(el,"sidecar"),*cfg=cJSON_GetObjectItemCaseSensitive(side,"config");
    if(cJSON_IsString(cfg)&&strlen(cfg->valuestring)<=EPIC_SIDECAR_MAX){
        cJSON *c=cJSON_Parse(cfg->valuestring);const cJSON *d=cJSON_GetObjectItemCaseSensitive(c,"deploymentId");
        if(cJSON_IsString(d)){size_t n=strlen(d->valuestring);int ok=n&&n<=EPIC_DEPLOYMENT_MAX;
            for(size_t i=0;ok&&i<n;++i){char ch=d->valuestring[i];ok=(ch>='0'&&ch<='9')||(ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||ch=='.'||ch=='_'||ch=='-';}
            if(ok)memcpy(out->deployment_id,d->valuestring,n+1);}
        if(c){wipe_json(c);cJSON_Delete(c);}
    }
    const cJSON *sec=cJSON_GetObjectItemCaseSensitive(el,"secrets"),*s;
    if(cJSON_IsObject(sec))cJSON_ArrayForEach(s,sec){if(cJSON_IsString(s))secret_add(out,s->string,s->valuestring);}
    else if(cJSON_IsArray(sec))cJSON_ArrayForEach(s,sec){
        const char *id=NULL,*key=NULL;static const char *const ids[]={"id","guid","secretGuid"},*const keys[]={"key","value","secret"};
        for(int i=0;i<3&&!id;++i){const cJSON *x=cJSON_GetObjectItemCaseSensitive(s,ids[i]);if(cJSON_IsString(x))id=x->valuestring;}
        for(int i=0;i<3&&!key;++i){const cJSON *x=cJSON_GetObjectItemCaseSensitive(s,keys[i]);if(cJSON_IsString(x))key=x->valuestring;}
        secret_add(out,id,key);}
    wipe_json(root);cJSON_Delete(root);return 0;
}
int epic_install_assets(const char *token,const char *ns,const char *catalog,const char *app,atomic_int *cancel,EpicAssets *out,int *http_status){
    if(http_status)*http_status=0;if(!out)return EPIC_INSTALL_E_ARGUMENT;memset(out,0,sizeof(*out));
    size_t tn=token?strlen(token):0;
    if(!tn||tn>EPIC_ASSETS_TOKEN_MAX||!name_ok(ns)||!name_ok(catalog)||!name_ok(app))return EPIC_INSTALL_E_ARGUMENT;
    for(size_t i=0;i<tn;++i)if((unsigned char)token[i]<=0x20||(unsigned char)token[i]>0x7e)return EPIC_INSTALL_E_ARGUMENT;
    char path[512],headers[sizeof(UA)+EPIC_ASSETS_TOKEN_MAX+64];
    if(fmt(path,sizeof(path),"/launcher/api/public/assets/v2/platform/Windows/namespace/%s/catalogItem/%s/app/%s/label/Live",ns,catalog,app)||
       fmt(headers,sizeof(headers),UA "Authorization: bearer %s\r\n",token)){wipe(path,sizeof(path));wipe(headers,sizeof(headers));return EPIC_INSTALL_E_ARGUMENT;}
    atomic_int local;atomic_init(&local,0);unsigned char *body=NULL;size_t size=0;int status=0;
    int rc=steam_http_get_headers(EPIC_ASSETS_HOST,path,"application/json",headers,EPIC_ASSETS_LIMIT,cancel?cancel:&local,&body,&size,&status);
    wipe(headers,sizeof(headers));wipe(path,sizeof(path));
    if(http_status)*http_status=status;
    int r;
    if(rc==STEAM_IO_CANCELLED)r=EPIC_INSTALL_E_CANCELLED;
    else if(rc==STEAM_IO_LIMIT||rc==STEAM_IO_PROTOCOL)r=EPIC_INSTALL_E_RESPONSE;
    else if(rc)r=EPIC_INSTALL_E_NETWORK;
    else if(status==401||status==403)r=EPIC_INSTALL_E_AUTH;
    else if(status==404)r=EPIC_INSTALL_E_NOT_FOUND;
    else if(status==429||status>=500)r=EPIC_INSTALL_E_SERVER;
    else if(status!=200)r=EPIC_INSTALL_E_RESPONSE;
    else r=epic_install_parse_assets((const char *)body,size,out);
    if(body){wipe(body,size);memory_free(body);}
    return r;
}
int epic_install_deployment_id(const char *token,const char *ns,const char *catalog,const char *app,atomic_int *cancel,
                               char out[EPIC_DEPLOYMENT_MAX+1]){
    if(!out)return EPIC_INSTALL_E_ARGUMENT;out[0]=0;
    EpicAssets *a=memory_calloc(1,sizeof(*a));if(!a)return EPIC_INSTALL_E_MEMORY;
    int rc=epic_install_assets(token,ns,catalog,app,cancel,a,NULL);
    if(!rc){if(a->deployment_id[0])memcpy(out,a->deployment_id,strlen(a->deployment_id)+1);else rc=1;}
    epic_assets_wipe(a);memory_free(a);return rc;
}
/* "https://host[/path...]" -> host (lowercase) + "/path..." (at least "/"). */
static int url_split(const char *url,char host[128],char *path,size_t cap){
    if(strncmp(url,"https://",8))return -1;const char *h=url+8,*slash=strchr(h,'/');size_t n=slash?(size_t)(slash-h):strlen(h);
    if(!n||n>=128)return -1;for(size_t i=0;i<n;++i){char c=h[i];host[i]=(char)(c>='A'&&c<='Z'?c+32:c);}host[n]=0;
    return fmt(path,cap,"%s",slash?slash:"/");
}
static size_t headroom(void){
    MemoryStats m;memory_stats(&m);uint64_t free_bytes=APP_MEMORY_LIMIT>m.current?APP_MEMORY_LIMIT-m.current:0;
    uint64_t keep=8u*1024u*1024u;return free_bytes>keep?(size_t)(free_bytes-keep):0;
}
unsigned epic_install_cdn_count(const EpicManifest *m,uint32_t c,const EpicAssets *a,const EpicChunkSource *s){
    if(s){if(s->chunk_base_count)return s->chunk_base_count(s->ctx,m,c);return s->base_count?s->base_count(s->ctx):1u;}
    return a?a->cdn.base_count:0;
}
int epic_install_cdn_location(const EpicManifest *m,uint32_t c,const EpicAssets *a,const EpicChunkSource *s,
                              unsigned base,char host[128],char *path,size_t cap){
    char url[EPIC_CHUNK_URL_MAX],rel[200];int n=-1;
    if(s)n=s->chunk_url(s->ctx,m,c,base,url,sizeof(url));
    else if(a){const EpicCdnEntry *e=epic_cdn_pick(&a->cdn,base);
        if(e&&epic_manifest_chunk_path(m,c,rel,sizeof(rel))>=0)n=epic_cdn_chunk_url(e,rel,0,url,sizeof(url));}
    int rc=n<0?-1:url_split(url,host,path,cap);wipe(url,sizeof(url));return rc;
}
int epic_install_fetch_manifest(const EpicAssets *a,size_t limit,atomic_int *cancel,EpicManifest *out,unsigned *retry_after){
    if(retry_after)*retry_after=0;
    if(!a||!out||!a->cdn.count)return EPIC_INSTALL_E_ARGUMENT;memset(out,0,sizeof(*out));
    if(!limit||limit>EPIC_MANIFEST_MAX_BYTES)limit=EPIC_MANIFEST_MAX_BYTES;
    atomic_int local;atomic_init(&local,0);if(!cancel)cancel=&local;
    int last=EPIC_INSTALL_E_MANIFEST;unsigned transport=0,refused=0;SteamCdnThrottle throttle;memset(&throttle,0,sizeof(throttle));
    char *url=memory_alloc(URL_MAX),*path=memory_alloc(URL_MAX);char host[128];
    if(!url||!path){memory_free(url);memory_free(path);return EPIC_INSTALL_E_MEMORY;}
    for(unsigned i=0;i<a->cdn.count;++i){
        if(atomic_load(cancel)){last=EPIC_INSTALL_E_CANCELLED;break;}
        const EpicCdnEntry *e=&a->cdn.entry[i];
        if(epic_cdn_manifest_url(e,url,URL_MAX)<0||url_split(url,host,path,URL_MAX)){++refused;continue;}
        if(steam_cdn_throttle_wait(&throttle,host,a->cdn.count,cancel)){last=EPIC_INSTALL_E_CANCELLED;break;}   /* only a host that throttled */
        SteamCdn *c=steam_cdn_create_host(host,cancel);if(!c){last=EPIC_INSTALL_E_MEMORY;break;}
        unsigned char *body=NULL;size_t size=0;int status=0;
        size_t room=headroom();int rc=steam_cdn_get(c,path,room<limit?room:limit,&body,&size,&status);
        unsigned retry=steam_cdn_retry_after(c);steam_cdn_destroy(c);
        if(rc==STEAM_IO_CANCELLED){last=EPIC_INSTALL_E_CANCELLED;memory_free(body);break;}
        if(rc==STEAM_IO_LIMIT){memory_free(body);last=room<limit?EPIC_INSTALL_E_MEMORY:EPIC_INSTALL_E_MANIFEST;continue;}
        if(rc){memory_free(body);++transport;continue;}
        if(status!=200){memory_free(body);++refused;
            steam_cdn_throttle_note(&throttle,host,status,retry,i);
            if(i+1==a->cdn.count&&retry_after&&(status==429||status==503))*retry_after=retry;
            continue;}
        unsigned char sha[20];mbedtls_sha1(body,size,sha);
        if(memcmp(sha,a->cdn.manifest_sha1,20)){wipe(body,size);memory_free(body);last=EPIC_INSTALL_E_MANIFEST;continue;}
        int prc=epic_manifest_parse(body,size,a->secret_count?a->secrets:NULL,a->secret_count,out);
        wipe(body,size);memory_free(body);
        if(!prc){wipe(url,URL_MAX);wipe(path,URL_MAX);memory_free(url);memory_free(path);return EPIC_INSTALL_OK;}
        last=prc==EPIC_MANIFEST_E_KEY||prc==EPIC_MANIFEST_E_DECRYPT?EPIC_INSTALL_E_KEY:prc==EPIC_MANIFEST_E_ALLOC?EPIC_INSTALL_E_MEMORY:EPIC_INSTALL_E_MANIFEST;
        if(last!=EPIC_INSTALL_E_MANIFEST)break;   /* the same body everywhere: no point in other mirrors */
    }
    wipe(url,URL_MAX);wipe(path,URL_MAX);memory_free(url);memory_free(path);
    if(last==EPIC_INSTALL_E_MANIFEST&&transport&&transport+refused==a->cdn.count)last=refused?EPIC_INSTALL_E_CDN:EPIC_INSTALL_E_NETWORK;
    else if(last==EPIC_INSTALL_E_MANIFEST&&refused==a->cdn.count)last=EPIC_INSTALL_E_CDN;
    return last;
}

/* ------------------------------------------------------------------ buffered file IO */
typedef struct {int fd,err;unsigned char *buf;size_t used,len,cap;uint32_t crc;} Io;
static void io_put(Io *o,const void *d,size_t n){
    const unsigned char *p=d;if(o->err)return;o->crc=crc32_update(o->crc,p,n);
    while(n){size_t k=o->cap-o->used;if(k>n)k=n;memcpy(o->buf+o->used,p,k);o->used+=k;p+=k;n-=k;
        if(o->used==o->cap){size_t at=0;while(at<o->used){ssize_t w=write(o->fd,o->buf+at,o->used-at);if(w<=0){o->err=errno?errno:EIO;return;}at+=(size_t)w;}o->used=0;}}
}
static int io_flush(Io *o){size_t at=0;while(!o->err&&at<o->used){ssize_t w=write(o->fd,o->buf+at,o->used-at);if(w<=0){o->err=errno?errno:EIO;break;}at+=(size_t)w;}o->used=0;return o->err;}
static void put32(Io *o,uint32_t v){unsigned char b[4];for(int i=0;i<4;++i)b[i]=(unsigned char)(v>>(8*i));io_put(o,b,4);}
static int io_get(Io *i,void *d,size_t n){
    unsigned char *p=d;if(i->err)return -1;
    while(n){if(i->used==i->len){ssize_t r=read(i->fd,i->buf,i->cap);if(r<=0){i->err=r<0?errno:EBADMSG;return -1;}i->len=(size_t)r;i->used=0;}
        size_t k=i->len-i->used;if(k>n)k=n;memcpy(p,i->buf+i->used,k);i->crc=crc32_update(i->crc,p,k);i->used+=k;p+=k;n-=k;}
    return 0;
}
static uint32_t get32(Io *i){unsigned char b[4]={0};io_get(i,b,4);return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
/* Atomic file write: tmp + fsync + rename. */
static int atomic_open(const char *path,char *tmp,Io *o,unsigned char *buf,size_t cap){
    if(fmt(tmp,PATHBUF,"%s.tmp",path))return -1;memset(o,0,sizeof(*o));o->buf=buf;o->cap=cap;
    o->fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644);return o->fd<0?-1:0;
}
static int atomic_close(Io *o,const char *tmp,const char *path){
    int e=io_flush(o);if(!e&&fsync(o->fd))e=errno;if(close(o->fd)&&!e)e=errno;o->fd=-1;
    if(!e&&rename(tmp,path))e=errno;if(e){unlink(tmp);errno=e;return -1;}return 0;
}

/* ------------------------------------------------------------------ journal + staging */
/* Staged files live in STAGE_SPREAD folders by file number modulo ("<stage>/m<file%256>/<file>"): one flat folder with
 * God of War's 100 000+ files made every create/open scan the whole folder (~1 MB/s, 2026-10-28); runs of consecutive
 * files in one folder (the first fix, "s<file/512>") still serialised the 16 workers' file creation on that folder's lock
 * (~85 creates/s). The letter keeps a folder apart from a flat file of the same number. stage_migrate moves files staged
 * by older builds (flat "<stage>/<file>", "s<file/512>/<file>") once, so a resumed install keeps its data. */
#define STAGE_SPREAD 256u
#define STAGE_OLD_SHARD 512u
static void stage_file(char *out,const char *stage,uint32_t file){snprintf(out,PATHBUF,"%s/m%u/%u",stage,(unsigned)(file%STAGE_SPREAD),(unsigned)file);}
static void stage_flat(char *out,const char *stage,uint32_t file){snprintf(out,PATHBUF,"%s/%u",stage,(unsigned)file);}
static void stage_old_shard(char *out,const char *stage,uint32_t file){snprintf(out,PATHBUF,"%s/s%u/%u",stage,(unsigned)(file/STAGE_OLD_SHARD),(unsigned)file);}
static int stage_shard_dir(const char *stage,uint32_t file){char d[PATHBUF];snprintf(d,PATHBUF,"%s/m%u",stage,(unsigned)(file%STAGE_SPREAD));return mkdir(d,0755)&&errno!=EEXIST?-1:0;}
static int remove_files_flat(const char *dir,int depth){
    /* Only "<number>" files and (depth 0) the "m<number>"/"s<number>" folders holding more of them. Batches of 32 until a batch
     * is short or removes nothing (a manifest may stage far more files than any fixed number of batches covers). */
    for(;;){
        AppDir *d=app_dir_open(dir);if(!d)return errno==ENOENT?0:-1;
        char names[32][24];unsigned n=0,gone=0;const char *name;unsigned type;
        while(n<32&&(name=app_dir_next(d,&type))!=NULL){if(strlen(name)<24&&strspn(name,"0123456789.tmps")==strlen(name))snprintf(names[n++],24,"%s",name);}
        app_dir_close(d);
        for(unsigned i=0;i<n;++i){char p[PATHBUF];struct stat st;if(fmt(p,PATHBUF,"%s/%s",dir,names[i])||lstat(p,&st))continue;
            if(S_ISDIR(st.st_mode)){if(!depth&&!remove_files_flat(p,1))++gone;}else if(!unlink(p))++gone;}
        if(n<32||!gone)break;
    }
    return depth?(rmdir(dir)&&errno!=ENOENT?-1:0):0;
}
static int remove_tree_flat(const char *dir){if(remove_files_flat(dir,0))return -1;return rmdir(dir)&&errno!=ENOENT?-1:0;}
/* Moves files staged by older builds into the current folders (once; a resumed install keeps its data). */
static int stage_migrate(const char *stage,uint32_t file_count){
    char a[PATHBUF],b[PATHBUF];struct stat st;
    for(uint32_t i=0;i<file_count;++i){
        stage_flat(a,stage,i);if(lstat(a,&st)||!S_ISREG(st.st_mode)){stage_old_shard(a,stage,i);if(lstat(a,&st)||!S_ISREG(st.st_mode))continue;}
        if(stage_shard_dir(stage,i))return -1;stage_file(b,stage,i);if(rename(a,b))return -1;}
    return 0;
}
int epic_install_discard(const char *game,uint32_t pkg){
    char p[PATHBUF];int rc=0;
    if(!meta(p,game,"epic-journal-",pkg)&&unlink(p)&&errno!=ENOENT)rc=-1;
    if(!meta(p,game,"epic-stage-",pkg)&&remove_tree_flat(p))rc=-1;
    if(!meta(p,game,"epic-direct-",pkg)&&unlink(p)&&errno!=ENOENT)rc=-1;
    return rc;
}
int epic_install_commit_done(const char *game,uint32_t pkg){char p[PATHBUF];if(meta(p,game,"commit-",pkg))return -1;return unlink(p)&&errno!=ENOENT?-1:0;}
static int mark_file(const char *game,const char *what,uint32_t pkg){
    char p[PATHBUF];if(meta(p,game,what,pkg))return -1;
    int fd=open(p,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644);if(fd<0)return -1;unsigned char b[4]={'E','P','I','C'};
    int ok=write(fd,b,4)==4&&!fsync(fd);int e=errno;close(fd);if(!ok){errno=e?e:EIO;return -1;}return 0;
}
static int marked(const char *game,const char *what,uint32_t pkg){char p[PATHBUF];struct stat st;return !meta(p,game,what,pkg)&&!lstat(p,&st)&&S_ISREG(st.st_mode);}
static int commit_mark(const char *game,uint32_t pkg){return mark_file(game,"commit-",pkg);}
static int commit_marked(const char *game,uint32_t pkg){return marked(game,"commit-",pkg);}
/* Direct write (2026-10-28, God of War on the console: /data creates ~85 files/s, each open(O_CREAT) 60-170 ms in the
 * kernel; staging then cost a second ~150 000 renames at the commit). A package installed for the first time (no stored
 * manifest, no repair mask, the game's record still FRESH: a cancel removes the whole folder) writes its files straight to
 * their final names; only names another package also lists stay staged (the later package's commit replaces them, as
 * before). "epic-direct-<pkg>" (written, fsync'd, before the first chunk) tells a resumed run the journal's chunks live in
 * the game folder; a journal without it (older build, update, repair) keeps staging. */
static int direct_eligible(const EpicPackageSpec *s){
    if(s->previous||s->rewrite)return 0;InstallRecord rec;return !install_record_load(s->game_dir,&rec)&&(rec.flags&INSTALL_FLAG_FRESH)!=0;
}
/* Journal: magic, package, target body SHA-1, chunk count, one byte per chunk (done), CRC-32. */
static int journal_load(const char *game,uint32_t pkg,const EpicManifest *m,uint8_t *done){
    char p[PATHBUF];if(meta(p,game,"epic-journal-",pkg))return -1;
    int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0)return 1;
    unsigned char *buf=memory_alloc(65536);if(!buf){close(fd);return -1;}
    Io in;memset(&in,0,sizeof(in));in.fd=fd;in.buf=buf;in.cap=65536;
    char magic[4];unsigned char sha[20];io_get(&in,magic,4);uint32_t k=get32(&in);io_get(&in,sha,20);uint32_t n=get32(&in);
    int ok=!in.err&&!memcmp(magic,JOURNAL_MAGIC,4)&&k==pkg&&!memcmp(sha,m->body_sha,20)&&n==m->chunk_count;
    if(ok){io_get(&in,done,n);uint32_t expect=in.crc,crc=get32(&in);ok=!in.err&&crc==expect;for(uint32_t i=0;ok&&i<n;++i)if(done[i]>1)ok=0;}
    close(fd);memory_free(buf);
    if(!ok){memset(done,0,m->chunk_count?m->chunk_count:1);return 1;}
    return 0;
}
static int journal_save(const char *game,uint32_t pkg,const EpicManifest *m,const uint8_t *done){
    char p[PATHBUF],tmp[PATHBUF];if(meta(p,game,"epic-journal-",pkg))return -1;
    unsigned char *buf=memory_alloc(65536);if(!buf){errno=ENOMEM;return -1;}
    Io o;if(atomic_open(p,tmp,&o,buf,65536)){int e=errno;memory_free(buf);errno=e;return -1;}
    io_put(&o,JOURNAL_MAGIC,4);put32(&o,pkg);io_put(&o,m->body_sha,20);put32(&o,m->chunk_count);io_put(&o,done,m->chunk_count);uint32_t crc=o.crc;put32(&o,crc);
    int rc=atomic_close(&o,tmp,p),e=errno;memory_free(buf);errno=e;return rc;
}

/* ------------------------------------------------------------------ SHA-1 of a file */
/* 0 equal, 1 different/missing/wrong size, -1 error (ECANCELED). done (may be NULL) grows by the bytes read. */
typedef struct {EpicInstallProgressFn fn;void *ctx;EpicPackageStats *stats;uint64_t last;} Report;
static void report(Report *r,int force){
    if(!r||!r->fn)return;uint64_t now=np_milliseconds();if(!force&&now-r->last<200)return;r->last=now;r->fn(r->ctx,r->stats);
}
/* SHA-1 (Epic), or for a GOG manifest MD5 of the whole file (EPIC_FILE_HASH_MD5) / of every part's range against the MD5
 * of its chunk window (EPIC_FILE_HASH_PARTS; parts cover the file in order). sync: a good file is fsync'ed on the descriptor
 * that read it (O3, research/PEERS_2026-12-12.md - no second open per file); a failed fsync is -2 with its errno. */
static int file_check_ex(const char *path,const EpicManifest *m,const EpicManifestFile *f,unsigned char *buf,atomic_int *cancel,Report *r,int sync){
    uint64_t size=f->size;const unsigned char *want=f->sha;
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT||errno==ELOOP||errno==ENOTDIR?1:-1;
    struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||(uint64_t)st.st_size!=size){close(fd);return 1;}
    int kind=m->format!=EPIC_MANIFEST_GOG?0:(f->flags&EPIC_FILE_HASH_PARTS)?2:1,rc=0,bad=0;
    mbedtls_sha1_context c;Md5 md;uint32_t part=0;uint64_t part_left=0,at=0;
    if(kind==0){mbedtls_sha1_init(&c);mbedtls_sha1_starts(&c);}else md5_init(&md);
    if(kind==2){if(!f->part_count){close(fd);return size?1:0;}part_left=m->parts[f->part_first].size;}
    uint64_t left=size;
    while(left){
        if(cancel&&atomic_load(cancel)){errno=ECANCELED;rc=-1;break;}
        size_t k=left>IO_BLOCK?IO_BLOCK:(size_t)left;ssize_t n=read(fd,buf,k);if(n<=0){if(n<0){rc=-1;}else rc=1;break;}
        if(kind==0)mbedtls_sha1_update(&c,buf,(size_t)n);
        else if(kind==1)md5_update(&md,buf,(size_t)n);
        else for(size_t o=0;o<(size_t)n&&!bad;){   /* a part ends inside this block: its MD5 is compared and the next starts */
            size_t take=(size_t)n-o;if(take>part_left)take=(size_t)part_left;md5_update(&md,buf+o,take);o+=take;part_left-=take;at+=take;
            if(!part_left){unsigned char got[16];md5_final(&md,got);const EpicManifestPart *pp=&m->parts[f->part_first+part];
                if(memcmp(got,m->chunks[pp->chunk].sha,16)||pp->file_offset+pp->size!=at)bad=1;
                md5_init(&md);if(++part<f->part_count)part_left=m->parts[f->part_first+part].size;else if(o<(size_t)n||at<size){bad=1;break;}}}
        left-=(uint64_t)n;
        if(r&&r->stats){r->stats->phase_done+=(uint64_t)n;report(r,0);}
    }
    int e=errno;unsigned char got[20];
    if(kind==0){mbedtls_sha1_finish(&c,got);mbedtls_sha1_free(&c);}else if(kind==1)md5_final(&md,got);else memset(&md,0,sizeof(md));
    if(rc){close(fd);errno=e;return rc;}
    int v=kind==2?(bad||part<f->part_count?1:0):(memcmp(got,want,kind?16:20)?1:0);
    if(!v&&sync&&fsync(fd)){e=errno;close(fd);errno=e;return -2;}
    close(fd);return v;
}
static int file_check(const char *path,const EpicManifest *m,const EpicManifestFile *f,unsigned char *buf,atomic_int *cancel,Report *r){return file_check_ex(path,m,f,buf,cancel,r,0);}

/* ".ps5steam/..." (any case): the install's own metadata, never a game file (as install_store's INSTALL_PLAN_RESERVED). */
static int reserved_name(const char *name){
    size_t first=strcspn(name,"/");if(first!=sizeof(INSTALL_META)-1)return 0;
    char head[sizeof(INSTALL_META)];memcpy(head,name,first);head[first]=0;return !storage_name_compare_fold(head,INSTALL_META);
}
/* After a removal: empty parent folders of name go (never the game folder itself; a later file recreates them). */
static void prune_dirs(const char *game,const char *name){
    char p[PATHBUF];if(fmt(p,PATHBUF,"%s/%s",game,name))return;size_t g=strlen(game);
    for(char *s=strrchr(p,'/');s&&(size_t)(s-p)>g;s=strrchr(p,'/')){*s=0;if(rmdir(p))break;}
}

/* ------------------------------------------------------------------ download run */
typedef struct Run Run;
static uint64_t np_microseconds(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_nsec/1000u;}
#define WORKER_FDS 8u   /* open stage files per worker (least recently used closes); 16 x 16 hit the console's per-process limit (EMFILE, 2026-10-28) */
#define WORKER_BLOCK 32u   /* consecutive chunks (file order) a worker takes at once: one worker writes a run of files (God of War, 2026-10-28) */
typedef struct {Run *run;pthread_t thread;int started;SteamCdn *cdn;char host[128];unsigned base,group,initial_base;unsigned char *comp,*window;
                uint32_t fd_file[WORKER_FDS];int fd[WORKER_FDS];uint64_t fd_used[WORKER_FDS],fd_clock;uint32_t blk_next,blk_end;} Worker;
static void worker_fds_init(Worker *w){for(unsigned i=0;i<WORKER_FDS;++i){w->fd[i]=-1;w->fd_used[i]=0;}w->fd_clock=0;w->blk_next=w->blk_end=0;}
/* 0, or errno of a failed close (data may not have reached the disk). */
static int worker_fds_close(Worker *w){int err=0;for(unsigned i=0;i<WORKER_FDS;++i)if(w->fd[i]>=0){if(close(w->fd[i])&&!err)err=errno?errno:EIO;w->fd[i]=-1;}return err;}
struct Run {
    const EpicPackageSpec *spec;const EpicManifest *m;
    char manual[128],automatic[128];
    uint8_t *write,*need,*done;uint32_t *rev_first,*rev,*part_file;uint32_t *todo;uint32_t todo_count,todo_next;
    _Atomic uint64_t net_us,decode_us,write_us,wire_bytes;   /* worker time per phase (speed diagnostics, codes only) */
    _Atomic uint64_t open_us,close_us,pwrite_us,opens;       /* the write phase split (2026-10-28) */
    _Atomic uint64_t slot_wait_us;                           /* waiting for a create slot (not in open_us) */
    pthread_mutex_t slot_lock;pthread_cond_t slot_cond;unsigned slots_busy;   /* counting semaphore: EPIC_INSTALL_CREATE_SLOTS */
    const uint8_t *direct;                                   /* per file: 1 = written in the game folder (NULL: all staged) */
    size_t comp_cap,window_cap;
    pthread_mutex_t lock;pthread_cond_t cond;atomic_int abort;
    int stop,error,sys_errno,http_status,chunk_error,dirty;unsigned active,retry_after,throttle_seen;
    _Atomic uint32_t renewals;                               /* chunk source renewals (EpicPackageStats.renewals) */
    uint64_t download_done,write_done;uint32_t chunks_done;
    char stage[PATHBUF];Worker w[EPIC_INSTALL_WORKERS];unsigned workers;
};
static void run_fail(Run *r,int error,int sys){pthread_mutex_lock(&r->lock);if(!r->error){r->error=error;r->sys_errno=sys;}r->stop=1;atomic_store(&r->abort,1);pthread_cond_broadcast(&r->cond);pthread_mutex_unlock(&r->lock);}
static const unsigned char *chunk_key(const Run *r,uint32_t c){
    const EpicManifest *m=r->m;if(!m->chunk_secrets)return NULL;const EpicManifestGuid *g=&m->chunk_secrets[c].secret_guid;
    if(!(g->v[0]|g->v[1]|g->v[2]|g->v[3]))return NULL;
    const EpicAssets *a=r->spec->assets;if(!a)return NULL;for(unsigned i=0;i<a->secret_count;++i)if(!memcmp(&a->secrets[i].guid,g,sizeof(*g)))return a->secrets[i].key;
    return NULL;
}
static int mkdirs_for(const char *game,const char *name);
static void slot_take(Run *r){pthread_mutex_lock(&r->slot_lock);while(r->slots_busy>=EPIC_INSTALL_CREATE_SLOTS)pthread_cond_wait(&r->slot_cond,&r->slot_lock);++r->slots_busy;pthread_mutex_unlock(&r->slot_lock);}
static void slot_give(Run *r){pthread_mutex_lock(&r->slot_lock);--r->slots_busy;pthread_cond_signal(&r->slot_cond);pthread_mutex_unlock(&r->slot_lock);}
/* Writes every part of chunk c that a written file uses. 0 or EPIC_INSTALL_E_SPACE/IO (*sys). */
static int scatter(Run *r,Worker *wk,uint32_t c,const unsigned char *window,int *sys){
    const EpicManifest *m=r->m;char p[PATHBUF];
    for(uint32_t k=r->rev_first[c];k<r->rev_first[c+1];++k){
        uint32_t pi=r->rev[k],f=r->part_file[pi];const EpicManifestPart *part=&m->parts[pi];
        int fd=-1;unsigned slot=0;for(unsigned i=0;i<WORKER_FDS;++i)if(wk->fd[i]>=0&&wk->fd_file[i]==f){fd=wk->fd[i];slot=i;break;}
        if(fd<0){
            for(unsigned i=1;i<WORKER_FDS;++i)if(wk->fd[slot]>=0&&(wk->fd[i]<0||wk->fd_used[i]<wk->fd_used[slot]))slot=i;   /* free, else least recently used */
            uint64_t t0=np_microseconds();
            if(wk->fd[slot]>=0){int e=close(wk->fd[slot]);wk->fd[slot]=-1;atomic_fetch_add(&r->close_us,np_microseconds()-t0);if(e){*sys=errno;return *sys==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;}t0=np_microseconds();}
            int direct=r->direct&&r->direct[f];
            if(direct){if(fmt(p,PATHBUF,"%s/%s",r->spec->game_dir,m->files[f].name)){*sys=errno;return EPIC_INSTALL_E_IO;}}else stage_file(p,r->stage,f);
            /* At most EPIC_INSTALL_CREATE_SLOTS workers inside open() (the file system serialises creation anyway; the
             * others keep downloading). open_us counts the open only, slot_wait_us the wait. */
            slot_take(r);uint64_t t1=np_microseconds();atomic_fetch_add(&r->slot_wait_us,t1-t0);t0=t1;
            fd=open(p,O_WRONLY|O_CREAT|O_NOFOLLOW,0644);
            if(fd<0&&errno==ENOENT&&!(direct?mkdirs_for(r->spec->game_dir,m->files[f].name):stage_shard_dir(r->stage,f)))fd=open(p,O_WRONLY|O_CREAT|O_NOFOLLOW,0644);
            int e=errno;atomic_fetch_add(&r->open_us,np_microseconds()-t0);atomic_fetch_add(&r->opens,1);slot_give(r);
            if(fd<0){*sys=e;return e==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;}
            wk->fd[slot]=fd;wk->fd_file[slot]=f;
        }
        wk->fd_used[slot]=++wk->fd_clock;
        const unsigned char *src=window+part->offset;size_t left=part->size;off_t at=(off_t)part->file_offset;uint64_t t1=np_microseconds();
        while(left){ssize_t w=pwrite(fd,src,left,at);if(w<0&&errno==EINTR)continue;if(w<=0){*sys=w<0?errno:EIO;return *sys==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;}src+=w;left-=(size_t)w;at+=w;}
        atomic_fetch_add(&r->pwrite_us,np_microseconds()-t1);
    }
    return 0;
}
/* Try the chosen mirrors first and retain the provider's fallback order for the rest. */
static void cdn_order(const Run *r,uint32_t c,unsigned bases,unsigned order[EPIC_CDN_MAX]){
    unsigned first=EPIC_CDN_MAX,second=EPIC_CDN_MAX,k=0;char host[128],path[EPIC_CHUNK_URL_MAX];
    if(r->manual[0]||r->automatic[0])for(unsigned i=0;i<bases;++i){
        if(epic_install_cdn_location(r->m,c,r->spec->assets,r->spec->source,i,host,path,sizeof(path)))continue;
        if(!strcasecmp(host,r->manual)&&first==EPIC_CDN_MAX)first=i;
        else if(!strcasecmp(host,r->automatic)&&second==EPIC_CDN_MAX)second=i;
    }
    wipe(path,sizeof(path));
    if(first<bases)order[k++]=first;if(second<bases&&second!=first)order[k++]=second;
    for(unsigned i=0;i<bases;++i)if(i!=first&&i!=second)order[k++]=i;
}
static void cdn_failed(Run *r,const char *host){
    if(r->spec->cdn_failed)r->spec->cdn_failed(r->spec->ctx,host);
}
static int chunk_refused(Worker *w,SteamCdnThrottle *th,const char *host,int status,unsigned attempt,unsigned tries){
    Run *r=w->run;unsigned retry=steam_cdn_retry_after(w->cdn),throttle=status==429?1u:status==503?2u:0;
    cdn_failed(r,host);pthread_mutex_lock(&r->lock);r->http_status=status;
    int first_throttle=(throttle&~r->throttle_seen)!=0;r->throttle_seen|=throttle;
    if(attempt+1==tries&&throttle&&retry>r->retry_after)r->retry_after=retry;
    pthread_mutex_unlock(&r->lock);
    if(first_throttle)diag_emit(DIAG_DEPOT_STAGE,70,status);
    if(attempt+1<tries)steam_cdn_throttle_note(th,host,status,retry,attempt);   /* waited for only if the rotation returns to this host */
    return EPIC_INSTALL_E_CDN;
}
/* One chunk over the CDN bases (the worker's base first). 0, or EPIC_INSTALL_E_* (transport -> NETWORK, data -> CDN). */
/* The same through an EpicChunkSource (GOG): its URLs, its decoder; 401/403 renews the source (EPIC_INSTALL_RENEWALS). */
static int fetch_chunk_source(Worker *w,uint32_t c,size_t *wire){
    Run *r=w->run;const EpicManifest *m=r->m;const EpicChunkSource *src=r->spec->source;
    char path[EPIC_CHUNK_URL_MAX],host[128];unsigned bases=epic_install_cdn_count(m,c,NULL,src),order[EPIC_CDN_MAX];
    if(!bases||bases>EPIC_CDN_MAX)return EPIC_INSTALL_E_CDN;
    unsigned group=m->chunks[c].group;if(w->group!=group){w->group=group;w->base=w->initial_base;}
    cdn_order(r,c,bases,order);
    unsigned tries=bases*2u<3u?3u:bases*2u,renewed=0;int last=EPIC_INSTALL_E_CDN;SteamCdnThrottle th;memset(&th,0,sizeof(th));
    for(unsigned t=0;t<tries;++t){
        if(atomic_load(&r->abort))return EPIC_INSTALL_E_CANCELLED;
        if(test_delay_ms)usleep(test_delay_ms*1000u);
        if(epic_install_cdn_location(m,c,NULL,src,order[(w->base+t)%bases],host,path,sizeof(path))){wipe(path,sizeof(path));continue;}
        if(steam_cdn_throttle_wait(&th,host,bases,&r->abort)){wipe(path,sizeof(path));return EPIC_INSTALL_E_CANCELLED;}
        if(!w->cdn||strcmp(w->host,host)){steam_cdn_destroy(w->cdn);w->cdn=steam_cdn_create_host(host,&r->abort);if(!w->cdn){wipe(path,sizeof(path));return EPIC_INSTALL_E_MEMORY;}memcpy(w->host,host,sizeof(host));}
        size_t size=0;int status=0;uint64_t t0=np_microseconds();int rc=steam_cdn_get_into(w->cdn,path,w->comp,r->comp_cap,&size,&status);atomic_fetch_add(&r->net_us,np_microseconds()-t0);
        wipe(path,sizeof(path));
        if(rc==STEAM_IO_CANCELLED)return EPIC_INSTALL_E_CANCELLED;
        if(rc){cdn_failed(r,host);steam_cdn_destroy(w->cdn);w->cdn=NULL;last=rc==STEAM_IO_LIMIT?EPIC_INSTALL_E_CDN:EPIC_INSTALL_E_NETWORK;continue;}
        if((status==401||status==403)&&src->renew&&renewed<EPIC_INSTALL_RENEWALS){   /* signed URL expired: new link, same base again */
            ++renewed;pthread_mutex_lock(&r->lock);r->http_status=status;pthread_mutex_unlock(&r->lock);
            if(!src->renew(src->ctx,&r->abort)){
                atomic_fetch_add(&r->renewals,1);unsigned n=epic_install_cdn_count(m,c,NULL,src);
                if(n&&n<=EPIC_CDN_MAX){bases=n;cdn_order(r,c,bases,order);}--t;continue;}
            if(atomic_load(&r->abort))return EPIC_INSTALL_E_CANCELLED;}
        if(status!=200){last=chunk_refused(w,&th,host,status,t,tries);if(last==EPIC_INSTALL_E_CANCELLED)return last;continue;}
        size_t out=0;uint64_t t1=np_microseconds();int d=src->decode(src->ctx,m,c,w->comp,size,w->window,r->window_cap,&out);atomic_fetch_add(&r->decode_us,np_microseconds()-t1);atomic_fetch_add(&r->wire_bytes,size);
        if(d==EPIC_CHUNK_E_MEMORY)return EPIC_INSTALL_E_MEMORY;
        if(d||out!=m->chunks[c].window_size){cdn_failed(r,host);pthread_mutex_lock(&r->lock);r->chunk_error=d?d:EPIC_CHUNK_E_SIZE;pthread_mutex_unlock(&r->lock);last=EPIC_INSTALL_E_CDN;continue;}
        w->base=(w->base+t)%bases;*wire=size;return 0;
    }
    return last;
}
static int fetch_chunk(Worker *w,uint32_t c,size_t *wire){
    Run *r=w->run;if(r->spec->source)return fetch_chunk_source(w,c,wire);const EpicManifest *m=r->m;const EpicManifestChunk *ch=&m->chunks[c];const EpicCdnList *cdn=&r->spec->assets->cdn;
    char path[URL_MAX],host[128];
    const unsigned char *key=chunk_key(r,c);
    if(!key&&m->chunk_secrets){const EpicManifestGuid *g=&m->chunk_secrets[c].secret_guid;if(g->v[0]|g->v[1]|g->v[2]|g->v[3])return EPIC_INSTALL_E_KEY;}
    unsigned bases=cdn->base_count,order[EPIC_CDN_MAX];if(!bases||bases>EPIC_CDN_MAX)return EPIC_INSTALL_E_CDN;
    cdn_order(r,c,bases,order);unsigned tries=bases*2u<3u?3u:bases*2u;int last=EPIC_INSTALL_E_CDN;SteamCdnThrottle th;memset(&th,0,sizeof(th));
    for(unsigned t=0;t<tries;++t){
        if(atomic_load(&r->abort))return EPIC_INSTALL_E_CANCELLED;
        if(test_delay_ms)usleep(test_delay_ms*1000u);
        if(epic_install_cdn_location(m,c,r->spec->assets,NULL,order[(w->base+t)%bases],host,path,sizeof(path))){wipe(path,sizeof(path));continue;}
        if(steam_cdn_throttle_wait(&th,host,bases,&r->abort)){wipe(path,sizeof(path));return EPIC_INSTALL_E_CANCELLED;}
        if(!w->cdn||strcmp(w->host,host)){steam_cdn_destroy(w->cdn);w->cdn=steam_cdn_create_host(host,&r->abort);if(!w->cdn)return EPIC_INSTALL_E_MEMORY;memcpy(w->host,host,sizeof(host));}
        size_t size=0;int status=0;uint64_t t0=np_microseconds();int rc=steam_cdn_get_into(w->cdn,path,w->comp,r->comp_cap,&size,&status);atomic_fetch_add(&r->net_us,np_microseconds()-t0);
        wipe(path,sizeof(path));
        if(rc==STEAM_IO_CANCELLED)return EPIC_INSTALL_E_CANCELLED;
        if(rc){cdn_failed(r,host);steam_cdn_destroy(w->cdn);w->cdn=NULL;last=rc==STEAM_IO_LIMIT?EPIC_INSTALL_E_CDN:EPIC_INSTALL_E_NETWORK;continue;}
        if(status!=200){last=chunk_refused(w,&th,host,status,t,tries);if(last==EPIC_INSTALL_E_CANCELLED)return last;continue;}
        EpicChunkExpect x;memset(&x,0,sizeof(x));
        x.flags=EPIC_EXPECT_GUID|EPIC_EXPECT_WINDOW|EPIC_EXPECT_ROLLING|EPIC_VERIFY_REQUIRE_HASH|(ch->has_sha?EPIC_EXPECT_SHA1|EPIC_VERIFY_SKIP_ROLLING:0);
        memcpy(x.guid,ch->guid.v,16);memcpy(x.sha1,ch->sha,20);x.rolling=ch->hash;x.window_size=ch->window_size;x.key=key;x.key_size=key?32:0;
        size_t out=0;uint64_t t1=np_microseconds();int d=epic_chunk_decode(w->comp,size,&x,w->window,r->window_cap,&out,NULL);atomic_fetch_add(&r->decode_us,np_microseconds()-t1);atomic_fetch_add(&r->wire_bytes,size);
        if(d==EPIC_CHUNK_E_KEY)return EPIC_INSTALL_E_KEY;
        if(d==EPIC_CHUNK_E_MEMORY)return EPIC_INSTALL_E_MEMORY;
        if(d||out!=ch->window_size){cdn_failed(r,host);pthread_mutex_lock(&r->lock);r->chunk_error=d?d:EPIC_CHUNK_E_SIZE;pthread_mutex_unlock(&r->lock);last=EPIC_INSTALL_E_CDN;continue;}
        w->base=(w->base+t)%bases;*wire=size;return 0;
    }
    return last;
}
static void *worker_main(void *arg){
    Worker *w=arg;Run *r=w->run;
    for(;;){
        pthread_mutex_lock(&r->lock);
        if(!r->stop&&w->blk_next>=w->blk_end&&r->todo_next<r->todo_count){   /* next block of consecutive chunks */
            w->blk_next=r->todo_next;w->blk_end=r->todo_next+WORKER_BLOCK<r->todo_count?r->todo_next+WORKER_BLOCK:r->todo_count;r->todo_next=w->blk_end;}
        if(r->stop||w->blk_next>=w->blk_end){--r->active;pthread_cond_broadcast(&r->cond);pthread_mutex_unlock(&r->lock);break;}
        uint32_t c=r->todo[w->blk_next++];pthread_mutex_unlock(&r->lock);
        size_t wire=0;int rc=fetch_chunk(w,c,&wire),sys=0;
        if(!rc){uint64_t t2=np_microseconds();rc=scatter(r,w,c,w->window,&sys);atomic_fetch_add(&r->write_us,np_microseconds()-t2);}
        if(rc){run_fail(r,rc,sys);continue;}
        pthread_mutex_lock(&r->lock);r->done[c]=1;r->dirty=1;++r->chunks_done;r->download_done+=r->m->chunks[c].file_size;
        for(uint32_t k=r->rev_first[c];k<r->rev_first[c+1];++k)r->write_done+=r->m->parts[r->rev[k]].size;
        pthread_cond_broadcast(&r->cond);pthread_mutex_unlock(&r->lock);
    }
    {int err=worker_fds_close(w);if(err)run_fail(r,err==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO,err);}
    steam_cdn_destroy(w->cdn);w->cdn=NULL;return NULL;
}
static void run_free(Run *r){
    for(unsigned i=0;i<EPIC_INSTALL_WORKERS;++i){if(r->w[i].comp){wipe(r->w[i].comp,r->comp_cap);memory_free(r->w[i].comp);}if(r->w[i].window){wipe(r->w[i].window,r->window_cap);memory_free(r->w[i].window);}}
    memory_free(r->write);memory_free(r->need);memory_free(r->done);memory_free(r->rev_first);memory_free(r->rev);memory_free(r->part_file);memory_free(r->todo);
}
/* Download order: by the first file position a chunk fills (file, offset). The manifest's chunk order is unrelated to
 * the files, so parallel workers wrote all over large files; on exFAT (USB) every write past the valid data length
 * zero-fills the gap first. In file order the workers advance through each file together. */
static const Run *order_run;
static uint64_t file_key(const Run *r,uint32_t c){uint64_t best=UINT64_MAX;
    for(uint32_t k=r->rev_first[c];k<r->rev_first[c+1];++k){uint32_t pi=r->rev[k];uint64_t key=((uint64_t)r->part_file[pi]<<40)|(r->m->parts[pi].file_offset&((1ull<<40)-1));if(key<best)best=key;}
    return best;}
static int todo_cmp(const void *a,const void *b){uint64_t x=file_key(order_run,*(const uint32_t *)a),y=file_key(order_run,*(const uint32_t *)b);return x<y?-1:x>y;}
/* Downloads the needed chunks not done yet. EPIC_INSTALL_* code. */
static int run_download(Run *r,EpicPackageStats *st,Report *rep){
    const EpicPackageSpec *s=r->spec;const EpicManifest *m=r->m;
    r->todo_count=0;r->todo_next=0;size_t comp=16,win=16;
    for(uint32_t c=0;c<m->chunk_count;++c)if(r->need[c]&&!r->done[c]){r->todo[r->todo_count++]=c;
        if(m->chunks[c].window_size>win)win=m->chunks[c].window_size;
        size_t f=m->chunks[c].file_size>EPIC_CHUNK_MAX_FILE?EPIC_CHUNK_MAX_FILE:(size_t)m->chunks[c].file_size;if(f+EPIC_CHUNK_MAX_HEADER>comp)comp=f+EPIC_CHUNK_MAX_HEADER;}
    if(!r->todo_count)return 0;
    if(s->source){   /* GOG: the compressed size is exact (MD5-checked), the window the largest chunk of the plan */
        size_t lim=s->source->max_window?s->source->max_window:EPIC_CHUNK_MAX_WINDOW;comp=16;
        for(uint32_t i=0;i<r->todo_count;++i){uint64_t f=m->chunks[r->todo[i]].file_size;if(f>lim+lim/8u+1024u)return EPIC_INSTALL_E_CDN;if(f+1>comp)comp=(size_t)f+1;}
        if(win>lim)return EPIC_INSTALL_E_CDN;
    }else{
    if(win>EPIC_CHUNK_MAX_WINDOW)return EPIC_INSTALL_E_CDN;
    /* The chunk file is at most its declared CDN size; a stored (uncompressed) chunk needs the whole window. */
    if(comp<win+EPIC_CHUNK_MAX_HEADER)comp=EPIC_CHUNK_COMPRESS_BOUND(win)+EPIC_CHUNK_MAX_HEADER;}
    order_run=r;qsort(r->todo,r->todo_count,sizeof(r->todo[0]),todo_cmp);order_run=NULL;   /* one install at a time (download thread) */
    unsigned want=s->workers?s->workers:4u;if(want>EPIC_INSTALL_WORKERS)want=EPIC_INSTALL_WORKERS;if(want>r->todo_count)want=r->todo_count;
    size_t budget=s->buffer_budget?s->buffer_budget:16u*1024u*1024u,room=headroom();
    if(s->source&&room>48u*1024u*1024u)room-=32u*1024u*1024u;   /* GOG's large budget: covers and the UI keep 32 MiB */
    if(room<budget)budget=room;
    /* GOG chunks reach ~10 MiB (window + compressed ~20 MiB per worker): more than DOWNLOAD_BUFFER_BUDGET at the minimum
     * memory budget (16 MiB; PS5 trial 2026-10-29, "za mało pamięci" on every GOG game). The free managed memory decides
     * instead: two workers when they fit with 16 MiB to spare, else one. */
    if(budget<2u*(comp+win)&&room>=2u*(comp+win)+16u*1024u*1024u)budget=2u*(comp+win);
    else if(budget<comp+win&&room>=comp+win)budget=comp+win;
    while(want>1&&(size_t)want*(comp+win)>budget)--want;
    if((size_t)want*(comp+win)>budget&&budget<comp+win)return EPIC_INSTALL_E_MEMORY;
    if(s->cdn_prepare){
        uint32_t best=UINT32_MAX;
        for(uint32_t c=0,n=0;c<m->chunk_count&&n<16;++c)if(r->need[c]&&!r->done[c]){
            if(best==UINT32_MAX||m->chunks[c].file_size>m->chunks[best].file_size)best=c;++n;}
        if(best!=UINT32_MAX)s->cdn_prepare(s->ctx,m,best,s->assets,s->source,r->manual,r->automatic);
    }
    if(s->cancel&&atomic_load(s->cancel))return EPIC_INSTALL_E_CANCELLED;
    r->comp_cap=comp;r->window_cap=win;
    for(unsigned i=0;i<want;++i){Worker *w=&r->w[i];memset(w,0,sizeof(*w));worker_fds_init(w);w->run=r;w->base=w->initial_base=r->manual[0]||r->automatic[0]?0:i;w->group=UINT32_MAX;
        if(!(w->comp=memory_alloc(comp))||!(w->window=memory_alloc(win))){memory_free(w->comp);w->comp=NULL;break;}r->workers=i+1;}
    if(!r->workers)return EPIC_INSTALL_E_MEMORY;
    r->stop=0;r->error=0;r->active=0;r->retry_after=0;atomic_store(&r->abort,0);
    pthread_attr_t attr;int attr_ok=!pthread_attr_init(&attr);if(attr_ok)(void)pthread_attr_setstacksize(&attr,WORKER_STACK);
    pthread_mutex_lock(&r->lock);
    for(unsigned i=0;i<r->workers;++i){Worker *w=&r->w[i];if(!pthread_create(&w->thread,attr_ok?&attr:NULL,worker_main,w)){w->started=1;++r->active;}}
    unsigned started=r->active;pthread_mutex_unlock(&r->lock);
    if(attr_ok)pthread_attr_destroy(&attr);
    if(!started)return EPIC_INSTALL_E_MEMORY;
    uint64_t flushed=np_milliseconds(),measured=flushed;st->phase=EPIC_PROGRESS_DOWNLOAD;
    for(;;){
        pthread_mutex_lock(&r->lock);
        if(r->active){struct timespec at;clock_gettime(CLOCK_REALTIME,&at);at.tv_nsec+=200000000L;if(at.tv_nsec>=1000000000L){at.tv_nsec-=1000000000L;++at.tv_sec;}pthread_cond_timedwait(&r->cond,&r->lock,&at);}
        int active=r->active,dirty=r->dirty;st->download_done=r->download_done;st->write_done=r->write_done;st->chunks_done=r->chunks_done;st->http_status=r->http_status;st->chunk_error=r->chunk_error;
        if(s->cancel&&atomic_load(s->cancel)&&!r->stop){r->stop=1;if(!r->error)r->error=EPIC_INSTALL_E_CANCELLED;atomic_store(&r->abort,1);}
        uint8_t *snap=NULL;uint64_t now=np_milliseconds();
        if(dirty&&(now-flushed>=EPIC_INSTALL_FLUSH_MS||!active)){snap=memory_alloc(m->chunk_count?m->chunk_count:1);if(snap){memcpy(snap,r->done,m->chunk_count);r->dirty=0;}}
        pthread_mutex_unlock(&r->lock);
        if(snap){(void)journal_save(s->game_dir,s->package,m,snap);memory_free(snap);flushed=now;}
        report(rep,0);
        /* Every 10 s: KiB/s on the wire and the share of worker time in network / decode / write (per mille). */
        if(now-measured>=10000||!active){uint64_t n=atomic_exchange(&r->net_us,0),d=atomic_exchange(&r->decode_us,0),w=atomic_exchange(&r->write_us,0),b=atomic_exchange(&r->wire_bytes,0),all=n+d+w,ms=now-measured?now-measured:1;
            diag_emit(DIAG_DEPOT_STAGE,60,(int)(b/ms>2000000?2000000:b/ms));   /* bytes/ms = KB/s */
            if(all){diag_emit(DIAG_DEPOT_STAGE,61,(int)(n*1000/all));diag_emit(DIAG_DEPOT_STAGE,62,(int)(d*1000/all));diag_emit(DIAG_DEPOT_STAGE,63,(int)(w*1000/all));}
            diag_emit(DIAG_DEPOT_STAGE,64,(int)r->workers);
            {uint64_t o=atomic_exchange(&r->open_us,0),cl=atomic_exchange(&r->close_us,0),pw=atomic_exchange(&r->pwrite_us,0),n2=atomic_exchange(&r->opens,0),sw=atomic_exchange(&r->slot_wait_us,0);
             if(w){diag_emit(DIAG_DEPOT_STAGE,65,(int)(o*1000/w));diag_emit(DIAG_DEPOT_STAGE,66,(int)(cl*1000/w));diag_emit(DIAG_DEPOT_STAGE,67,(int)(pw*1000/w));
                   diag_emit(DIAG_DEPOT_STAGE,69,(int)(sw*1000/w>1000?1000:sw*1000/w));}   /* of the write time, per mille (69: waiting for a create slot) */
             diag_emit(DIAG_DEPOT_STAGE,68,(int)(n2>2000000?2000000:n2));}   /* files opened (staged or direct) in the period */
            measured=now;}
        if(!active)break;
    }
    for(unsigned i=0;i<r->workers;++i)if(r->w[i].started){pthread_join(r->w[i].thread,NULL);r->w[i].started=0;}
    /* Buffers go with the round (a verification round sizes them again). */
    for(unsigned i=0;i<r->workers;++i){Worker *w=&r->w[i];if(w->comp){wipe(w->comp,r->comp_cap);memory_free(w->comp);}if(w->window){wipe(w->window,r->window_cap);memory_free(w->window);}w->comp=w->window=NULL;}
    r->workers=0;
    report(rep,1);
    st->sys_errno=r->sys_errno;st->renewals=atomic_load(&r->renewals);
    if(r->error)return r->error;
    for(uint32_t c=0;c<m->chunk_count;++c)if(r->need[c]&&!r->done[c])return EPIC_INSTALL_E_CDN;
    return 0;
}

/* ------------------------------------------------------------------ package */
static int fold_cmp(const void *a,const void *b){return storage_name_compare_fold(*(const char *const *)a,*(const char *const *)b);}
static int mkdirs_for(const char *game,const char *name){
    char p[PATHBUF];size_t g=strlen(game);if(g+1+strlen(name)>=PATHBUF){errno=ENAMETOOLONG;return -1;}
    memcpy(p,game,g);p[g]='/';
    for(size_t i=0;name[i];++i){
        if(name[i]!='/')continue;memcpy(p+g+1,name,i);p[g+1+i]=0;struct stat st;
        if(!lstat(p,&st)){if(S_ISDIR(st.st_mode))continue;errno=S_ISLNK(st.st_mode)?ELOOP:ENOTDIR;return -1;}
        if(errno!=ENOENT||(mkdir(p,0755)&&errno!=EEXIST))return -1;
    }
    return 0;
}
static int replace_file(const char *from,const char *to){
    if(!rename(from,to))return 0;
    if(errno==EEXIST||errno==EACCES||errno==EPERM){struct stat st;if(!lstat(to,&st)&&!S_ISDIR(st.st_mode)&&!unlink(to)&&!rename(from,to))return 0;}
    return -1;
}
int epic_install_package(const EpicPackageSpec *s,EpicPackageStats *st){
    EpicPackageStats local;if(!st)st=&local;memset(st,0,sizeof(*st));
    if(!s||!s->game_dir||!s->package||!s->target||(!s->assets&&!(s->source&&s->source->chunk_url&&s->source->decode)))return EPIC_INSTALL_E_ARGUMENT;
    const EpicManifest *m=s->target;Report rep={s->progress,s->ctx,st,0};
    Run *r=memory_calloc(1,sizeof(*r));if(!r)return EPIC_INSTALL_E_MEMORY;
    r->spec=s;r->m=m;atomic_init(&r->abort,0);atomic_init(&r->renewals,0);
    if(pthread_mutex_init(&r->lock,NULL)){memory_free(r);return EPIC_INSTALL_E_MEMORY;}
    if(pthread_cond_init(&r->cond,NULL)){pthread_mutex_destroy(&r->lock);memory_free(r);return EPIC_INSTALL_E_MEMORY;}
    if(pthread_mutex_init(&r->slot_lock,NULL)){pthread_cond_destroy(&r->cond);pthread_mutex_destroy(&r->lock);memory_free(r);return EPIC_INSTALL_E_MEMORY;}
    if(pthread_cond_init(&r->slot_cond,NULL)){pthread_mutex_destroy(&r->slot_lock);pthread_cond_destroy(&r->cond);pthread_mutex_destroy(&r->lock);memory_free(r);return EPIC_INSTALL_E_MEMORY;}
    int rc=EPIC_INSTALL_OK;EpicManifestPlan plan;memset(&plan,0,sizeof(plan));const char **names=NULL;size_t name_count=0;
    unsigned char *buf=NULL,*direct=NULL;char p[PATHBUF],q[PATHBUF];
    /* ---- plan ---- */
    int pr=epic_manifest_plan(m,s->previous,&plan);
    if(pr){rc=pr==EPIC_MANIFEST_E_ALLOC?EPIC_INSTALL_E_MEMORY:EPIC_INSTALL_E_ARGUMENT;goto done;}
    if(plan.fold_conflicts){rc=EPIC_INSTALL_E_PLAN;goto done;}
    r->write=plan.file_action;plan.file_action=NULL;
    if(s->rewrite)for(uint32_t i=0;i<m->file_count;++i)if(s->rewrite[i])r->write[i]=EPIC_PLAN_WRITE;
    size_t gl=strlen(s->game_dir);
    r->need=memory_calloc(m->chunk_count?m->chunk_count:1,1);r->done=memory_calloc(m->chunk_count?m->chunk_count:1,1);
    r->rev_first=memory_calloc((size_t)m->chunk_count+1u,sizeof(uint32_t));r->part_file=memory_alloc((m->part_count?m->part_count:1)*sizeof(uint32_t));
    r->todo=memory_alloc((m->chunk_count?m->chunk_count:1)*sizeof(uint32_t));buf=memory_alloc(IO_BLOCK);
    if(!r->need||!r->done||!r->rev_first||!r->part_file||!r->todo||!buf){rc=EPIC_INSTALL_E_MEMORY;goto done;}
    uint64_t write_bytes=0;uint32_t write_parts=0;
    for(uint32_t i=0;i<m->file_count;++i){const EpicManifestFile *f=&m->files[i];
        if(gl+2+strlen(f->name)>=STORAGE_PATH_MAX||reserved_name(f->name)){rc=EPIC_INSTALL_E_PLAN;goto done;}
        if(f->link_target)r->write[i]=EPIC_PLAN_KEEP;   /* symbolic links: not on exFAT and not used by Windows builds */
        if(!r->write[i])continue;
        ++st->files_total;write_bytes+=f->size;write_parts+=f->part_count;
        for(uint32_t k=0;k<f->part_count;++k){uint32_t pi=f->part_first+k;r->part_file[pi]=i;r->need[m->parts[pi].chunk]=1;++r->rev_first[m->parts[pi].chunk+1];}}
    for(uint32_t c=0;c<m->chunk_count;++c)r->rev_first[c+1]+=r->rev_first[c];
    r->rev=memory_alloc((write_parts?write_parts:1)*sizeof(uint32_t));uint32_t *fill=memory_alloc(((size_t)m->chunk_count+1u)*sizeof(uint32_t));
    if(!r->rev||!fill){memory_free(fill);rc=EPIC_INSTALL_E_MEMORY;goto done;}
    memcpy(fill,r->rev_first,((size_t)m->chunk_count+1u)*sizeof(uint32_t));
    for(uint32_t i=0;i<m->file_count;++i){if(!r->write[i])continue;const EpicManifestFile *f=&m->files[i];
        for(uint32_t k=0;k<f->part_count;++k){uint32_t pi=f->part_first+k;r->rev[fill[m->parts[pi].chunk]++]=pi;}}
    memory_free(fill);
    st->write_total=write_bytes;
    for(uint32_t c=0;c<m->chunk_count;++c)if(r->need[c]){++st->chunks_total;st->download_total+=m->chunks[c].file_size;}
    /* Names of every package's target (fold-sorted): an update never removes a file another package or a case variant keeps. */
    name_count=m->file_count;for(unsigned k=0;k<s->other_count;++k)if(s->others[k])name_count+=s->others[k]->file_count;
    names=memory_alloc((name_count?name_count:1)*sizeof(*names));if(!names){rc=EPIC_INSTALL_E_MEMORY;goto done;}
    {size_t n=0;for(uint32_t i=0;i<m->file_count;++i)names[n++]=m->files[i].name;
        for(unsigned k=0;k<s->other_count;++k)if(s->others[k])for(uint32_t i=0;i<s->others[k]->file_count;++i)names[n++]=s->others[k]->files[i].name;
        qsort(names,n,sizeof(*names),fold_cmp);}
    if(meta(r->stage,s->game_dir,"epic-stage-",s->package)){rc=EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
    /* ---- layout: direct (fresh package) or staged; a journal keeps the layout it was written with ---- */
    int journal=journal_load(s->game_dir,s->package,m,r->done)==0,was_direct=marked(s->game_dir,"epic-direct-",s->package);
    int use_direct=journal?was_direct&&!s->previous&&!s->rewrite:direct_eligible(s);
    if(journal&&was_direct&&!use_direct){journal=0;memset(r->done,0,m->chunk_count?m->chunk_count:1);}   /* the package changed role: staged from zero */
    uint32_t staged_files=0;
    if(use_direct){
        if(!(direct=memory_calloc(m->file_count?m->file_count:1,1))){rc=EPIC_INSTALL_E_MEMORY;goto done;}
        /* Names other packages list too (any case) stay staged: the later package's commit replaces them as before. */
        const char **other=NULL;size_t on=0;for(unsigned k=0;k<s->other_count;++k)if(s->others[k])on+=s->others[k]->file_count;
        if(on){if(!(other=memory_alloc(on*sizeof(*other)))){rc=EPIC_INSTALL_E_MEMORY;goto done;}
            on=0;for(unsigned k=0;k<s->other_count;++k)if(s->others[k])for(uint32_t i=0;i<s->others[k]->file_count;++i)other[on++]=s->others[k]->files[i].name;
            qsort(other,on,sizeof(*other),fold_cmp);}
        for(uint32_t i=0;i<m->file_count;++i){const char *name=m->files[i].name;
            direct[i]=r->write[i]&&!(on&&bsearch(&name,other,on,sizeof(*other),fold_cmp));if(r->write[i]&&!direct[i])++staged_files;}
        memory_free(other);r->direct=direct;
    }else for(uint32_t i=0;i<m->file_count;++i)if(r->write[i])++staged_files;
    int resumed_commit=commit_marked(s->game_dir,s->package)&&journal;
    if(resumed_commit&&stage_migrate(r->stage,m->file_count)){rc=EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
    /* A commit interrupted after the verification: every file to write is still staged or already in place with the
     * right content; anything else (a repair mask, a damaged file) goes through the download and verification again. */
    for(uint32_t i=0;resumed_commit&&i<m->file_count;++i){
        const EpicManifestFile *f=&m->files[i];struct stat fs;if(!r->write[i]||!f->size)continue;
        /* A staged file is hashed again (the crash may have come before its data reached the medium); a missing one
         * was moved already and its installed copy must match. */
        stage_file(p,r->stage,i);
        if(!(direct&&direct[i])&&!lstat(p,&fs)){if(!S_ISREG(fs.st_mode)||file_check(p,m,f,buf,s->cancel,NULL))resumed_commit=0;continue;}
        if(fmt(q,PATHBUF,"%s/%s",s->game_dir,f->name)||file_check(q,m,f,buf,s->cancel,NULL))resumed_commit=0;
    }
    if(!resumed_commit){
        /* ---- journal (same target: continue), staging, space ---- */
        if(!journal){(void)remove_tree_flat(r->stage);memset(r->done,0,m->chunk_count?m->chunk_count:1);
            /* The layout of this run, durable before its first chunk (a resumed run must look for the data in the same place). */
            if(use_direct?mark_file(s->game_dir,"epic-direct-",s->package):(!meta(p,s->game_dir,"epic-direct-",s->package)&&unlink(p)&&errno!=ENOENT)){
                rc=errno==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}}
        /* Resumed chunks count as done (the bar continues where the pause left it, 2026-10-28), not as a smaller total. */
        for(uint32_t c=0;c<m->chunk_count;++c)if(r->need[c]&&r->done[c]){++st->chunks_resumed;++r->chunks_done;r->download_done+=m->chunks[c].file_size;
            for(uint32_t x=r->rev_first[c];x<r->rev_first[c+1];++x)r->write_done+=m->parts[r->rev[x]].size;}
        st->download_done=r->download_done;st->write_done=r->write_done;st->chunks_done=r->chunks_done;
        if(staged_files&&mkdir(r->stage,0755)&&errno!=EEXIST){rc=errno==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
        if(staged_files&&stage_migrate(r->stage,m->file_count)){rc=errno==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
        /* Data already written: staged files, and (resumed direct run only) files in place. */
        uint64_t staged=0;struct stat fs;
        for(uint32_t i=0;i<m->file_count;++i)if(r->write[i]){int d=direct&&direct[i];if(d&&!journal)continue;
            if(d?fmt(p,PATHBUF,"%s/%s",s->game_dir,m->files[i].name):(stage_file(p,r->stage,i),0))continue;
            if(!lstat(p,&fs)&&S_ISREG(fs.st_mode))staged+=(uint64_t)fs.st_size;}
        uint64_t need=write_bytes>staged?write_bytes-staged:0;
        int sc=install_space_check(s->game_dir,need+s->reserve,NULL);
        if(sc==1){rc=EPIC_INSTALL_E_SPACE;goto done;}
        if(sc<0){rc=EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
        /* ---- download + verify rounds ---- */
        for(unsigned round=0;;++round){
            st->rounds=round+1;
            rc=run_download(r,st,&rep);
            if(rc)goto done;
            st->phase=EPIC_PROGRESS_VALIDATE;st->phase_done=0;st->phase_total=write_bytes;report(&rep,1);
            unsigned bad=0;
            for(uint32_t i=0;i<m->file_count;++i){
                if(!r->write[i])continue;const EpicManifestFile *f=&m->files[i];
                if(direct&&direct[i]){if(fmt(p,PATHBUF,"%s/%s",s->game_dir,f->name)){rc=EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}}else stage_file(p,r->stage,i);
                /* The data reaches the medium before the commit marker trusts it (as Steam's staged files). */
                int v=f->size?file_check_ex(p,m,f,buf,s->cancel,&rep,1):0;
                if(v==-2){rc=errno==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}   /* the fsync */
                if(v<0){rc=errno==ECANCELED?EPIC_INSTALL_E_CANCELLED:EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
                if(v==0)continue;
                /* Wrong data: its chunks are fetched again (the journal had them without the data reaching the disk);
                 * the totals grow by what the next round fetches and writes again (progress never goes back). */
                ++bad;(void)unlink(p);
                for(uint32_t k=0;k<f->part_count;++k){uint32_t c=m->parts[f->part_first+k].chunk;if(!r->done[c])continue;r->done[c]=0;
                    ++st->chunks_total;st->download_total+=m->chunks[c].file_size;for(uint32_t x=r->rev_first[c];x<r->rev_first[c+1];++x)st->write_total+=m->parts[r->rev[x]].size;}
            }
            if(!bad)break;
            r->dirty=1;(void)journal_save(s->game_dir,s->package,m,r->done);
            if(round+1>=EPIC_INSTALL_ROUNDS){rc=EPIC_INSTALL_E_DAMAGED;goto done;}
        }
        (void)journal_save(s->game_dir,s->package,m,r->done);
        if(commit_mark(s->game_dir,s->package)){rc=errno==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
#ifdef EPIC_INSTALL_TEST
        {const char *x=getenv("EPIC_TEST_EXIT_AFTER_MARK");if(x&&strtoul(x,NULL,10)==s->package){fflush(NULL);_exit(0);}}   /* power loss after the marker */
#endif
    }
    /* ---- commit: staged files into place, removals, stored manifest (idempotent after an interruption) ---- */
    st->phase=EPIC_PROGRESS_COMMIT;st->phase_done=0;st->phase_total=write_bytes;report(&rep,1);
    /* Removed files first (with their emptied folders): a name that turns from a file into a folder or back is free
     * before the new file moves in. */
    if(s->previous)for(uint32_t k=0;k<plan.removed_count;++k){
        const char *name=s->previous->files[plan.removed[k]].name;
        if(reserved_name(name)||bsearch(&name,names,name_count,sizeof(*names),fold_cmp))continue;   /* kept under a case variant or by another package */
        if(fmt(q,PATHBUF,"%s/%s",s->game_dir,name))continue;
        if(unlink(q)&&errno!=ENOENT&&errno!=EISDIR&&errno!=EPERM){rc=EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
        prune_dirs(s->game_dir,name);++st->removed;
    }
    for(uint32_t i=0;i<m->file_count;++i){
        if(!r->write[i])continue;const EpicManifestFile *f=&m->files[i];
        if(s->cancel&&atomic_load(s->cancel)){rc=EPIC_INSTALL_E_CANCELLED;goto done;}
        if(direct&&direct[i]&&f->size){++st->files_done;st->phase_done+=f->size;report(&rep,0);continue;}   /* written in place, verified */
        if(fmt(q,PATHBUF,"%s/%s",s->game_dir,f->name)||mkdirs_for(s->game_dir,f->name)){rc=EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
        stage_file(p,r->stage,i);struct stat fs;
        if(!f->size){int fd=open(q,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644);if(fd<0||close(fd)){rc=EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}(void)unlink(p);}
        else if(!lstat(p,&fs)){if(replace_file(p,q)){rc=errno==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}}
        else if(errno!=ENOENT){rc=EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
        /* else: moved by the interrupted commit before. */
        ++st->files_done;st->phase_done+=f->size;report(&rep,0);
    }
    if(epic_install_manifest_save(s->game_dir,s->package,m)){rc=errno==ENOSPC?EPIC_INSTALL_E_SPACE:EPIC_INSTALL_E_IO;st->sys_errno=errno;goto done;}
    (void)epic_install_discard(s->game_dir,s->package);
    report(&rep,1);
done:
    if(rc==EPIC_INSTALL_E_CANCELLED&&s->cancel&&!atomic_load(s->cancel))rc=EPIC_INSTALL_E_CDN;
    if(rc==EPIC_INSTALL_E_CDN)st->retry_after=r->retry_after;
    memory_free(names);memory_free(buf);epic_manifest_plan_free(&plan);run_free(r);
    memory_free(direct);pthread_cond_destroy(&r->slot_cond);pthread_mutex_destroy(&r->slot_lock);
    pthread_cond_destroy(&r->cond);pthread_mutex_destroy(&r->lock);memory_free(r);
    return rc;
}
int epic_install_remove_package(const char *game,uint32_t pkg,const EpicManifest *prev,const EpicManifest *const *others,unsigned other_count){
    if(!game||!pkg){errno=EINVAL;return -1;}
    if(prev){
        size_t n=0;for(unsigned k=0;k<other_count;++k)if(others[k])n+=others[k]->file_count;
        const char **names=memory_alloc((n?n:1)*sizeof(*names));if(!names){errno=ENOMEM;return -1;}
        n=0;for(unsigned k=0;k<other_count;++k)if(others[k])for(uint32_t i=0;i<others[k]->file_count;++i)names[n++]=others[k]->files[i].name;
        qsort(names,n,sizeof(*names),fold_cmp);
        for(uint32_t i=0;i<prev->file_count;++i){const char *name=prev->files[i].name;char q[PATHBUF];
            if(reserved_name(name)||(n&&bsearch(&name,names,n,sizeof(*names),fold_cmp)))continue;
            if(fmt(q,PATHBUF,"%s/%s",game,name))continue;
            if(unlink(q)&&errno!=ENOENT&&errno!=EISDIR&&errno!=EPERM){int e=errno;memory_free(names);errno=e;return -1;}
            prune_dirs(game,name);}
        memory_free(names);
    }
    (void)epic_install_discard(game,pkg);
    return epic_install_manifest_remove(game,pkg);
}

/* ------------------------------------------------------------------ verify */
void epic_verify_free(EpicVerifyReport *r){if(!r)return;memory_free(r->bad);memset(r,0,sizeof(*r));}
int epic_install_verify(const char *game,const EpicManifest *m,const EpicManifest *const *later,unsigned later_count,atomic_int *cancel,
                        EpicInstallProgressFn progress,void *ctx,EpicVerifyReport *out){
    if(!game||!m||!out){errno=EINVAL;return -1;}memset(out,0,sizeof(*out));
    out->bad=memory_calloc(m->file_count?m->file_count:1,1);unsigned char *buf=memory_alloc(IO_BLOCK);
    if(!out->bad||!buf){memory_free(buf);epic_verify_free(out);errno=ENOMEM;return -1;}
    out->file_count=m->file_count;EpicPackageStats st;memset(&st,0,sizeof(st));st.phase=EPIC_PROGRESS_CHECK;
    for(uint32_t i=0;i<m->file_count;++i)if(!m->files[i].link_target)st.phase_total+=m->files[i].size;
    Report rep={progress,ctx,&st,0};report(&rep,1);int damage=0;
    for(uint32_t i=0;i<m->file_count;++i){
        const EpicManifestFile *f=&m->files[i];if(f->link_target)continue;
        int shadowed=0;for(unsigned k=0;k<later_count&&!shadowed;++k)shadowed=later[k]&&epic_manifest_find(later[k],f->name)!=NULL;
        if(shadowed){st.phase_done+=f->size;continue;}
        char p[PATHBUF];if(fmt(p,PATHBUF,"%s/%s",game,f->name)){memory_free(buf);epic_verify_free(out);return -1;}
        uint64_t before=st.phase_done;struct stat fs;int missing=lstat(p,&fs)!=0;
        /* An empty file: present and empty (manifests differ on the SHA-1 they store for no data). */
        int v=missing?1:!f->size?!(S_ISREG(fs.st_mode)&&fs.st_size==0):file_check(p,m,f,buf,cancel,&rep);
        if(v<0){int e=errno;memory_free(buf);epic_verify_free(out);errno=e;return -1;}
        ++out->files_checked;out->bytes_checked+=f->size;
        if(v){out->bad[i]=1;damage=1;if(missing)++out->files_missing;else ++out->files_bad;}
        st.phase_done=before+f->size;report(&rep,0);
    }
    report(&rep,1);memory_free(buf);return damage;
}
