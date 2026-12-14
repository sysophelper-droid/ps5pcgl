/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Game data worker: public store descriptions and metadata lookups | Wątek danych gier: opisy ze sklepu publicznego i wyszukiwanie metadanych */
/* "Dane gier" worker (game_meta.h, docs/GAME_DESCRIPTIONS.md, docs/LOCAL_GAMES.md section 11). Diagnostics: DIAG_GAME_META
 * with fixed codes and counts / negative STEAM_IO_* codes only - never names, queries, AppIDs or descriptions. */
#include "game_meta.h"
#include "diagnostics.h"
#include "i18n.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "private_store.h"
#include "provider.h"
#include "steam_transport.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#define CACHE_MAGIC "GMDS"
#define CACHE_VERSION 1u
#define CACHE_FILE_MAX (16u+GAME_META_CACHE_MAX*(4u+4u+1u+8u+2u+STEAM_STORE_DESCRIPTION_MAX)+4u)
#define AUTO_IDLE_MS 15000u          /* no local game needs a lookup: look again after this */
#define AUTO_BACKOFF_MS 600000u      /* a transient failure of one game's lookup */
#define BACKOFF_SLOTS 32u
enum {ACT_NONE,ACT_JOB,ACT_SEARCH,ACT_DESC,ACT_AUTO};
enum {JOB_PICK=1,JOB_UNMATCH=2,JOB_RENAME=3};
typedef struct {uint32_t id,source;uint8_t found;uint64_t fetched,used;char text[STEAM_STORE_DESCRIPTION_MAX];} DescEntry;
/* Full description: text managed (len + 1 bytes, NULL when not found), revision unique per stored text. */
#define FULL_MAGIC "GMDF"
#define FULL_VERSION 1u
#define FULL_RECORD 21u              /* u32 id, u32 source, u8 found, u64 fetched, u32 length */
typedef struct {uint32_t id,source,revision,len;uint8_t found;uint64_t fetched,used;char *text;} FullEntry;
struct GameMeta {
    pthread_t thread;pthread_mutex_t lock;pthread_cond_t cond;int started,stop;atomic_int cancel;
    GameMetaConfig cfg;char dir[STORAGE_PATH_MAX];unsigned gap_ms;
    DescEntry *cache;unsigned cache_count;int cache_dirty;uint64_t clock;   /* lock */
    FullEntry full[GAME_META_FULL_ENTRIES];unsigned full_count;size_t full_bytes,full_cap;int full_dirty;uint32_t full_revision;   /* lock */
    uint32_t want,failed_id;uint64_t failed_until;
    GameMetaSearch search;int search_pending;
    /* The chosen result is copied when the pick is asked for: the UI closes the results (game_meta_search_clear) in the same
     * frame, before the worker runs the job (1.4.3: every pick failed with a stale errno, game.meta 11/35). */
    int job_kind,job_state;uint32_t job_id,job_epoch;char job_name[LOCAL_NAME_MAX+1];SteamStoreResult job_pick;
    uint64_t next_auto_ms,last_request_ms;struct {uint32_t id;uint64_t until;} backoff[BACKOFF_SLOTS];unsigned backoff_next;
    GameMetaStats stats;
};
static uint64_t now_ms(void){return np_milliseconds();}
static uint64_t now_utc(void){time_t t=time(NULL);return t>0?(uint64_t)t:1;}
static void put32(unsigned char *p,uint32_t v){for(int i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static void put64(unsigned char *p,uint64_t v){for(int i=0;i<8;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t get64(const unsigned char *p){return (uint64_t)get32(p)|(uint64_t)get32(p+4)<<32;}
static uint32_t crc32_of(const unsigned char *p,size_t n){uint32_t c=0xFFFFFFFFu;while(n--){c^=*p++;for(unsigned k=0;k<8;++k)c=c&1?(c>>1)^0xEDB88320u:c>>1;}return ~c;}
static int text_ok(const unsigned char *s,size_t n){
    for(size_t i=0;i<n;){unsigned char c=s[i];size_t k=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:0;
        if(!k||k>n-i||(k==1&&(c<0x20||c==0x7f)))return 0;for(size_t j=1;j<k;++j)if((s[i+j]&0xc0)!=0x80)return 0;i+=k;}
    return 1;}
/* The AppID a description belongs to (Steam: the id; local: its match; others: 0). */
static uint32_t source_of(uint32_t id){const ProviderOps *o=provider_for_game(id);return o&&o->steam_appid?o->steam_appid(id):0;}
/* Descriptions follow the app language (2026-11-02): Polish or English (every other language: English, the stores' fallback).
 * The language is part of the cache key — bit 29 of the source for English (a Steam AppID is below 2^28, game_id.h) — so
 * the entries written before (Polish) stay valid for Polish and a switch fetches the other language; the file format is
 * unchanged. Bit 28 was English in 1.0.3, whose Epic entries could hold Polish catalog texts: never matched again. */
static int desc_lang(void){return i18n_builtin_language()==I18N_LANG_PL?I18N_LANG_PL:I18N_LANG_EN;}
static uint32_t desc_key(uint32_t id,int lang){return source_of(id)|(lang==I18N_LANG_PL?0u:1u<<29);}
/* ProviderOps.description, else the public Steam store page of the game's Steam AppID (Steam, local games). */
static int has_descriptions(uint32_t id){const ProviderOps *o=provider_for_game(id);return o&&(o->description||o->steam_appid);}
static int describe(uint32_t id,int lang,atomic_int *cancel,char *out,size_t capacity,char *full,size_t full_capacity){
    const ProviderOps *o=provider_for_game(id);out[0]=0;full[0]=0;if(!o)return STEAM_IO_NOT_FOUND;
    if(o->description)return o->description(id,cancel,out,capacity,full,full_capacity);
    uint32_t appid=o->steam_appid?o->steam_appid(id):0;return appid?steam_store_descriptions(appid,lang,out,capacity,full,full_capacity,cancel):STEAM_IO_NOT_FOUND;}
/* Short text from a full one (a platform without a short text): lines joined with spaces, cut on a character with "…". */
static void flatten(const char *in,char *out,size_t cap){
    size_t o=0,n=strlen(in);int space=0,cut=0;
    for(size_t i=0;i<n;){unsigned char c=(unsigned char)in[i];size_t k=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:4;if(k>n-i)break;
        if(c=='\n'||c==' '){space=o>0;++i;continue;}
        if(o+(size_t)space+k>=cap){cut=1;break;}if(space)out[o++]=' ';space=0;memcpy(out+o,in+i,k);o+=k;i+=k;}
    if(cut){while(o&&o+3>=cap){--o;while(o&&((unsigned char)out[o]&0xc0)==0x80)--o;}while(o&&out[o-1]==' ')--o;if(o+3<cap){memcpy(out+o,"\xe2\x80\xa6",3);o+=3;}}
    out[o]=0;}

/* ---------------- disk cache ---------------- */
static void cache_load(GameMeta *m){
    if(!m->dir[0])return;PrivateStore st;if(private_store_open(&st,m->dir,GAME_META_CACHE_LOCK)){diag_emit(DIAG_GAME_META,8,errno);return;}
    unsigned char *b=memory_alloc(CACHE_FILE_MAX);size_t n=0;int rc=b?private_store_read(&st,GAME_META_CACHE_FILE,b,CACHE_FILE_MAX,&n):-1,e=b?errno:ENOMEM;
    private_store_close(&st);
    if(!rc){int ok=n>=16&&!memcmp(b,CACHE_MAGIC,4)&&get32(b+4)==CACHE_VERSION&&get32(b+n-4)==crc32_of(b,n-4);uint32_t count=ok?get32(b+8):0;size_t at=12;
        if(count>GAME_META_CACHE_MAX)ok=0;
        pthread_mutex_lock(&m->lock);
        for(uint32_t i=0;ok&&i<count;++i){if(n-4-at<19){ok=0;break;}DescEntry d;memset(&d,0,sizeof(d));
            d.id=get32(b+at);d.source=get32(b+at+4);d.found=b[at+8];d.fetched=get64(b+at+9);size_t len=(size_t)b[at+17]|(size_t)b[at+18]<<8;at+=19;
            if(!game_id_valid(d.id)||d.found>1||len>=STEAM_STORE_DESCRIPTION_MAX||n-4-at<len||!text_ok(b+at,len)||(d.found&&!len)){ok=0;break;}
            memcpy(d.text,b+at,len);at+=len;d.used=++m->clock;
            int dup=0;for(unsigned k=0;k<m->cache_count;++k)dup|=m->cache[k].id==d.id;if(dup){ok=0;break;}
            m->cache[m->cache_count++]=d;}
        if(!ok||at!=n-4){m->cache_count=0;e=EBADMSG;rc=-1;}
        m->stats.cache_entries=m->cache_count;pthread_mutex_unlock(&m->lock);}
    if(rc<0&&e!=ENOENT)diag_emit(DIAG_GAME_META,8,e);
    memory_free(b);
}
static void cache_save(GameMeta *m){
    pthread_mutex_lock(&m->lock);if(!m->cache_dirty||!m->dir[0]){pthread_mutex_unlock(&m->lock);return;}
    size_t size=16;for(unsigned i=0;i<m->cache_count;++i)size+=19+strlen(m->cache[i].text);
    unsigned char *b=memory_alloc(size);if(!b){pthread_mutex_unlock(&m->lock);diag_emit(DIAG_GAME_META,9,ENOMEM);return;}
    memcpy(b,CACHE_MAGIC,4);put32(b+4,CACHE_VERSION);put32(b+8,m->cache_count);size_t at=12;
    for(unsigned i=0;i<m->cache_count;++i){const DescEntry *d=&m->cache[i];size_t len=strlen(d->text);
        put32(b+at,d->id);put32(b+at+4,d->source);b[at+8]=d->found;put64(b+at+9,d->fetched);b[at+17]=(unsigned char)len;b[at+18]=(unsigned char)(len>>8);
        memcpy(b+at+19,d->text,len);at+=19+len;}
    put32(b+at,crc32_of(b,at));at+=4;m->cache_dirty=0;pthread_mutex_unlock(&m->lock);
    PrivateStore st;int rc=-1,e=0;
    if(!private_store_open(&st,m->dir,GAME_META_CACHE_LOCK)){rc=private_store_write(&st,GAME_META_CACHE_FILE,b,at);e=errno;private_store_close(&st);}else e=errno;
    memory_free(b);if(rc){diag_emit(DIAG_GAME_META,9,e);pthread_mutex_lock(&m->lock);m->cache_dirty=1;pthread_mutex_unlock(&m->lock);}
}
static DescEntry *cache_find_locked(GameMeta *m,uint32_t id){for(unsigned i=0;i<m->cache_count;++i)if(m->cache[i].id==id)return &m->cache[i];return NULL;}
static void cache_put_locked(GameMeta *m,uint32_t id,uint32_t source,int found,const char *text){
    DescEntry *d=cache_find_locked(m,id);
    if(!d){if(m->cache_count<GAME_META_CACHE_MAX)d=&m->cache[m->cache_count++];
        else{d=&m->cache[0];for(unsigned i=1;i<m->cache_count;++i)if(m->cache[i].used<d->used)d=&m->cache[i];}}
    memset(d,0,sizeof(*d));d->id=id;d->source=source;d->found=(uint8_t)(found!=0);d->fetched=now_utc();d->used=++m->clock;
    if(found)snprintf(d->text,sizeof(d->text),"%s",text);m->cache_dirty=1;m->stats.cache_entries=m->cache_count;
}
static void full_drop_locked(GameMeta *m,uint32_t id);
static void cache_drop_locked(GameMeta *m,uint32_t id){
    DescEntry *d=cache_find_locked(m,id);if(d){*d=m->cache[--m->cache_count];m->cache_dirty=1;}if(m->failed_id==id)m->failed_id=0;full_drop_locked(m,id);}
/* An entry valid for the game's current source; expired entries are still shown while a fresh one is fetched. */
static const DescEntry *valid_locked(GameMeta *m,uint32_t id,uint32_t source){DescEntry *d=cache_find_locked(m,id);return d&&d->source==source?d:NULL;}
static int expired(const DescEntry *d){uint64_t now=now_utc(),ttl=d->found?GAME_META_FOUND_TTL_S:GAME_META_NONE_TTL_S;return now<d->fetched||now-d->fetched>=ttl;}

/* ---------------- full descriptions (RAM + descriptions-full.bin) ---------------- */
static FullEntry *full_find_locked(GameMeta *m,uint32_t id){for(unsigned i=0;i<m->full_count;++i)if(m->full[i].id==id)return &m->full[i];return NULL;}
static void full_remove_locked(GameMeta *m,FullEntry *f){
    if(f->text){memset(f->text,0,f->len+1u);memory_free(f->text);m->full_bytes-=f->len+1u;}
    *f=m->full[--m->full_count];memset(&m->full[m->full_count],0,sizeof(FullEntry));m->full_dirty=1;
    m->stats.full_entries=m->full_count;m->stats.full_bytes=(uint32_t)m->full_bytes;}
static void full_drop_locked(GameMeta *m,uint32_t id){FullEntry *f=full_find_locked(m,id);if(f)full_remove_locked(m,f);}
/* Stores a copy (found: text non-empty); the least recently used entries leave first. 0, -1 no memory. */
static int full_put_locked(GameMeta *m,uint32_t id,uint32_t source,int found,const char *text,uint64_t fetched,uint64_t used){
    size_t len=found?strnlen(text,GAME_META_FULL_MAX-1u):0;full_drop_locked(m,id);if(found&&!len)found=0;
    size_t need=found?len+1u:0;if(need>m->full_cap)return -1;
    while(m->full_count&&(m->full_count>=GAME_META_FULL_ENTRIES||m->full_bytes+need>m->full_cap)){
        FullEntry *old=&m->full[0];for(unsigned i=1;i<m->full_count;++i)if(m->full[i].used<old->used)old=&m->full[i];full_remove_locked(m,old);}
    char *copy=NULL;if(need){copy=memory_alloc(need);if(!copy)return -1;memcpy(copy,text,len);copy[len]=0;}
    FullEntry *f=&m->full[m->full_count++];memset(f,0,sizeof(*f));f->id=id;f->source=source;f->found=(uint8_t)(found!=0);f->fetched=fetched;
    f->used=used;f->len=(uint32_t)len;f->text=copy;f->revision=++m->full_revision?m->full_revision:++m->full_revision;m->full_bytes+=need;m->full_dirty=1;
    m->stats.full_entries=m->full_count;m->stats.full_bytes=(uint32_t)m->full_bytes;return 0;}
static size_t full_file_max(const GameMeta *m){return 16u+(size_t)GAME_META_FULL_ENTRIES*FULL_RECORD+m->full_cap;}
static void full_load(GameMeta *m){
    if(!m->dir[0])return;PrivateStore st;if(private_store_open(&st,m->dir,GAME_META_CACHE_LOCK)){diag_emit(DIAG_GAME_META,12,errno);return;}
    size_t max=full_file_max(m);unsigned char *b=memory_alloc(max);size_t n=0;int rc=b?private_store_read(&st,GAME_META_FULL_FILE,b,max,&n):-1,e=b?errno:ENOMEM;
    private_store_close(&st);
    if(!rc){int ok=n>=16&&!memcmp(b,FULL_MAGIC,4)&&get32(b+4)==FULL_VERSION&&get32(b+n-4)==crc32_of(b,n-4);uint32_t count=ok?get32(b+8):0;size_t at=12;
        if(count>GAME_META_FULL_ENTRIES)ok=0;
        /* Validate the whole file first: a damaged one adds nothing. */
        for(uint32_t i=0;ok&&i<count;++i){if(n-4-at<FULL_RECORD){ok=0;break;}uint32_t id=get32(b+at),len=get32(b+at+17);uint8_t found=b[at+8];at+=FULL_RECORD;
            if(!game_id_valid(id)||found>1||len>=GAME_META_FULL_MAX||n-4-at<len||(found&&!len)||(!found&&len)||!html_text_valid((const char *)b+at,len)||memchr(b+at,0,len)){ok=0;break;}at+=len;}
        if(ok&&at!=n-4)ok=0;
        pthread_mutex_lock(&m->lock);at=12;
        /* Written most recent first: entries beyond the limit in force (a smaller budget) are the oldest. */
        for(uint32_t i=0;ok&&i<count;++i){uint32_t id=get32(b+at),source=get32(b+at+4),len=get32(b+at+17);uint8_t found=b[at+8];uint64_t fetched=get64(b+at+9);at+=FULL_RECORD;
            char *t=(char *)b+at;char keep=t[len];t[len]=0;
            if(!full_find_locked(m,id)&&m->full_count<GAME_META_FULL_ENTRIES&&m->full_bytes+(found?len+1u:0)<=m->full_cap)
                (void)full_put_locked(m,id,source,found,t,fetched,(uint64_t)(count-i));   /* the file's order, older than this run's */
            t[len]=keep;at+=len;}
        if(m->clock<count)m->clock=count;m->full_dirty=0;
        if(!ok){e=EBADMSG;rc=-1;}pthread_mutex_unlock(&m->lock);}
    if(rc<0&&e!=ENOENT)diag_emit(DIAG_GAME_META,12,e);
    if(b){memset(b,0,n<max?n:max);memory_free(b);}
}
static int used_desc(const void *a,const void *b){uint64_t x=(*(const FullEntry *const *)a)->used,y=(*(const FullEntry *const *)b)->used;return x<y?1:x>y?-1:0;}
static void full_save(GameMeta *m){
    pthread_mutex_lock(&m->lock);if(!m->full_dirty||!m->dir[0]){pthread_mutex_unlock(&m->lock);return;}
    size_t size=16;FullEntry *order[GAME_META_FULL_ENTRIES];for(unsigned i=0;i<m->full_count;++i){order[i]=&m->full[i];size+=FULL_RECORD+m->full[i].len;}
    qsort(order,m->full_count,sizeof(order[0]),used_desc);
    unsigned char *b=memory_alloc(size);if(!b){pthread_mutex_unlock(&m->lock);diag_emit(DIAG_GAME_META,13,ENOMEM);return;}
    memcpy(b,FULL_MAGIC,4);put32(b+4,FULL_VERSION);put32(b+8,m->full_count);size_t at=12;
    for(unsigned i=0;i<m->full_count;++i){const FullEntry *f=order[i];put32(b+at,f->id);put32(b+at+4,f->source);b[at+8]=f->found;put64(b+at+9,f->fetched);
        put32(b+at+17,f->len);at+=FULL_RECORD;if(f->len){memcpy(b+at,f->text,f->len);at+=f->len;}}
    put32(b+at,crc32_of(b,at));at+=4;m->full_dirty=0;pthread_mutex_unlock(&m->lock);
    PrivateStore st;int rc=-1,e=0;
    if(!private_store_open(&st,m->dir,GAME_META_CACHE_LOCK)){rc=private_store_write(&st,GAME_META_FULL_FILE,b,at);e=errno;private_store_close(&st);}else e=errno;
    memset(b,0,at);memory_free(b);if(rc){diag_emit(DIAG_GAME_META,13,e);pthread_mutex_lock(&m->lock);m->full_dirty=1;pthread_mutex_unlock(&m->lock);}
}
static const FullEntry *full_valid_locked(GameMeta *m,uint32_t id,uint32_t source){FullEntry *f=full_find_locked(m,id);return f&&f->source==source?f:NULL;}
static int full_expired(const FullEntry *f){uint64_t now=now_utc(),ttl=f->found?GAME_META_FOUND_TTL_S:GAME_META_NONE_TTL_S;return now<f->fetched||now-f->fetched>=ttl;}

/* ---------------- UI-thread API ---------------- */
int game_meta_description(GameMeta *m,uint32_t id,char *out,size_t capacity){
    if(out&&capacity)out[0]=0;if(!m||!id||!game_id_valid(id))return GAME_META_DESC_NONE;
    if(!has_descriptions(id))return GAME_META_DESC_MISSING;
    uint32_t source=desc_key(id,desc_lang());int state;
    pthread_mutex_lock(&m->lock);
    if(m->want!=id){m->want=id;pthread_cond_broadcast(&m->cond);}
    const DescEntry *d=valid_locked(m,id,source);
    if(d){state=d->found?GAME_META_DESC_READY:GAME_META_DESC_MISSING;if(d->found&&out&&capacity)snprintf(out,capacity,"%s",d->text);
        ((DescEntry *)d)->used=++m->clock;++m->stats.cache_hits;}
    else if(m->failed_id==id&&now_ms()<m->failed_until)state=GAME_META_DESC_ERROR;   /* never LOADING for ever; asked again later */
    else state=GAME_META_DESC_LOADING;
    pthread_mutex_unlock(&m->lock);return state;
}
int game_meta_full_description(GameMeta *m,uint32_t id,char *out,size_t capacity,uint32_t *revision){
    uint32_t held=revision?*revision:0;if(revision)*revision=0;
    if(!m||!id||!game_id_valid(id)){if(out&&capacity)out[0]=0;return GAME_META_DESC_NONE;}
    if(!has_descriptions(id)){if(out&&capacity)out[0]=0;return GAME_META_DESC_MISSING;}
    uint32_t source=desc_key(id,desc_lang());int state;
    pthread_mutex_lock(&m->lock);
    if(m->want!=id){m->want=id;pthread_cond_broadcast(&m->cond);}
    FullEntry *f=(FullEntry *)full_valid_locked(m,id,source);
    if(f){state=f->found?GAME_META_DESC_READY:GAME_META_DESC_MISSING;f->used=++m->clock;
        if(state==GAME_META_DESC_READY){if(revision)*revision=f->revision;
            if(out&&capacity&&(f->revision!=held||!revision)){size_t n=f->len<capacity-1?f->len:capacity-1;memcpy(out,f->text,n);out[n]=0;}}}
    else if(m->failed_id==id&&now_ms()<m->failed_until)state=GAME_META_DESC_ERROR;
    else state=GAME_META_DESC_LOADING;
    pthread_mutex_unlock(&m->lock);
    if(state!=GAME_META_DESC_READY&&out&&capacity)out[0]=0;
    return state;
}
int game_meta_retry(GameMeta *m,uint32_t id){
    if(!m||!game_id_valid(id)){errno=EINVAL;return -1;}
    pthread_mutex_lock(&m->lock);if(m->failed_id==id)m->failed_id=0;m->want=id;pthread_cond_broadcast(&m->cond);pthread_mutex_unlock(&m->lock);
    diag_emit(DIAG_GAME_META,14,0);return 0;
}
int game_meta_search(GameMeta *m,uint32_t id,const char *query){
    if(!m||!query||GAME_ID_PROVIDER(id)!=PROVIDER_LOCAL){errno=EINVAL;return -1;}if(!m->cfg.local){errno=ENOSYS;return -1;}
    size_t a=0,n=strlen(query);while(a<n&&query[a]==' ')++a;while(n>a&&query[n-1]==' ')--n;
    if(n==a||n-a>GAME_META_QUERY_MAX){errno=EINVAL;return -1;}
    pthread_mutex_lock(&m->lock);memset(&m->search.results,0,sizeof(m->search.results));m->search.count=0;m->search.id=id;
    memcpy(m->search.query,query+a,n-a);m->search.query[n-a]=0;m->search.state=GAME_META_SEARCH_RUNNING;++m->search.revision;
    m->search_pending=1;pthread_cond_broadcast(&m->cond);pthread_mutex_unlock(&m->lock);return 0;
}
void game_meta_search_status(GameMeta *m,GameMetaSearch *out){
    if(!out)return;memset(out,0,sizeof(*out));if(!m)return;pthread_mutex_lock(&m->lock);*out=m->search;pthread_mutex_unlock(&m->lock);}
void game_meta_search_clear(GameMeta *m){
    if(!m)return;pthread_mutex_lock(&m->lock);uint32_t r=m->search.revision;memset(&m->search,0,sizeof(m->search));m->search.revision=r+1;m->search_pending=0;pthread_mutex_unlock(&m->lock);}
static int job(GameMeta *m,int kind,uint32_t id,unsigned index,const char *name){
    if(!m||GAME_ID_PROVIDER(id)!=PROVIDER_LOCAL||!game_id_valid(id)){errno=EINVAL;return -1;}if(!m->cfg.local){errno=ENOSYS;return -1;}
    pthread_mutex_lock(&m->lock);int rc=0;
    if(m->job_state==GAME_META_JOB_RUNNING){errno=EBUSY;rc=-1;}
    else if(kind==JOB_PICK&&(m->search.id!=id||m->search.state!=GAME_META_SEARCH_READY||index>=m->search.count||!m->search.results[index].appid)){errno=EINVAL;rc=-1;}
    else{m->job_kind=kind;m->job_id=id;memset(&m->job_pick,0,sizeof(m->job_pick));if(kind==JOB_PICK)m->job_pick=m->search.results[index];
        memset(m->job_name,0,sizeof(m->job_name));if(name)snprintf(m->job_name,sizeof(m->job_name),"%s",name);
        m->job_state=GAME_META_JOB_RUNNING;pthread_cond_broadcast(&m->cond);}
    pthread_mutex_unlock(&m->lock);return rc;
}
int game_meta_pick(GameMeta *m,uint32_t id,unsigned index){return job(m,JOB_PICK,id,index,NULL);}
int game_meta_unmatch(GameMeta *m,uint32_t id){return job(m,JOB_UNMATCH,id,0,NULL);}
int game_meta_rename(GameMeta *m,uint32_t id,const char *name){if(!name||strlen(name)>LOCAL_NAME_MAX){errno=EINVAL;return -1;}return job(m,JOB_RENAME,id,0,name);}
int game_meta_job_state(GameMeta *m,uint32_t *id,uint32_t *epoch){
    if(!m)return GAME_META_JOB_NONE;pthread_mutex_lock(&m->lock);int s=m->job_state;if(id)*id=m->job_id;if(epoch)*epoch=m->job_epoch;pthread_mutex_unlock(&m->lock);return s;}
void game_meta_stats(GameMeta *m,GameMetaStats *out){if(!out)return;memset(out,0,sizeof(*out));if(!m)return;pthread_mutex_lock(&m->lock);*out=m->stats;pthread_mutex_unlock(&m->lock);}

/* ---------------- worker ---------------- */
static int backed_off(GameMeta *m,uint32_t id,uint64_t now){for(unsigned i=0;i<BACKOFF_SLOTS;++i)if(m->backoff[i].id==id&&now<m->backoff[i].until)return 1;return 0;}
static void covers_changed(GameMeta *m,uint32_t id){if(m->cfg.covers_changed)m->cfg.covers_changed(m->cfg.ctx,id);}
static void run_job(GameMeta *m){
    pthread_mutex_lock(&m->lock);int kind=m->job_kind;uint32_t id=m->job_id;char name[LOCAL_NAME_MAX+1];memcpy(name,m->job_name,sizeof(name));
    SteamStoreResult pick=m->job_pick;pthread_mutex_unlock(&m->lock);
    int rc=-1;errno=EINVAL;   /* never a stale errno of the search's sockets in the diagnostic */
    if(kind==JOB_PICK&&pick.appid)rc=local_library_set_match(m->cfg.local,id,pick.appid,pick.name);
    else if(kind==JOB_UNMATCH)rc=local_library_set_match(m->cfg.local,id,0,NULL);
    else if(kind==JOB_RENAME)rc=local_library_rename(m->cfg.local,id,name);
    int e=errno;
    if(!rc&&kind!=JOB_RENAME){pthread_mutex_lock(&m->lock);cache_drop_locked(m,id);pthread_mutex_unlock(&m->lock);covers_changed(m,id);cache_save(m);}
    diag_emit(DIAG_GAME_META,rc?11:10,rc?e:kind);
    memset(&pick,0,sizeof(pick));
    pthread_mutex_lock(&m->lock);m->job_state=rc?GAME_META_JOB_FAILED:GAME_META_JOB_DONE;++m->job_epoch;m->job_kind=0;memset(&m->job_pick,0,sizeof(m->job_pick));pthread_mutex_unlock(&m->lock);
}
static void run_search(GameMeta *m){
    pthread_mutex_lock(&m->lock);char query[GAME_META_QUERY_MAX+1];memcpy(query,m->search.query,sizeof(query));uint32_t id=m->search.id,rev=m->search.revision;
    m->search_pending=0;m->last_request_ms=now_ms();++m->stats.requests;pthread_mutex_unlock(&m->lock);
    SteamStoreResult r[STEAM_STORE_RESULTS_MAX];unsigned n=0;int rc=steam_store_search(query,r,STEAM_STORE_RESULTS_MAX,&n,&m->cancel);
    diag_emit(DIAG_GAME_META,rc?4:3,rc?-rc:(int)n);
    pthread_mutex_lock(&m->lock);
    if(m->search.revision==rev&&m->search.id==id){if(rc)m->search.state=GAME_META_SEARCH_FAILED;else{memcpy(m->search.results,r,sizeof(r));m->search.count=n;m->search.state=GAME_META_SEARCH_READY;}++m->search.revision;}
    pthread_mutex_unlock(&m->lock);
}
static void run_description(GameMeta *m,uint32_t id){
    int lang=desc_lang();uint32_t source=desc_key(id,lang);char *text=memory_alloc(STEAM_STORE_DESCRIPTION_MAX),*full=memory_alloc(GAME_META_FULL_MAX);int rc=STEAM_IO_LIMIT;
    if(text&&full){pthread_mutex_lock(&m->lock);m->last_request_ms=now_ms();++m->stats.requests;pthread_mutex_unlock(&m->lock);
        rc=describe(id,lang,&m->cancel,text,STEAM_STORE_DESCRIPTION_MAX,full,GAME_META_FULL_MAX);
        if(!rc&&!text[0]&&full[0])flatten(full,text,STEAM_STORE_DESCRIPTION_MAX);         /* only a full text: its start is the short one */
        if(!rc&&!full[0]&&text[0])snprintf(full,GAME_META_FULL_MAX,"%s",text);            /* only a short text: the tab shows it */
        if(!rc&&!text[0])rc=STEAM_IO_NOT_FOUND;}
    pthread_mutex_lock(&m->lock);
    int stored=0;
    if(!rc||rc==STEAM_IO_NOT_FOUND){cache_put_locked(m,id,source,!rc,!rc?text:"");
        stored=!full_put_locked(m,id,source,!rc,!rc?full:"",now_utc(),++m->clock);
        if(!stored){m->failed_id=id;m->failed_until=now_ms()+GAME_META_RETRY_MS;}}   /* no memory for the text: like a failure */
    else{m->failed_id=id;m->failed_until=now_ms()+GAME_META_RETRY_MS;}
    pthread_mutex_unlock(&m->lock);
    diag_emit(DIAG_GAME_META,rc&&rc!=STEAM_IO_NOT_FOUND?2:1,rc==STEAM_IO_NOT_FOUND?1:rc?-rc:0);
    if(text)memset(text,0,STEAM_STORE_DESCRIPTION_MAX);if(full)memset(full,0,GAME_META_FULL_MAX);memory_free(text);memory_free(full);
    if(!rc||rc==STEAM_IO_NOT_FOUND){cache_save(m);full_save(m);}
}
/* One automatic lookup of a local game (docs/LOCAL_GAMES.md section 11). 1 a request was sent, 0 nothing to do. */
static int run_auto(GameMeta *m){
    uint64_t now=now_ms();LocalLookup job;uint32_t after=0;int found=0;
    for(unsigned guard=0;guard<LOCAL_GAMES_MAX&&(found=local_library_lookup_next(m->cfg.local,after,now_utc(),&job));++guard){
        pthread_mutex_lock(&m->lock);int skip=backed_off(m,job.id,now);pthread_mutex_unlock(&m->lock);if(!skip)break;after=job.id;found=0;}
    if(!found){pthread_mutex_lock(&m->lock);m->next_auto_ms=now+AUTO_IDLE_MS;pthread_mutex_unlock(&m->lock);return 0;}
    pthread_mutex_lock(&m->lock);m->last_request_ms=now;++m->stats.requests;++m->stats.lookups;pthread_mutex_unlock(&m->lock);
    uint32_t appid=0;char name[STEAM_STORE_NAME_MAX]="";int rc;unsigned n=0;
    if(job.kind==LOCAL_LOOKUP_NAME){rc=steam_store_app_name(job.appid,name,sizeof(name),&m->cancel);if(!rc)appid=job.appid;}
    else{char term[STEAM_STORE_TERM_MAX+1];steam_store_term_from_folder(job.folder,term,sizeof(term));
        SteamStoreResult *r=memory_alloc(STEAM_STORE_RESULTS_MAX*sizeof(*r));rc=!r?STEAM_IO_LIMIT:!term[0]?STEAM_IO_NOT_FOUND:steam_store_search(term,r,STEAM_STORE_RESULTS_MAX,&n,&m->cancel);
        /* Only a unique exact name: anything else is no match (never a guess). */
        if(!rc){int k=steam_store_match(term,r,n);if(k>=0){appid=r[k].appid;memcpy(name,r[k].name,sizeof(name));}}
        memory_free(r);}
    if(!rc||rc==STEAM_IO_NOT_FOUND){
        if(!local_library_lookup_done(m->cfg.local,&job,appid,name,now_utc())&&appid){
            pthread_mutex_lock(&m->lock);++m->stats.matched;cache_drop_locked(m,job.id);pthread_mutex_unlock(&m->lock);covers_changed(m,job.id);}
        diag_emit(DIAG_GAME_META,appid?5:6,appid?job.kind:(int)n);}
    else{   /* transient (no network?): this game after 10 min, every other one not before a minute */
        pthread_mutex_lock(&m->lock);unsigned k=m->backoff_next++%BACKOFF_SLOTS;m->backoff[k].id=job.id;m->backoff[k].until=now+AUTO_BACKOFF_MS;
        m->next_auto_ms=now+GAME_META_RETRY_MS;pthread_mutex_unlock(&m->lock);
        diag_emit(DIAG_GAME_META,7,-rc);}
    return 1;
}
/* lock held: the next action, or ACT_NONE with *wait_ms. */
static int next_locked(GameMeta *m,uint64_t now,uint32_t *id,unsigned *wait_ms){
    *wait_ms=1000;if(m->job_state==GAME_META_JOB_RUNNING&&m->job_kind)return ACT_JOB;
    uint64_t ready=m->last_request_ms+m->gap_ms;int network=0;
    if(m->search_pending)network=ACT_SEARCH;
    else if(m->want&&has_descriptions(m->want)&&!(m->failed_id==m->want&&now<m->failed_until)){
        /* Lock order: this lock, then local_library's (source_of); local_library never calls back here. */
        uint32_t source=desc_key(m->want,desc_lang());const DescEntry *d=valid_locked(m,m->want,source);const FullEntry *f=full_valid_locked(m,m->want,source);
        if(!d||expired(d)||!f||full_expired(f)){network=ACT_DESC;*id=m->want;}}
    if(!network&&m->cfg.automatic&&m->cfg.local&&now>=m->next_auto_ms)network=ACT_AUTO;
    if(!network){if(m->cfg.automatic&&m->cfg.local&&m->next_auto_ms>now&&m->next_auto_ms-now<*wait_ms)*wait_ms=(unsigned)(m->next_auto_ms-now);return ACT_NONE;}
    if(m->last_request_ms&&now<ready){*wait_ms=(unsigned)(ready-now);return ACT_NONE;}   /* one request every gap_ms */
    return network;
}
static void *worker(void *arg){
    GameMeta *m=arg;cache_load(m);full_load(m);
    for(;;){
        pthread_mutex_lock(&m->lock);if(m->stop){pthread_mutex_unlock(&m->lock);break;}
        uint32_t id=0;unsigned wait=1000;int act=next_locked(m,now_ms(),&id,&wait);
        if(act==ACT_NONE&&!m->stop){struct timeval tv;gettimeofday(&tv,NULL);uint64_t ns=(uint64_t)tv.tv_usec*1000u+(uint64_t)(wait%1000u)*1000000u;
            struct timespec until={tv.tv_sec+(time_t)(wait/1000u)+(time_t)(ns/1000000000u),(long)(ns%1000000000u)};pthread_cond_timedwait(&m->cond,&m->lock,&until);}
        pthread_mutex_unlock(&m->lock);
        if(act==ACT_JOB)run_job(m);else if(act==ACT_SEARCH)run_search(m);else if(act==ACT_DESC)run_description(m,id);else if(act==ACT_AUTO)(void)run_auto(m);
    }
    cache_save(m);full_save(m);return NULL;
}
GameMeta *game_meta_create(const GameMetaConfig *config){
    if(!config){errno=EINVAL;return NULL;}GameMeta *m=memory_calloc(1,sizeof(*m));if(!m){errno=ENOMEM;return NULL;}
    m->cfg=*config;m->gap_ms=config->gap_ms?config->gap_ms:GAME_META_GAP_MS;
    if(config->cache_dir&&strlen(config->cache_dir)<sizeof(m->dir))memcpy(m->dir,config->cache_dir,strlen(config->cache_dir)+1);
    m->cfg.cache_dir=NULL;atomic_init(&m->cancel,0);
    m->full_cap=memory_share(GAME_META_FULL_BYTES_BASE,1,256,GAME_META_FULL_BYTES_CAP);m->stats.full_limit=(uint32_t)m->full_cap;
    m->cache=memory_calloc(GAME_META_CACHE_MAX,sizeof(*m->cache));if(!m->cache){memory_free(m);errno=ENOMEM;return NULL;}
    if(pthread_mutex_init(&m->lock,NULL)){memory_free(m->cache);memory_free(m);errno=EAGAIN;return NULL;}
    if(pthread_cond_init(&m->cond,NULL)){pthread_mutex_destroy(&m->lock);memory_free(m->cache);memory_free(m);errno=EAGAIN;return NULL;}
    pthread_attr_t a;int rc=pthread_attr_init(&a);
    if(!rc){rc=pthread_attr_setstacksize(&a,512*1024);if(!rc)rc=pthread_create(&m->thread,&a,worker,m);pthread_attr_destroy(&a);}
    if(rc){pthread_cond_destroy(&m->cond);pthread_mutex_destroy(&m->lock);memory_free(m->cache);memory_free(m);errno=rc;return NULL;}
    m->started=1;return m;
}
void game_meta_destroy(GameMeta *m){
    if(!m)return;atomic_store(&m->cancel,1);pthread_mutex_lock(&m->lock);m->stop=1;pthread_cond_broadcast(&m->cond);pthread_mutex_unlock(&m->lock);
    if(m->started)pthread_join(m->thread,NULL);
    memset(m->cache,0,GAME_META_CACHE_MAX*sizeof(*m->cache));memory_free(m->cache);
    while(m->full_count)full_remove_locked(m,&m->full[m->full_count-1]);pthread_cond_destroy(&m->cond);pthread_mutex_destroy(&m->lock);
    memset(m,0,sizeof(*m));memory_free(m);
}
