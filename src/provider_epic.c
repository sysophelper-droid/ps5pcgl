/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(providers): Epic Games behind ProviderOps | Epic Games za interfejsem ProviderOps */
/* Epic Games behind ProviderOps (docs/EPIC_ACCOUNT.md). Synchronous calls on the Epic account worker (epic_account.c);
 * the artwork operations are instance-free and run on the images worker of network_client.c. Nothing is logged. */
#include "provider_epic.h"
#include "i18n.h"
#include "epic_auth.h"
#include "epic_library.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "cover_image.h"
#include "library_merge.h"
#include "epic_games.h"
#include "private_store.h"
#include <mbedtls/sha256.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef EPIC_AUTH_TEST
#define SECOND_MS ((uint64_t)epic_test_second_ms)
#else
#define SECOND_MS 1000u
#endif
#define REFRESH_MARGIN_S 300        /* refresh the access token when it expires within 5 min */
#define EPIC_USER_AGENT "User-Agent: UELauncher/11.0.1-14907503+++Portal+Release-Live Windows/10.0.19041.1.256.64bit\r\n"
/* Catalog texts (titles, descriptions) in the app language at the sync (2026-11-02): Polish pl-PL, any other en-US. */
#define LOCALE (i18n_builtin_language()==I18N_LANG_PL?"pl-PL":"en-US")
#define COUNTRY "PL"
_Static_assert(EPIC_LIBRARY_ITEMS_MAX==LIBRARY_EPIC_MAX,"Epic library limit is the merge limit");
_Static_assert(EPIC_PROVIDER==PROVIDER_EPIC,"Epic provider number");
_Static_assert(EPIC_GAMES_MAX==EPIC_LIBRARY_ITEMS_MAX&&EPIC_FACT_NAME==EPIC_NAME_MAX&&EPIC_FACT_BUILD==EPIC_BUILD_MAX&&EPIC_FACT_TEXT==EPIC_EXTRA_MAX&&
               EPIC_SESSION_TOKEN_MAX==EPIC_TOKEN_MAX,"Epic facts sizes");
_Static_assert(EPIC_DEVICE_CODE_MAX<PROVIDER_QR_MAX&&EPIC_URL_MAX<PROVIDER_QR_MAX&&EPIC_USER_CODE_MAX<PROVIDER_USER_CODE_MAX&&EPIC_ACCOUNT_ID_LEN<PROVIDER_OWNER_MAX,"Epic status fits");
typedef struct {
    atomic_int *cancelled;char dir[1024];int has_dir;
    int state,result,storage;unsigned poll_ms;uint64_t expires_at,next_poll;unsigned transient;
    EpicToken token,sw;EpicDeviceAuth dev;char qr[PROVIDER_QR_MAX];
    EpicProviderTrace trace;EpicLibraryStats stats;
} EpicProvider;
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static EpicProvider *epic(Provider *p){return (EpicProvider *)p;}
static const EpicProvider *cepic(const Provider *p){return (const EpicProvider *)p;}
static int64_t now_s(void){return (int64_t)time(NULL);}
static void call_init(EpicProvider *e,EpicAuthCall *c){memset(c,0,sizeof(*c));c->cancelled=e->cancelled;}
static void trace(EpicProvider *e,const EpicAuthCall *c,int rc){e->trace.stage=c->stage;e->trace.rc=rc;e->trace.http=c->http_status;}
/* ProviderOps codes: transport codes pass through, Epic protocol answers are STEAM_IO_PROTOCOL. */
static int io(int rc){return rc>=0?0:rc>=STEAM_IO_NOT_FOUND?rc:STEAM_IO_PROTOCOL;}
static void login_wipe(EpicProvider *e){epic_device_wipe(&e->dev);epic_token_wipe(&e->sw);wipe(e->qr,sizeof(e->qr));e->expires_at=0;e->poll_ms=0;e->next_poll=0;e->transient=0;}
static Provider *create(atomic_int *cancelled,const char *store_dir){
    if(store_dir&&(store_dir[0]!='/'||strlen(store_dir)>=sizeof(((EpicProvider *)0)->dir))){errno=EINVAL;return NULL;}
    EpicProvider *e=memory_calloc(1,sizeof(*e));if(!e)return NULL;
    e->cancelled=cancelled;if(store_dir){strcpy(e->dir,store_dir);e->has_dir=1;}
    e->state=PROVIDER_AUTH_SIGNED_OUT;e->storage=e->has_dir?PROVIDER_STORE_EMPTY:PROVIDER_STORE_RAM;return (Provider *)e;
}
static void destroy(Provider *p){if(!p)return;wipe(p,sizeof(EpicProvider));memory_free(p);}
static int store_save(EpicProvider *e){
    if(!e->has_dir){e->storage=PROVIDER_STORE_RAM;return 0;}
    if(epic_auth_store_save(e->dir,&e->token)){e->storage=PROVIDER_STORE_ERROR;return -1;}
    e->storage=PROVIDER_STORE_SAVED;return 0;
}
/* A launcher token arrived (QR or code): session saved, signed in. */
static void signed_in(EpicProvider *e){login_wipe(e);e->state=PROVIDER_AUTH_SIGNED_IN;e->result=0;(void)store_save(e);}
/* The refresh token is gone or rejected: credentials removed, a new login is needed. */
static void invalid(EpicProvider *e){
    epic_token_wipe(&e->token);login_wipe(e);e->state=PROVIDER_AUTH_INVALID;
    if(e->has_dir)e->storage=epic_auth_store_clear_credentials(e->dir)?PROVIDER_STORE_ERROR:PROVIDER_STORE_EMPTY;
}
static int login_begin(Provider *p){
    EpicProvider *e=epic(p);EpicAuthCall c;call_init(e,&c);login_wipe(e);
    int rc=epic_auth_device_start(&c,&e->dev);trace(e,&c,rc);e->result=rc;
    if(rc||epic_auth_qr_url(&e->dev,e->qr,sizeof(e->qr))<0){login_wipe(e);e->state=rc==STEAM_IO_CANCELLED?PROVIDER_AUTH_CANCELLED:PROVIDER_AUTH_FAILED;return rc?io(rc):STEAM_IO_PROTOCOL;}
    uint64_t now=np_milliseconds();e->state=PROVIDER_AUTH_WAITING;e->poll_ms=(unsigned)((e->dev.interval?e->dev.interval:1u)*SECOND_MS);
    e->next_poll=now+e->poll_ms;e->expires_at=(uint64_t)now_s()+(e->dev.deadline_ms>now?(e->dev.deadline_ms-now+SECOND_MS-1)/SECOND_MS:0);
    return 0;
}
/* Access token for the next request: refreshed when it expires within margin. 0, or the refresh failure. */
static int refresh(EpicProvider *e,int64_t margin){
    if(!epic_token_access_stale(&e->token,now_s(),margin))return 0;
    if(!epic_token_refresh_usable(&e->token,now_s(),60)){invalid(e);return STEAM_IO_PROTOCOL;}
    EpicAuthCall c;call_init(e,&c);int rc=epic_auth_refresh(&c,&e->token);trace(e,&c,rc);e->result=rc;
    if(!rc){e->state=PROVIDER_AUTH_SIGNED_IN;(void)store_save(e);return 0;}
    if(rc==EPIC_AUTH_E_REJECTED){invalid(e);return STEAM_IO_PROTOCOL;}
    if(rc!=STEAM_IO_CANCELLED)e->state=PROVIDER_AUTH_RECONNECTING;   /* network, 5xx, throttled: the session stays */
    return io(rc);
}
static int transient(int rc){return rc==STEAM_IO_ERROR||rc==STEAM_IO_TIMEOUT||rc==STEAM_IO_DNS||rc==EPIC_AUTH_E_SERVER||rc==EPIC_AUTH_E_THROTTLED;}
static int login_poll(Provider *p){
    EpicProvider *e=epic(p);uint64_t now=np_milliseconds();
    if(e->state==PROVIDER_AUTH_SIGNED_IN)return refresh(e,REFRESH_MARGIN_S);
    if(e->state!=PROVIDER_AUTH_WAITING||now<e->next_poll)return 0;
    if(now>=e->dev.deadline_ms){login_wipe(e);e->state=PROVIDER_AUTH_EXPIRED;return 0;}
    EpicAuthCall c;call_init(e,&c);int rc=epic_auth_device_poll(&c,&e->dev,&e->sw);trace(e,&c,rc);e->result=rc;
    if(rc==EPIC_AUTH_PENDING||rc==EPIC_AUTH_SLOW_DOWN||(transient(rc)&&++e->transient<=3)){
        if(rc>0)e->transient=0;e->poll_ms=(unsigned)((e->dev.interval?e->dev.interval:1u)*SECOND_MS);e->next_poll=np_milliseconds()+e->poll_ms;return 0;}
    if(rc==EPIC_AUTH_E_EXPIRED){login_wipe(e);e->state=PROVIDER_AUTH_EXPIRED;return 0;}
    if(rc==EPIC_AUTH_E_DENIED){login_wipe(e);e->state=PROVIDER_AUTH_DENIED;return 0;}
    if(rc==STEAM_IO_CANCELLED)return rc;   /* still WAITING: the caller cancels or polls again */
    if(rc){login_wipe(e);e->state=PROVIDER_AUTH_FAILED;return io(rc);}
    /* Switch token of the player: exchange to the launcher client (the Switch session is killed and wiped). */
    e->state=PROVIDER_AUTH_CONNECTING;call_init(e,&c);epic_token_wipe(&e->token);
    rc=epic_auth_device_to_launcher(&c,&e->sw,&e->token);trace(e,&c,rc);e->result=rc;
    if(rc){epic_token_wipe(&e->token);login_wipe(e);e->state=rc==STEAM_IO_CANCELLED?PROVIDER_AUTH_CANCELLED:PROVIDER_AUTH_FAILED;return io(rc);}   /* the player's cancel is no failure */
    signed_in(e);return 0;
}
static void login_cancel(Provider *p){EpicProvider *e=epic(p);login_wipe(e);if(e->state==PROVIDER_AUTH_WAITING||e->state==PROVIDER_AUTH_CONNECTING)e->state=PROVIDER_AUTH_CANCELLED;}
static int restore(Provider *p){
    EpicProvider *e=epic(p);if(!e->has_dir)return 0;
    epic_token_wipe(&e->token);int rc=epic_auth_store_load(e->dir,&e->token);
    if(rc==2){e->storage=PROVIDER_STORE_PENDING;return 1;}
    if(rc==1){e->storage=PROVIDER_STORE_EMPTY;e->state=PROVIDER_AUTH_SIGNED_OUT;return 0;}
    if(rc){epic_token_wipe(&e->token);e->storage=PROVIDER_STORE_ERROR;e->state=PROVIDER_AUTH_SIGNED_OUT;return 0;}
    e->storage=PROVIDER_STORE_SAVED;e->state=PROVIDER_AUTH_RECONNECTING;return 0;   /* refresh token only: reconnect() refreshes */
}
static int reconnect(Provider *p){
    EpicProvider *e=epic(p);if(e->state!=PROVIDER_AUTH_RECONNECTING&&e->state!=PROVIDER_AUTH_SIGNED_IN)return STEAM_IO_PROTOCOL;
    if(e->state==PROVIDER_AUTH_RECONNECTING)e->token.expires_at=0;   /* force the refresh grant */
    return refresh(e,REFRESH_MARGIN_S);
}
static void interrupt(Provider *p){(void)p;}   /* one HTTPS request per call: no stream to drop */
static int logout(Provider *p){
    EpicProvider *e=epic(p);int rc=0;
    if(e->has_dir&&epic_auth_store_begin_logout(e->dir))rc=STEAM_IO_ERROR;
    if(e->token.access_token[0]){EpicAuthCall c;call_init(e,&c);int k=epic_auth_logout(&c,&e->token);trace(e,&c,k);}   /* best effort */
    epic_token_wipe(&e->token);login_wipe(e);provider_epic_artwork_clear();
    if(e->has_dir&&provider_epic_artwork_forget(e->dir))rc=STEAM_IO_ERROR;   /* the account's cover URLs */
    if(e->has_dir&&epic_auth_store_clear_credentials(e->dir))rc=STEAM_IO_ERROR;
    e->state=PROVIDER_AUTH_SIGNED_OUT;e->result=rc;e->storage=e->has_dir?(rc?PROVIDER_STORE_ERROR:PROVIDER_STORE_PENDING):PROVIDER_STORE_RAM;
    memset(&e->stats,0,sizeof(e->stats));return rc;
}
static int finish_logout(Provider *p){
    EpicProvider *e=epic(p);if(!e->has_dir)return 0;
    if(epic_auth_store_finish_logout(e->dir)){e->storage=PROVIDER_STORE_ERROR;return STEAM_IO_ERROR;}
    e->storage=PROVIDER_STORE_EMPTY;return 0;
}
static void status(const Provider *p,ProviderStatus *out){
    memset(out,0,sizeof(*out));const EpicProvider *e=cepic(p);
    if(!e){out->storage=PROVIDER_STORE_RAM;return;}
    out->state=e->state;out->result=e->result;out->storage=e->storage;out->poll_ms=e->poll_ms;out->expires_at=e->expires_at;
    if(e->state==PROVIDER_AUTH_WAITING){memcpy(out->qr,e->qr,sizeof(out->qr));snprintf(out->user_code,sizeof(out->user_code),"%s",e->dev.user_code);}
    if(e->state==PROVIDER_AUTH_SIGNED_IN||e->state==PROVIDER_AUTH_RECONNECTING)snprintf(out->owner,sizeof(out->owner),"%s",e->token.account_id);
}
int provider_epic_code_login(Provider *p,const char *typed){
    EpicProvider *e=epic(p);if(!e)return STEAM_IO_PROTOCOL;
    login_wipe(e);e->state=PROVIDER_AUTH_CONNECTING;EpicAuthCall c;call_init(e,&c);
    EpicToken *t=memory_calloc(1,sizeof(*t));if(!t){e->state=PROVIDER_AUTH_FAILED;e->result=STEAM_IO_LIMIT;return STEAM_IO_LIMIT;}   /* ~16 KiB: never on the worker stack */
    int rc=epic_auth_code_login(&c,typed,t);trace(e,&c,rc);e->result=rc;
    if(rc){epic_token_wipe(t);memory_free(t);e->state=rc==EPIC_AUTH_E_INPUT||rc==EPIC_AUTH_E_REJECTED?PROVIDER_AUTH_DENIED:rc==STEAM_IO_CANCELLED?PROVIDER_AUTH_CANCELLED:PROVIDER_AUTH_FAILED;
        if(e->token.refresh_token[0])e->state=PROVIDER_AUTH_SIGNED_IN;   /* a refused code never drops a live session */
        return rc;}
    epic_token_wipe(&e->token);e->token=*t;epic_token_wipe(t);memory_free(t);signed_in(e);return 0;
}
void provider_epic_trace(const Provider *p,EpicProviderTrace *out){if(!out)return;memset(out,0,sizeof(*out));if(p)*out=cepic(p)->trace;}
void provider_epic_display_name(const Provider *p,char *out,size_t capacity){
    if(!out||!capacity)return;out[0]=0;const EpicProvider *e=cepic(p);
    if(e&&(e->state==PROVIDER_AUTH_SIGNED_IN||e->state==PROVIDER_AUTH_RECONNECTING))snprintf(out,capacity,"%s",e->token.display_name);
}
const char *provider_epic_locale(void){return LOCALE;}
int provider_epic_session(const Provider *p,EpicSession *out){
    if(!out)return -1;epic_session_wipe(out);const EpicProvider *e=cepic(p);
    if(!e||e->state!=PROVIDER_AUTH_SIGNED_IN||!e->token.access_token[0]||!e->token.account_id[0])return -1;
    snprintf(out->access_token,sizeof(out->access_token),"%s",e->token.access_token);snprintf(out->account_id,sizeof(out->account_id),"%s",e->token.account_id);
    snprintf(out->display_name,sizeof(out->display_name),"%s",e->token.display_name);out->expires_at=e->token.expires_at;return 0;
}
void provider_epic_library_stats(const Provider *p,EpicLibraryStats *out){if(!out)return;memset(out,0,sizeof(*out));if(p)*out=cepic(p)->stats;}

/* ---------------- artwork table (process-wide, bound to one account) ---------------- */
typedef struct {uint32_t id;char cover[EPIC_IMAGE_URL_MAX],hero[EPIC_IMAGE_URL_MAX];} EpicArt;
static pthread_mutex_t art_lock=PTHREAD_MUTEX_INITIALIZER;
static EpicArt *art;static uint32_t art_count;static char art_owner[EPIC_ACCOUNT_ID_LEN+1];
static int owner_valid(const char *s){if(!s)return 0;size_t n=0;for(;s[n];++n)if(n>=EPIC_ACCOUNT_ID_LEN||!((s[n]>='0'&&s[n]<='9')||(s[n]>='a'&&s[n]<='f')))return 0;return n==EPIC_ACCOUNT_ID_LEN;}
static void art_replace_locked(EpicArt *next,uint32_t count,const char *owner){
    if(art){wipe(art,(size_t)art_count*sizeof(*art));memory_free(art);}
    art=next;art_count=next?count:0;wipe(art_owner,sizeof(art_owner));if(next&&owner)snprintf(art_owner,sizeof(art_owner),"%s",owner);
}
void provider_epic_artwork_clear(void){pthread_mutex_lock(&art_lock);art_replace_locked(NULL,0,NULL);pthread_mutex_unlock(&art_lock);}
static const EpicArt *art_search(const EpicArt *t,uint32_t count,uint32_t id){
    uint32_t low=0,high=t?count:0;
    while(low<high){uint32_t mid=low+(high-low)/2;if(t[mid].id==id)return t+mid;if(t[mid].id<id)low=mid+1;else high=mid;}
    return NULL;
}
static const EpicArt *art_find_locked(uint32_t id){return art_search(art,art_count,id);}
/* ---- epic-art.bin (item 3): the keyImages URLs of the last sync, so a restored session (no sync at start, the player's
 * decision 2026-10-26) still fetches the covers the disk cache does not hold. Private file bound to the account
 * (SHA-256 of "epic-art:" + account id); "PS5EART1", version, count, owner hash, entries {id, cover length, hero length,
 * cover, hero} ascending by id, CRC-32 of everything before it. URLs are checked again on load (pinned hosts). */
#define ART_FILE "epic-art.bin"
#define ART_LOCK "epic-art.lock"
#define ART_HEADER 48u
#define ART_FILE_MAX (ART_HEADER+4u+(size_t)LIBRARY_EPIC_MAX*(8u+2u*(EPIC_IMAGE_URL_MAX-1u)))
static uint32_t art_crc(const unsigned char *p,size_t n){uint32_t c=~0u;while(n--){c^=*p++;for(int k=0;k<8;++k)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));}return ~c;}
static void art_put(unsigned char *p,uint32_t v,unsigned n){for(unsigned i=0;i<n;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint32_t art_get(const unsigned char *p,unsigned n){uint32_t v=0;for(unsigned i=0;i<n;++i)v|=(uint32_t)p[i]<<(8*i);return v;}
static int art_owner_hash(const char *owner,unsigned char hash[32]){
    char text[48];int n=snprintf(text,sizeof(text),"epic-art:%s",owner);if(n<0||(size_t)n>=sizeof(text))return -1;
    int rc=mbedtls_sha256((const unsigned char *)text,(size_t)n,hash,0);wipe(text,sizeof(text));return rc;
}
static int art_url_ok(const char *url){return !url[0]||epic_image_url_valid(url);}
/* Best effort: a file that cannot be written only means covers wait for the next sync again. */
static void art_save(const char *dir,const char *owner,const EpicArt *t,uint32_t count){
    unsigned char hash[32];if(!dir||!owner_valid(owner)||count>LIBRARY_EPIC_MAX||art_owner_hash(owner,hash))return;
    size_t size=ART_HEADER+4u;for(uint32_t i=0;i<count;++i)size+=8u+strnlen(t[i].cover,EPIC_IMAGE_URL_MAX-1u)+strnlen(t[i].hero,EPIC_IMAGE_URL_MAX-1u);
    unsigned char *b=memory_calloc(1,size);if(!b)return;
    memcpy(b,"PS5EART1",8);art_put(b+8,1,4);art_put(b+12,count,4);memcpy(b+16,hash,32);size_t at=ART_HEADER;
    for(uint32_t i=0;i<count;++i){size_t c=strnlen(t[i].cover,EPIC_IMAGE_URL_MAX-1u),h=strnlen(t[i].hero,EPIC_IMAGE_URL_MAX-1u);
        art_put(b+at,t[i].id,4);art_put(b+at+4,(uint32_t)c,2);art_put(b+at+6,(uint32_t)h,2);at+=8;memcpy(b+at,t[i].cover,c);at+=c;memcpy(b+at,t[i].hero,h);at+=h;}
    art_put(b+at,art_crc(b,at),4);
    PrivateStore st;if(!private_store_open(&st,dir,ART_LOCK)){(void)private_store_write(&st,ART_FILE,b,size);private_store_close(&st);}
    wipe(b,size);memory_free(b);
}
/* URLs of the file into the ids of next[] (ascending). A damaged file or another account's adds nothing. */
static void art_load(const char *dir,const char *owner,EpicArt *next,uint32_t count){
    unsigned char hash[32];if(!dir||!count||art_owner_hash(owner,hash))return;
    unsigned char *b=memory_alloc(ART_FILE_MAX);if(!b)return;size_t size=0;
    PrivateStore st;int rc=private_store_open(&st,dir,ART_LOCK);if(!rc){rc=private_store_read(&st,ART_FILE,b,ART_FILE_MAX,&size);private_store_close(&st);}
    if(rc||size<ART_HEADER+4u||memcmp(b,"PS5EART1",8)||art_get(b+8,4)!=1||art_get(b+12,4)>LIBRARY_EPIC_MAX||memcmp(b+16,hash,32)||
       art_get(b+size-4,4)!=art_crc(b,size-4)){wipe(b,size);memory_free(b);return;}
    uint32_t n=art_get(b+12,4),previous=0;size_t at=ART_HEADER,end=size-4;EpicArt one;
    for(uint32_t i=0;i<n;++i){
        if(end-at<8)break;uint32_t id=art_get(b+at,4);size_t c=art_get(b+at+4,2),h=art_get(b+at+6,2);at+=8;
        if(GAME_ID_PROVIDER(id)!=PROVIDER_EPIC||(i&&id<=previous)||c>=EPIC_IMAGE_URL_MAX||h>=EPIC_IMAGE_URL_MAX||end-at<c+h)break;
        previous=id;memset(&one,0,sizeof(one));memcpy(one.cover,b+at,c);at+=c;memcpy(one.hero,b+at,h);at+=h;
        EpicArt *a=(EpicArt *)art_search(next,count,id);
        if(a&&art_url_ok(one.cover)&&art_url_ok(one.hero)){memcpy(a->cover,one.cover,sizeof(a->cover));memcpy(a->hero,one.hero,sizeof(a->hero));}
    }
    wipe(&one,sizeof(one));wipe(b,size);memory_free(b);
}
static void desc_dir_set(const char *dir);
int provider_epic_artwork_seed(const char *dir,const char *owner,const ContractApp *apps,uint32_t count){
    if(!owner_valid(owner)||(!apps&&count)||count>LIBRARY_EPIC_MAX){errno=EINVAL;return -1;}
    EpicArt *next=memory_calloc(count?count:1,sizeof(*next));if(!next){errno=ENOMEM;return -1;}
    uint32_t n=0;for(uint32_t i=0;i<count;++i)if(GAME_ID_PROVIDER(apps[i].appid)==PROVIDER_EPIC&&(!n||apps[i].appid>next[n-1].id))next[n++].id=apps[i].appid;
    art_load(dir,owner,next,n);if(dir)desc_dir_set(dir);
    pthread_mutex_lock(&art_lock);art_replace_locked(next,n,owner);pthread_mutex_unlock(&art_lock);return 0;
}
int provider_epic_artwork_forget(const char *dir){
    if(!dir){errno=EINVAL;return -1;}PrivateStore st;if(private_store_open(&st,dir,ART_LOCK))return -1;
    int rc=private_store_remove(&st,ART_FILE),e=errno;private_store_close(&st);errno=e;return rc?-1:0;
}
/* 1 and the URL of kind (0 cover, 1 hero) copied ("" = known game without that image), 0 unknown game. */
static int art_url(const char *owner,uint32_t id,int hero,char url[EPIC_IMAGE_URL_MAX]){
    url[0]=0;pthread_mutex_lock(&art_lock);const EpicArt *a=GAME_ID_PROVIDER(id)==PROVIDER_EPIC&&(!owner||(art_owner[0]&&!strcmp(owner,art_owner)))?art_find_locked(id):NULL;
    if(a)memcpy(url,hero?a->hero:a->cover,EPIC_IMAGE_URL_MAX);pthread_mutex_unlock(&art_lock);return a!=NULL;
}
static void artwork_owner(char *out,size_t capacity){
    if(!out||!capacity)return;pthread_mutex_lock(&art_lock);snprintf(out,capacity,"%s",art_owner);pthread_mutex_unlock(&art_lock);
}
/* ---- descriptions (docs/GAME_DESCRIPTIONS.md): the catalog cache of the last sync, no network ---- */
static char desc_dir[1024];   /* art_lock: private root of the account's files (epic-games.bin, epic-catalog.bin) */
static void desc_dir_set(const char *dir){pthread_mutex_lock(&art_lock);snprintf(desc_dir,sizeof(desc_dir),"%s",dir?dir:"");pthread_mutex_unlock(&art_lock);}
static int description(uint32_t id,atomic_int *cancelled,char *out,size_t capacity,char *full,size_t full_capacity){
    (void)cancelled;if(out&&capacity)out[0]=0;if(full&&full_capacity)full[0]=0;if(GAME_ID_PROVIDER(id)!=PROVIDER_EPIC)return STEAM_IO_PROTOCOL;
    char dir[sizeof(desc_dir)];pthread_mutex_lock(&art_lock);memcpy(dir,desc_dir,sizeof(dir));pthread_mutex_unlock(&art_lock);
    if(!dir[0])return STEAM_IO_ERROR;   /* no library seen in this run yet: asked again later */
    EpicGameFacts *f=memory_alloc(sizeof(*f));if(!f)return STEAM_IO_LIMIT;
    int rc=epic_games_find(dir,id,f,NULL,0,NULL);
    if(!rc){int c=epic_catalog_cache_description(dir,f->namespace_id,f->catalog_item_id,LOCALE,out,capacity,full,full_capacity);
        /* 1: the cache comes with the next sync; 3: the cache is in another language — never its text under this language's
         * key (game_meta); the account worker syncs the catalog in this one (epic_account.c "catalog language"). */
        rc=c==0?(out[0]||full[0]?0:STEAM_IO_NOT_FOUND):c==2?STEAM_IO_NOT_FOUND:STEAM_IO_ERROR;}
    else rc=rc==1?STEAM_IO_NOT_FOUND:STEAM_IO_ERROR;
    wipe(f,sizeof(*f));memory_free(f);return rc;
}
static int artwork_known(const char *owner,uint32_t id){char url[EPIC_IMAGE_URL_MAX];int known=owner&&owner[0]&&art_url(owner,id,0,url);wipe(url,sizeof(url));return known;}
static uint32_t be32(const unsigned char *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
/* JPEG or a PNG that reaches IDAT without an animation chunk (same rule as SteamGridDB images). */
static int still_image(const unsigned char *p,size_t n){
    static const unsigned char png[8]={0x89,'P','N','G',13,10,26,10};
    if(n>=3&&p[0]==0xFF&&p[1]==0xD8&&p[2]==0xFF)return 1;if(n<8||memcmp(p,png,8))return 0;
    for(size_t at=8;;){if(n-at<8)return 0;size_t len=be32(p+at);const unsigned char *type=p+at+4;if(!memcmp(type,"acTL",4))return 0;if(!memcmp(type,"IDAT",4))return 1;if(len>n-at-8||n-at-8-len<4)return 0;at+=8+len+4;}
}
/* keyImages URL (pinned hosts, epic_image_url_valid) + the CDN's resize query, fetched without credentials.
 * 404/410 = STEAM_IO_NOT_FOUND (next candidate). */
static int fetch(const char *url,const char *query,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size){
    *body=NULL;*size=0;if(!url[0])return STEAM_IO_NOT_FOUND;if(!epic_image_url_valid(url)||!limit)return STEAM_IO_PROTOCOL;
    const char *host=url+8,*slash=strchr(host,'/');char name[64],path[EPIC_IMAGE_URL_MAX+96];size_t hn=(size_t)(slash-host);
    if(!slash||hn>=sizeof(name))return STEAM_IO_PROTOCOL;memcpy(name,host,hn);name[hn]=0;
    int n=snprintf(path,sizeof(path),"%s%s%s",slash,strchr(slash,'?')?"&":"?",query);if(n<0||(size_t)n>=sizeof(path))return STEAM_IO_PROTOCOL;
    atomic_int local;atomic_init(&local,0);unsigned char *data=NULL;size_t used=0;int status=0;
    int rc=steam_http_get_persistent(name,path,"image/jpeg, image/png",NULL,limit,cancel?cancel:&local,&data,&used,&status);
    if(!rc){if(status==404||status==410)rc=STEAM_IO_NOT_FOUND;else if(status!=200)rc=status==429||status>=500?STEAM_IO_ERROR:STEAM_IO_PROTOCOL;
        else if(!still_image(data,used))rc=STEAM_IO_PROTOCOL;else{*body=data;*size=used;data=NULL;}}
    memory_free(data);return rc;
}
/* Resize queries of the Epic store CDN (store.epicgames.com uses the same form): the thumbnail at 2x, the 420x630
 * master from a 675x900 image, the hero background 960 wide. A CDN that ignores them sends the original. */
#define QUERY_THUMB "h=480&quality=medium&resize=1&w=360"
#define QUERY_COVER "h=900&quality=high&resize=1&w=675"
#define QUERY_HERO "h=540&quality=high&resize=1&w=960"
static int cover(const char *owner,uint32_t id,atomic_int *cancelled,unsigned char **body,size_t *size){
    *body=NULL;*size=0;char url[EPIC_IMAGE_URL_MAX];if(!owner||!owner[0]||!art_url(owner,id,0,url))return STEAM_IO_PROTOCOL;
    int rc=fetch(url,QUERY_THUMB,COVER_CHOICE_MAX_BYTES,cancelled,body,size);wipe(url,sizeof(url));return rc;
}
static unsigned artwork_refs(const char *owner,uint32_t id,int kind,char refs[][PROVIDER_REF_MAX],unsigned capacity){
    char url[EPIC_IMAGE_URL_MAX];int hero=kind==COVER_KIND_HERO;
    if(!refs||!capacity||!owner||!owner[0]||!art_url(owner,id,hero,url))return 0;
    int have=url[0]!=0;wipe(url,sizeof(url));if(!have)return 0;
    strcpy(refs[0],hero?"hero":"cover");return 1;
}
static int asset(uint32_t id,const char *ref,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size){
    *body=NULL;*size=0;if(!ref)return STEAM_IO_PROTOCOL;int hero=!strcmp(ref,"hero");
    if(!hero&&strcmp(ref,"cover"))return STEAM_IO_NOT_FOUND;   /* Steam asset names of an earlier choice */
    char url[EPIC_IMAGE_URL_MAX];if(!art_url(NULL,id,hero,url))return STEAM_IO_PROTOCOL;
    int rc=fetch(url,hero?QUERY_HERO:QUERY_COVER,limit,cancelled,body,size);wipe(url,sizeof(url));return rc;
}

/* ---------------- library ---------------- */
static int library_http(const char *host,const char *path,const char *extra,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status){
    char headers[sizeof(EPIC_USER_AGENT)+EPIC_LIBRARY_TOKEN_MAX+64];
    int n=snprintf(headers,sizeof(headers),"%s%s",EPIC_USER_AGENT,extra?extra:"");
    int rc=n<0||(size_t)n>=sizeof(headers)?STEAM_IO_LIMIT:steam_http_get_persistent(host,path,"application/json",headers,limit,cancel,body,size,status);
    wipe(headers,sizeof(headers));return rc;
}
static int app_cmp(const void *a,const void *b){uint32_t x=((const ContractApp *)a)->appid,y=((const ContractApp *)b)->appid;return x<y?-1:x>y;}
/* Title into the contract name: control characters become spaces (the parser keeps UTF-8 whole). */
static void name_copy(char *out,size_t cap,const char *title){size_t n=0;for(;title[n]&&n+1<cap;++n)out[n]=(unsigned char)title[n]<0x20||title[n]==0x7f?' ':title[n];out[n]=0;}
static int library(Provider *p,MetadataSnapshot *out){
    EpicProvider *e=epic(p);
    if(e->state!=PROVIDER_AUTH_SIGNED_IN&&e->state!=PROVIDER_AUTH_RECONNECTING)return STEAM_IO_PROTOCOL;
    int rc=refresh(e,REFRESH_MARGIN_S);if(rc)return rc;
    if(strlen(e->token.access_token)>EPIC_LIBRARY_TOKEN_MAX){e->trace=(EpicProviderTrace){EPIC_TRACE_TOKEN,EPIC_E_ARGUMENT,0};return STEAM_IO_LIMIT;}
    EpicLibrary lib;memset(&lib,0,sizeof(lib));if(epic_library_init(&lib,EPIC_LIBRARY_ITEMS_MAX))return STEAM_IO_LIMIT;
    epic_library_set_http(library_http);
    EpicLibraryRequest req={.token=e->token.access_token,.country=COUNTRY,.locale=LOCALE,.account_id=e->token.account_id,.cancel=e->cancelled,
                            .catalog_dir=e->has_dir?e->dir:NULL};
    rc=epic_library_refresh(&req,&lib);
    if(rc==EPIC_E_AUTH){   /* the access token was revoked early: one refresh, one more attempt */
        e->token.expires_at=0;int r=refresh(e,REFRESH_MARGIN_S);
        if(!r){req.token=e->token.access_token;rc=epic_library_refresh(&req,&lib);}else rc=r;
    }
    e->trace=(EpicProviderTrace){EPIC_TRACE_LIBRARY,rc,0};
    if(rc<0){epic_library_free(&lib);return rc==EPIC_E_AUTH||rc==EPIC_E_RESPONSE||rc==EPIC_E_PAGING||rc==EPIC_E_ARGUMENT?STEAM_IO_PROTOCOL:
                                       rc==EPIC_E_THROTTLED||rc==EPIC_E_SERVER?STEAM_IO_ERROR:rc;}
    /* Game numbers are durable (appName registry): a registry that cannot be read or saved fails the sync instead of
     * numbering games differently from the files (profiles, installs, covers) of earlier sessions. */
    EpicRegistry *reg=NULL;int fresh=-1,error=0;
    if(!e->has_dir)error=EINVAL;
    else if(epic_registry_load(e->dir,&reg))error=errno?errno:EIO;
    else{fresh=epic_library_assign_ids(&lib,reg);if(epic_registry_save(reg,e->dir))error=errno?errno:EIO;}
    epic_registry_free(reg);
    if(error){e->trace=(EpicProviderTrace){EPIC_TRACE_REGISTRY,error,0};epic_library_free(&lib);return STEAM_IO_ERROR;}
    if(fresh<0)e->trace=(EpicProviderTrace){EPIC_TRACE_REGISTRY,ENOSPC,0};   /* registry full: unnumbered games are dropped (counted) */
    ContractApp *apps=memory_calloc(lib.count?lib.count:1,sizeof(*apps));EpicArt *table=memory_calloc(lib.count?lib.count:1,sizeof(*table));
    if(!apps||!table){memory_free(apps);memory_free(table);epic_library_free(&lib);return STEAM_IO_LIMIT;}
    EpicLibraryStats st={0};st.dropped=lib.truncated;uint32_t n=0;
    /* Facts for installs, launches and Cloud (epic-games.bin): every numbered game with a Windows build or a DLC. */
    EpicGameFacts *facts=memory_calloc(lib.count?lib.count:1,sizeof(*facts));unsigned nf=0;
    for(unsigned i=0;facts&&i<lib.count;++i){
        const EpicGame *g=lib.games+i;if(!g->id||!(g->flags&(EPIC_GAME_WINDOWS_ASSET|EPIC_GAME_DLC)))continue;
        EpicGameFacts *f=facts+nf;f->id=g->id;f->flags=g->flags;f->third_party=g->third_party;
        snprintf(f->app_name,sizeof(f->app_name),"%s",g->app_name);snprintf(f->namespace_id,sizeof(f->namespace_id),"%s",g->namespace_id);
        snprintf(f->catalog_item_id,sizeof(f->catalog_item_id),"%s",g->catalog_item_id);snprintf(f->build_version,sizeof(f->build_version),"%s",g->build_version);
        snprintf(f->cloud_folder,sizeof(f->cloud_folder),"%s",epic_game_extra(&lib,g,EPIC_EXTRA_CLOUD_FOLDER));
        snprintf(f->cloud_include,sizeof(f->cloud_include),"%s",epic_game_extra(&lib,g,EPIC_EXTRA_CLOUD_INCLUDE));
        snprintf(f->cloud_exclude,sizeof(f->cloud_exclude),"%s",epic_game_extra(&lib,g,EPIC_EXTRA_CLOUD_EXCLUDE));
        snprintf(f->launch_args,sizeof(f->launch_args),"%s",epic_game_extra(&lib,g,EPIC_EXTRA_LAUNCH_ARGS));
        /* A DLC's game: same namespace, catalog id = mainGameItem.id. */
        if((g->flags&EPIC_GAME_DLC)&&g->main_catalog_item_id[0])
            for(unsigned k=0;k<lib.count;++k){const EpicGame *m=lib.games+k;
                if(m->id&&!(m->flags&EPIC_GAME_DLC)&&!strcmp(m->namespace_id,g->namespace_id)&&!strcmp(m->catalog_item_id,g->main_catalog_item_id)){f->main_id=m->id;break;}}
        ++nf;
    }
    if(!facts||!e->has_dir||epic_games_save(e->dir,facts,nf))st.facts_failed=1;
    if(facts){wipe(facts,(size_t)(lib.count?lib.count:1)*sizeof(*facts));memory_free(facts);}
    for(unsigned i=0;i<lib.count;++i){
        const EpicGame *g=lib.games+i;int dlc=(g->flags&EPIC_GAME_DLC)!=0;
        if(!g->id){++st.dropped;continue;}                                     /* registry full or unreadable */
        if(!dlc&&!(g->flags&EPIC_GAME_WINDOWS_ASSET)){++st.dropped;continue;}  /* no Windows build: not a game for this console */
        ContractApp *a=apps+n;a->appid=g->id;a->app_type=dlc?1:0;name_copy(a->name,sizeof(a->name),g->title);
        snprintf(a->source_type,sizeof(a->source_type),"%s",g->flags&EPIC_GAME_THIRD_PARTY?EPIC_SOURCE_THIRD_PARTY:dlc?"dlc":"game");
        table[n].id=g->id;memcpy(table[n].cover,g->cover_url,sizeof(table[n].cover));memcpy(table[n].hero,g->hero_url,sizeof(table[n].hero));
        st.games+=!dlc;st.dlc+=dlc;st.unsupported+=(g->flags&EPIC_GAME_THIRD_PARTY)!=0;st.no_metadata+=!(g->flags&EPIC_GAME_METADATA);++n;
    }
    epic_library_free(&lib);
    /* Ascending by game id (registry numbers follow first sight, not the server order); the table in the same order. */
    qsort(apps,n,sizeof(*apps),app_cmp);
    for(uint32_t i=0;i<n;++i){uint32_t want=apps[i].appid;for(uint32_t j=i;j<n;++j)if(table[j].id==want){if(j!=i){EpicArt t=table[i];table[i]=table[j];table[j]=t;wipe(&t,sizeof(t));}break;}}
    memset(out,0,sizeof(*out));out->apps=apps;out->count=n;
    for(uint32_t i=0;i<n;++i){out->counts[apps[i].app_type]++;out->missing_names+=!apps[i].name[0];}
    out->synchronized_at=out->updated_at=(uint64_t)now_s();
    if(e->has_dir){art_save(e->dir,e->token.account_id,table,n);desc_dir_set(e->dir);}
    pthread_mutex_lock(&art_lock);art_replace_locked(table,n,e->token.account_id);pthread_mutex_unlock(&art_lock);
    e->stats=st;return 0;
}
static const ProviderOps epic_ops={
    .id=PROVIDER_EPIC,.key="epic",.label="Epic Games",
    .create=create,.destroy=destroy,.login_begin=login_begin,.login_poll=login_poll,.login_cancel=login_cancel,.restore=restore,
    .reconnect=reconnect,.interrupt=interrupt,.logout=logout,.finish_logout=finish_logout,.status=status,
    .library=library,.artwork_known=artwork_known,.cover=cover,.artwork_refs=artwork_refs,.asset=asset,.artwork_owner=artwork_owner,
    .description=description,
};
const ProviderOps *provider_epic_ops(void){return &epic_ops;}
