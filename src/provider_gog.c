/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(providers): GOG behind ProviderOps (with the LAN code page) | GOG za interfejsem ProviderOps (ze stroną kodu w sieci lokalnej) */
/* GOG behind ProviderOps (docs/GOG.md). Synchronous calls on the GOG account worker (gog_account.c); the LAN page runs its
 * own thread (lan_paste.c) whose check callback exchanges the pasted code instance-free and hands the token over under a
 * lock; the artwork operations are instance-free and run on the images worker of network_client.c. Nothing is logged. */
#include "provider_gog.h"
#include "i18n.h"
#include "gog_library.h"
#include "lan_paste.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "cover_image.h"
#include "library_merge.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define REFRESH_MARGIN_S 300        /* refresh the access token when it expires within 5 min */
#define CHECK_DEADLINE_MS 18000u    /* the phone gets its answer within ~20 s (GOG_DESIGN 1.3) */
_Static_assert(GOG_LIBRARY_ITEMS_MAX<=CONTRACT_MAX_LIBRARY_GAMES,"GOG library fits the contract");
_Static_assert(LAN_PASTE_URL_MAX<=PROVIDER_QR_MAX&&GOG_USER_ID_MAX<PROVIDER_OWNER_MAX&&GOG_NAME_MAX<sizeof(((ProviderStatus *)0)->display_name),"GOG status fits");
_Static_assert(GOG_LOGIN_URL_MAX<LAN_PASTE_LOGIN_URL_MAX,"login URL fits the LAN page");
typedef struct {pthread_mutex_t lock;int ready;GogToken token;int stage,rc,http,checks;} Handoff;
typedef struct {
    atomic_int *cancelled;char dir[1024];int has_dir;
    int state,result,storage,checking;uint64_t expires_at;
    GogToken token;LanPaste *lan;char qr[PROVIDER_QR_MAX];GogLanStats lan_last;int seen_checks;
    Handoff h;GogProviderTrace trace;GogLibraryStats stats;
} GogProvider;
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static GogProvider *gog(Provider *p){return (GogProvider *)p;}
static const GogProvider *cgog(const Provider *p){return (const GogProvider *)p;}
static int64_t now_s(void){return (int64_t)time(NULL);}
static void call_init(GogProvider *e,GogAuthCall *c){memset(c,0,sizeof(*c));c->cancelled=e->cancelled;}
static void trace(GogProvider *e,const GogAuthCall *c,int rc){e->trace.stage=c->stage;e->trace.rc=rc;e->trace.http=c->http_status;}
static int io(int rc){return rc>=0?0:rc>=STEAM_IO_NOT_FOUND?rc:STEAM_IO_PROTOCOL;}
static char login_url[GOG_LOGIN_URL_MAX+1];static pthread_once_t login_once=PTHREAD_ONCE_INIT;
static void login_make(void){if(gog_auth_login_url(login_url,sizeof(login_url))<0)login_url[0]=0;}
const char *provider_gog_login_url(void){pthread_once(&login_once,login_make);return login_url;}
static void lan_snapshot(GogProvider *e){
    if(!e->lan)return;LanPasteStats s;lan_paste_stats(e->lan,&s);
    e->lan_last=(GogLanStats){lan_paste_state(e->lan),s.port,s.connections,s.refused,s.bad_token,s.bad_posts,s.rejected,s.oversized,s.error};
}
static void lan_stop(GogProvider *e){if(e->lan){lan_snapshot(e);lan_paste_stop(e->lan);e->lan=NULL;e->lan_last.state=e->lan_last.state==LAN_PASTE_RUNNING||e->lan_last.state==LAN_PASTE_CHECKING?LAN_PASTE_STOPPED:e->lan_last.state;}}
static void login_wipe(GogProvider *e){
    lan_stop(e);wipe(e->qr,sizeof(e->qr));e->expires_at=0;e->checking=0;
    pthread_mutex_lock(&e->h.lock);gog_token_wipe(&e->h.token);e->h.ready=0;pthread_mutex_unlock(&e->h.lock);
}
static Provider *create(atomic_int *cancelled,const char *store_dir){
    if(store_dir&&(store_dir[0]!='/'||strlen(store_dir)>=sizeof(((GogProvider *)0)->dir))){errno=EINVAL;return NULL;}
    GogProvider *e=memory_calloc(1,sizeof(*e));if(!e)return NULL;
    int rc=pthread_mutex_init(&e->h.lock,NULL);if(rc){memory_free(e);errno=rc;return NULL;}
    e->cancelled=cancelled;if(store_dir){strcpy(e->dir,store_dir);e->has_dir=1;}
    e->state=PROVIDER_AUTH_SIGNED_OUT;e->storage=e->has_dir?PROVIDER_STORE_EMPTY:PROVIDER_STORE_RAM;return (Provider *)e;
}
static void destroy(Provider *p){if(!p)return;GogProvider *e=gog(p);lan_stop(e);pthread_mutex_destroy(&e->h.lock);wipe(e,sizeof(*e));memory_free(e);}
static int store_save(GogProvider *e){
    if(!e->has_dir){e->storage=PROVIDER_STORE_RAM;return 0;}
    if(gog_auth_store_save(e->dir,&e->token)){e->storage=PROVIDER_STORE_ERROR;e->trace=(GogProviderTrace){GOG_AUTH_STAGE_STORE,GOG_AUTH_E_STORE,0};return -1;}
    e->storage=PROVIDER_STORE_SAVED;return 0;
}
/* A token of a fresh login (LAN page or typed code): username from userData.json (best effort), session saved. */
static void adopt(GogProvider *e,GogToken *t){
    GogAuthCall c;call_init(e,&c);char sum[GOG_CHECKSUM_MAX+1];
    int rc=gog_auth_user(&c,t->access_token,t->username,sizeof(t->username),sum);if(rc){t->username[0]=0;trace(e,&c,rc);}
    wipe(sum,sizeof(sum));gog_token_wipe(&e->token);e->token=*t;gog_token_wipe(t);
    login_wipe(e);e->state=PROVIDER_AUTH_SIGNED_IN;e->result=0;(void)store_save(e);
}
static void invalid(GogProvider *e){
    gog_token_wipe(&e->token);login_wipe(e);e->state=PROVIDER_AUTH_INVALID;
    if(e->has_dir)e->storage=gog_auth_store_clear_credentials(e->dir)?PROVIDER_STORE_ERROR:PROVIDER_STORE_EMPTY;
}
/* LAN page thread: pasted text -> code -> tokens (instance-free), handed to the worker. Never touches e->token. */
static int lan_check(void *ctx,const char *text,atomic_int *cancel){
    GogProvider *e=ctx;char code[GOG_AUTH_CODE_MAX+1];
    if(gog_auth_code_extract(text,code)){pthread_mutex_lock(&e->h.lock);e->h.stage=GOG_AUTH_STAGE_CODE;e->h.rc=GOG_AUTH_E_INPUT;e->h.http=0;++e->h.checks;pthread_mutex_unlock(&e->h.lock);return LAN_PASTE_CHECK_INPUT;}
    GogToken *t=memory_calloc(1,sizeof(*t));if(!t){wipe(code,sizeof(code));return LAN_PASTE_CHECK_LATER;}
    GogAuthCall c;memset(&c,0,sizeof(c));c.cancelled=cancel;c.deadline_ms=np_milliseconds()+CHECK_DEADLINE_MS;
    int rc=gog_auth_exchange_code(&c,code,t);wipe(code,sizeof(code));
    pthread_mutex_lock(&e->h.lock);e->h.stage=c.stage;e->h.rc=rc;e->h.http=c.http_status;++e->h.checks;
    if(!rc){gog_token_wipe(&e->h.token);e->h.token=*t;e->h.ready=1;}
    pthread_mutex_unlock(&e->h.lock);gog_token_wipe(t);memory_free(t);
    return !rc?LAN_PASTE_CHECK_ACCEPTED:rc==GOG_AUTH_E_REJECTED?LAN_PASTE_CHECK_REJECTED:rc==GOG_AUTH_E_INPUT?LAN_PASTE_CHECK_INPUT:LAN_PASTE_CHECK_LATER;
}
static int login_begin(Provider *p){
    GogProvider *e=gog(p);login_wipe(e);memset(&e->lan_last,0,sizeof(e->lan_last));
    pthread_mutex_lock(&e->h.lock);e->h.checks=0;pthread_mutex_unlock(&e->h.lock);e->seen_checks=0;
    const char *url=provider_gog_login_url();
    e->lan=url[0]?lan_paste_start(url,lan_check,e,e->qr,sizeof(e->qr)):NULL;
    if(!e->lan){int error=url[0]?(errno?errno:EIO):EINVAL;e->trace=(GogProviderTrace){GOG_TRACE_LAN,error,0};e->result=error;e->state=PROVIDER_AUTH_FAILED;wipe(e->qr,sizeof(e->qr));return STEAM_IO_ERROR;}
    lan_snapshot(e);e->state=PROVIDER_AUTH_WAITING;e->expires_at=(uint64_t)now_s()+LAN_PASTE_TTL_S;e->result=0;return 0;
}
/* Access token for the next request: refreshed when it expires within margin. 0, or the refresh failure. */
static int refresh(GogProvider *e,int64_t margin){
    if(!gog_token_access_stale(&e->token,now_s(),margin))return 0;
    if(!e->token.refresh_token[0]){invalid(e);return STEAM_IO_PROTOCOL;}
    GogAuthCall c;call_init(e,&c);int rc=gog_auth_refresh(&c,&e->token);trace(e,&c,rc);e->result=rc;
    if(!rc){e->state=PROVIDER_AUTH_SIGNED_IN;(void)store_save(e);return 0;}   /* the refresh token may rotate: saved at once */
    if(rc==GOG_AUTH_E_REJECTED){invalid(e);return STEAM_IO_PROTOCOL;}
    if(rc!=STEAM_IO_CANCELLED)e->state=PROVIDER_AUTH_RECONNECTING;   /* network, 5xx, throttled: the session stays */
    return io(rc);
}
static int login_poll(Provider *p){
    GogProvider *e=gog(p);
    if(e->state==PROVIDER_AUTH_SIGNED_IN)return refresh(e,REFRESH_MARGIN_S);
    if(e->state!=PROVIDER_AUTH_WAITING)return 0;
    GogToken *t=NULL;
    pthread_mutex_lock(&e->h.lock);
    if(e->h.checks!=e->seen_checks){e->seen_checks=e->h.checks;e->trace=(GogProviderTrace){e->h.stage,e->h.rc,e->h.http};e->result=e->h.rc;}
    if(e->h.ready&&(t=memory_calloc(1,sizeof(*t)))){*t=e->h.token;gog_token_wipe(&e->h.token);e->h.ready=0;}
    pthread_mutex_unlock(&e->h.lock);
    if(t){adopt(e,t);memory_free(t);return 0;}
    lan_snapshot(e);int ls=e->lan_last.state;e->checking=ls==LAN_PASTE_CHECKING;
    if(ls==LAN_PASTE_EXPIRED||(uint64_t)now_s()>=e->expires_at){login_wipe(e);e->state=PROVIDER_AUTH_EXPIRED;return 0;}
    if(ls==LAN_PASTE_LOCKED){login_wipe(e);e->state=PROVIDER_AUTH_DENIED;e->result=GOG_AUTH_E_REJECTED;return 0;}
    if(ls==LAN_PASTE_FAILED||ls==LAN_PASTE_STOPPED){int error=e->lan_last.error?e->lan_last.error:EIO;login_wipe(e);e->state=PROVIDER_AUTH_FAILED;
        e->trace=(GogProviderTrace){GOG_TRACE_LAN,error,0};return STEAM_IO_ERROR;}
    return 0;
}
static void login_cancel(Provider *p){GogProvider *e=gog(p);login_wipe(e);if(e->state==PROVIDER_AUTH_WAITING||e->state==PROVIDER_AUTH_CONNECTING)e->state=PROVIDER_AUTH_CANCELLED;}
static int restore(Provider *p){
    GogProvider *e=gog(p);if(!e->has_dir)return 0;
    gog_token_wipe(&e->token);int rc=gog_auth_store_load(e->dir,&e->token);
    if(rc==2){e->storage=PROVIDER_STORE_PENDING;return 1;}
    if(rc==1){e->storage=PROVIDER_STORE_EMPTY;e->state=PROVIDER_AUTH_SIGNED_OUT;return 0;}
    if(rc){gog_token_wipe(&e->token);e->storage=PROVIDER_STORE_ERROR;e->state=PROVIDER_AUTH_SIGNED_OUT;return 0;}
    e->storage=PROVIDER_STORE_SAVED;e->state=PROVIDER_AUTH_RECONNECTING;return 0;   /* refresh token only: reconnect() refreshes */
}
static int reconnect(Provider *p){
    GogProvider *e=gog(p);if(e->state!=PROVIDER_AUTH_RECONNECTING&&e->state!=PROVIDER_AUTH_SIGNED_IN)return STEAM_IO_PROTOCOL;
    if(e->state==PROVIDER_AUTH_RECONNECTING)e->token.expires_at=0;   /* force the refresh grant */
    return refresh(e,REFRESH_MARGIN_S);
}
static void interrupt(Provider *p){(void)p;}   /* one HTTPS request per call: no stream to drop */
/* GOG has no token revocation the clients use (GOG_DESIGN 1.1): the session is forgotten locally. */
static int logout(Provider *p){
    GogProvider *e=gog(p);int rc=0;
    if(e->has_dir&&gog_auth_store_begin_logout(e->dir))rc=STEAM_IO_ERROR;
    gog_token_wipe(&e->token);login_wipe(e);provider_gog_artwork_clear();
    if(e->has_dir&&gog_auth_store_clear_credentials(e->dir))rc=STEAM_IO_ERROR;
    e->state=PROVIDER_AUTH_SIGNED_OUT;e->result=rc;e->storage=e->has_dir?(rc?PROVIDER_STORE_ERROR:PROVIDER_STORE_PENDING):PROVIDER_STORE_RAM;
    memset(&e->stats,0,sizeof(e->stats));return rc;
}
static int finish_logout(Provider *p){
    GogProvider *e=gog(p);if(!e->has_dir)return 0;
    if(gog_auth_store_finish_logout(e->dir)){e->storage=PROVIDER_STORE_ERROR;return STEAM_IO_ERROR;}
    e->storage=PROVIDER_STORE_EMPTY;return 0;
}
static void status(const Provider *p,ProviderStatus *out){
    memset(out,0,sizeof(*out));const GogProvider *e=cgog(p);
    if(!e){out->storage=PROVIDER_STORE_RAM;return;}
    out->state=e->state==PROVIDER_AUTH_WAITING&&e->checking?PROVIDER_AUTH_CONNECTING:e->state;   /* a pasted code is being exchanged */
    out->result=e->result;out->storage=e->storage;out->expires_at=e->expires_at;out->poll_ms=100;
    if(e->state==PROVIDER_AUTH_WAITING)memcpy(out->qr,e->qr,sizeof(out->qr));
    if(e->state==PROVIDER_AUTH_SIGNED_IN||e->state==PROVIDER_AUTH_RECONNECTING){
        snprintf(out->owner,sizeof(out->owner),"%s",e->token.user_id);snprintf(out->display_name,sizeof(out->display_name),"%s",e->token.username);}
}
int provider_gog_code_login(Provider *p,const char *typed){
    GogProvider *e=gog(p);if(!e)return STEAM_IO_PROTOCOL;
    int live=e->token.refresh_token[0]!=0;login_wipe(e);e->state=PROVIDER_AUTH_CONNECTING;
    char code[GOG_AUTH_CODE_MAX+1];GogAuthCall c;call_init(e,&c);c.stage=GOG_AUTH_STAGE_CODE;
    int rc=gog_auth_code_extract(typed,code);GogToken *t=NULL;
    if(!rc){t=memory_calloc(1,sizeof(*t));if(!t)rc=STEAM_IO_LIMIT;else rc=gog_auth_exchange_code(&c,code,t);}
    wipe(code,sizeof(code));trace(e,&c,rc);if(!c.stage)e->trace.stage=GOG_AUTH_STAGE_CODE;e->result=rc;
    if(rc){if(t){gog_token_wipe(t);memory_free(t);}
        e->state=rc==GOG_AUTH_E_INPUT||rc==GOG_AUTH_E_REJECTED?PROVIDER_AUTH_DENIED:rc==STEAM_IO_CANCELLED?PROVIDER_AUTH_CANCELLED:PROVIDER_AUTH_FAILED;
        if(live)e->state=PROVIDER_AUTH_SIGNED_IN;   /* a refused code never drops a live session */
        return rc;}
    adopt(e,t);memory_free(t);return 0;
}
void provider_gog_trace(const Provider *p,GogProviderTrace *out){if(!out)return;memset(out,0,sizeof(*out));if(p)*out=cgog(p)->trace;}
void provider_gog_lan_stats(const Provider *p,GogLanStats *out){
    if(!out)return;memset(out,0,sizeof(*out));if(!p)return;GogProvider *e=(GogProvider *)p;lan_snapshot(e);*out=e->lan_last;
}
int provider_gog_session(const Provider *p,GogToken *out){
    if(!out)return -1;gog_token_wipe(out);const GogProvider *e=cgog(p);
    if(!e||e->state!=PROVIDER_AUTH_SIGNED_IN||!e->token.access_token[0]||!e->token.user_id[0])return -1;
    *out=e->token;return 0;
}
void provider_gog_library_stats(const Provider *p,GogLibraryStats *out){if(!out)return;memset(out,0,sizeof(*out));if(p)*out=cgog(p)->stats;}

/* ---------------- artwork table (process-wide, bound to one account) ---------------- */
/* Per game: offsets of its pinned image URLs in one pool (0 = none). */
typedef struct {uint32_t id,image,logo,background;uint64_t product;} GogArt;   /* product: the public description's id */
static pthread_mutex_t art_lock=PTHREAD_MUTEX_INITIALIZER;
static GogArt *art;static uint32_t art_count;static char *art_pool;static size_t art_pool_size;static char art_owner[GOG_USER_ID_MAX+1];
static void art_replace_locked(GogArt *t,uint32_t n,char *pool,size_t pool_size,const char *owner){
    if(art){wipe(art,(size_t)art_count*sizeof(*art));memory_free(art);}if(art_pool){wipe(art_pool,art_pool_size);memory_free(art_pool);}
    art=t;art_count=t?n:0;art_pool=t?pool:NULL;art_pool_size=t?pool_size:0;wipe(art_owner,sizeof(art_owner));
    if(t&&owner)snprintf(art_owner,sizeof(art_owner),"%s",owner);
}
void provider_gog_artwork_clear(void){pthread_mutex_lock(&art_lock);art_replace_locked(NULL,0,NULL,0,NULL);pthread_mutex_unlock(&art_lock);}
static int art_cmp(const void *a,const void *b){uint32_t x=((const GogArt *)a)->id,y=((const GogArt *)b)->id;return x<y?-1:x>y;}
/* Table of the numbered records of l (ids set): ascending, pool of NUL-terminated URLs. 0 or -1 (ENOMEM). */
static int art_build(const GogLibrary *l,const char *owner){
    size_t pool=1;uint32_t n=0;
    for(unsigned i=0;i<l->count;++i){const GogGame *g=l->games+i;if(!g->id)continue;++n;pool+=strlen(g->image)+strlen(g->logo)+strlen(g->background)+3;}
    GogArt *t=memory_calloc(n?n:1,sizeof(*t));char *p=memory_calloc(1,pool);
    if(!t||!p){memory_free(t);memory_free(p);errno=ENOMEM;return -1;}
    size_t at=1;uint32_t k=0;
    for(unsigned i=0;i<l->count;++i){const GogGame *g=l->games+i;if(!g->id)continue;GogArt *a=t+k++;a->id=g->id;a->product=g->product;
        const char *src[3]={g->image,g->logo,g->background};uint32_t *dst[3]={&a->image,&a->logo,&a->background};
        for(unsigned j=0;j<3;++j){size_t len=strlen(src[j]);if(!len)continue;*dst[j]=(uint32_t)at;memcpy(p+at,src[j],len+1);at+=len+1;}}
    qsort(t,n,sizeof(*t),art_cmp);
    pthread_mutex_lock(&art_lock);art_replace_locked(t,n,p,pool,owner);pthread_mutex_unlock(&art_lock);return 0;
}
int provider_gog_artwork_seed(const char *dir,const char *owner){
    if(!dir||!gog_user_id_valid(owner)){errno=EINVAL;return -1;}
    GogLibrary l;char sum[GOG_CHECKSUM_MAX+1];int64_t saved=0;int rc=gog_catalog_load(dir,owner,&l,sum,&saved);wipe(sum,sizeof(sum));
    if(rc<0)return -1;if(rc){provider_gog_artwork_clear();return 0;}   /* no file / another account: covers wait for a sync */
    GogRegistry *reg=NULL;if(gog_registry_load(dir,&reg)){int e=errno;gog_library_free(&l);errno=e;return -1;}
    for(unsigned i=0;i<l.count;++i)l.games[i].id=gog_registry_lookup(reg,l.games[i].product);
    gog_registry_free(reg);rc=art_build(&l,owner);gog_library_free(&l);return rc;
}
enum {ART_TILE,ART_LOGO,ART_BACKGROUND};
/* 1 and the URL of kind ("" = known game without it), 0 unknown game. owner NULL: any (assets of the table). */
static int art_url(const char *owner,uint32_t id,int kind,char url[GOG_IMAGE_URL_MAX]){
    url[0]=0;pthread_mutex_lock(&art_lock);const GogArt *a=NULL;
    if(GAME_ID_PROVIDER(id)==PROVIDER_GOG&&(!owner||(art_owner[0]&&!strcmp(owner,art_owner)))){
        GogArt key={.id=id};a=art?bsearch(&key,art,art_count,sizeof(*art),art_cmp):NULL;}
    if(a){uint32_t off=kind==ART_TILE?a->image:kind==ART_LOGO?a->logo:a->background;if(off&&off<art_pool_size)snprintf(url,GOG_IMAGE_URL_MAX,"%s",art_pool+off);}
    pthread_mutex_unlock(&art_lock);return a!=NULL;
}
/* Descriptions (docs/GOG.md, docs/GAME_DESCRIPTIONS.md): the public product page of a game of the table (no token). */
static int description(uint32_t id,atomic_int *cancelled,char *out,size_t capacity,char *full,size_t full_capacity){
    uint64_t product=0;pthread_mutex_lock(&art_lock);const GogArt *a=NULL;int loaded=art!=NULL;
    if(GAME_ID_PROVIDER(id)==PROVIDER_GOG&&art){GogArt key={.id=id};a=bsearch(&key,art,art_count,sizeof(*art),art_cmp);}
    if(a)product=a->product;pthread_mutex_unlock(&art_lock);
    /* Not in the synchronized library: "Brak opisu"; no library known yet (start, signed out): asked again later. */
    if(!product){if(out&&capacity)out[0]=0;if(full&&full_capacity)full[0]=0;return loaded?STEAM_IO_NOT_FOUND:STEAM_IO_ERROR;}
    return gog_product_description(product,i18n_builtin_language(),cancelled,out,capacity,full,full_capacity);   /* the app language */
}
static void artwork_owner(char *out,size_t capacity){if(!out||!capacity)return;pthread_mutex_lock(&art_lock);snprintf(out,capacity,"%s",art_owner);pthread_mutex_unlock(&art_lock);}
static int artwork_known(const char *owner,uint32_t id){char url[GOG_IMAGE_URL_MAX];int known=owner&&owner[0]&&art_url(owner,id,ART_TILE,url);wipe(url,sizeof(url));return known;}
static uint32_t be32(const unsigned char *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
/* JPEG or a PNG that reaches IDAT without an animation chunk (same rule as Epic and SteamGridDB images). */
static int still_image(const unsigned char *p,size_t n){
    static const unsigned char png[8]={0x89,'P','N','G',13,10,26,10};
    if(n>=3&&p[0]==0xFF&&p[1]==0xD8&&p[2]==0xFF)return 1;if(n<8||memcmp(p,png,8))return 0;
    for(size_t at=8;;){if(n-at<8)return 0;size_t len=be32(p+at);const unsigned char *type=p+at+4;if(!memcmp(type,"acTL",4))return 0;if(!memcmp(type,"IDAT",4))return 1;if(len>n-at-8||n-at-8-len<4)return 0;at+=8+len+4;}
}
/* Pinned GOG image URL (+ suffix), fetched without credentials. 404/410 = STEAM_IO_NOT_FOUND (next candidate). */
static int fetch(const char *url,const char *suffix,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size){
    *body=NULL;*size=0;if(!url[0])return STEAM_IO_NOT_FOUND;
    char full[GOG_IMAGE_URL_MAX+16],check[GOG_IMAGE_URL_MAX];int n=snprintf(full,sizeof(full),"%s%s",url,suffix?suffix:"");
    if(n<0||(size_t)n>=GOG_IMAGE_URL_MAX||gog_image_url(full,check)||strcmp(full,check)||!limit)return STEAM_IO_PROTOCOL;
    const char *host=full+8,*slash=strchr(host,'/');char name[64];size_t hn=slash?(size_t)(slash-host):0;
    if(!slash||hn>=sizeof(name))return STEAM_IO_PROTOCOL;memcpy(name,host,hn);name[hn]=0;
    atomic_int local;atomic_init(&local,0);unsigned char *data=NULL;size_t used=0;int status=0;
    int rc=steam_http_get_persistent(name,slash,"image/jpeg, image/png",NULL,limit,cancel?cancel:&local,&data,&used,&status);
    if(!rc){if(status==404||status==410)rc=STEAM_IO_NOT_FOUND;else if(status!=200)rc=status==429||status>=500?STEAM_IO_ERROR:STEAM_IO_PROTOCOL;
        else if(!still_image(data,used))rc=STEAM_IO_PROTOCOL;else{*body=data;*size=used;data=NULL;}}
    memory_free(data);return rc;
}
/* Library thumbnail: the landscape logo2x of products, else the store tile + GOG_COVER_SUFFIX (GOG_DESIGN 2.5). */
static int cover(const char *owner,uint32_t id,atomic_int *cancelled,unsigned char **body,size_t *size){
    *body=NULL;*size=0;char url[GOG_IMAGE_URL_MAX];if(!owner||!owner[0]||!art_url(owner,id,ART_LOGO,url))return STEAM_IO_PROTOCOL;
    int rc=fetch(url,NULL,COVER_CHOICE_MAX_BYTES,cancelled,body,size);
    if(rc==STEAM_IO_NOT_FOUND&&art_url(owner,id,ART_TILE,url))rc=fetch(url,GOG_COVER_SUFFIX,COVER_CHOICE_MAX_BYTES,cancelled,body,size);
    wipe(url,sizeof(url));return rc;
}
static unsigned artwork_refs(const char *owner,uint32_t id,int kind,char refs[][PROVIDER_REF_MAX],unsigned capacity){
    char url[GOG_IMAGE_URL_MAX];unsigned n=0;if(!refs||!capacity||!owner||!owner[0])return 0;
    if(kind==COVER_KIND_HERO){if(art_url(owner,id,ART_BACKGROUND,url)&&url[0])strcpy(refs[n++],"background");}
    else{if(art_url(owner,id,ART_LOGO,url)&&url[0])strcpy(refs[n++],"logo");if(n<capacity&&art_url(owner,id,ART_TILE,url)&&url[0])strcpy(refs[n++],"tile");}
    wipe(url,sizeof(url));return n;
}
static int asset(uint32_t id,const char *ref,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size){
    *body=NULL;*size=0;if(!ref)return STEAM_IO_PROTOCOL;
    int kind=!strcmp(ref,"logo")?ART_LOGO:!strcmp(ref,"tile")?ART_TILE:!strcmp(ref,"background")?ART_BACKGROUND:-1;
    if(kind<0)return STEAM_IO_NOT_FOUND;   /* asset names of another provider's earlier choice */
    char url[GOG_IMAGE_URL_MAX];if(!art_url(NULL,id,kind,url))return STEAM_IO_PROTOCOL;
    int rc=fetch(url,kind==ART_TILE?GOG_COVER_SUFFIX:NULL,limit,cancelled,body,size);wipe(url,sizeof(url));return rc;
}

/* ---------------- library ---------------- */
static int app_cmp(const void *a,const void *b){uint32_t x=((const ContractApp *)a)->appid,y=((const ContractApp *)b)->appid;return x<y?-1:x>y;}
static void name_copy(char *out,size_t cap,const char *title){size_t n=0;for(;title[n]&&n+1<cap;++n)out[n]=(unsigned char)title[n]<0x20||title[n]==0x7f?' ':title[n];out[n]=0;}
static int lib_io(int rc){return rc==GOG_E_AUTH||rc==GOG_E_RESPONSE||rc==GOG_E_PAGING||rc==GOG_E_ARGUMENT?STEAM_IO_PROTOCOL:rc==GOG_E_THROTTLED||rc==GOG_E_SERVER?STEAM_IO_ERROR:rc;}
/* userData.json: username (kept when the answer has none) and checksum.games. One refresh on a revoked token. */
static int user_data(GogProvider *e,char sum[GOG_CHECKSUM_MAX+1]){
    char name[GOG_NAME_MAX+1];int rc=0;
    for(int attempt=0;attempt<2;++attempt){
        GogAuthCall c;call_init(e,&c);rc=gog_auth_user(&c,e->token.access_token,name,sizeof(name),sum);trace(e,&c,rc);
        if(rc!=GOG_AUTH_E_REJECTED||attempt)break;
        e->token.expires_at=0;int r=refresh(e,REFRESH_MARGIN_S);if(r){wipe(name,sizeof(name));return r;}
    }
    if(rc==GOG_AUTH_E_REJECTED){invalid(e);wipe(name,sizeof(name));return STEAM_IO_PROTOCOL;}
    if(!rc&&name[0]&&strcmp(name,e->token.username)){snprintf(e->token.username,sizeof(e->token.username),"%s",name);(void)store_save(e);}
    wipe(name,sizeof(name));return rc?io(rc):0;
}
static int library(Provider *p,MetadataSnapshot *out){
    GogProvider *e=gog(p);
    if(e->state!=PROVIDER_AUTH_SIGNED_IN&&e->state!=PROVIDER_AUTH_RECONNECTING)return STEAM_IO_PROTOCOL;
    int rc=refresh(e,REFRESH_MARGIN_S);if(rc)return rc;
    if(strlen(e->token.access_token)>GOG_LIBRARY_TOKEN_MAX){e->trace=(GogProviderTrace){GOG_TRACE_TOKEN,GOG_E_ARGUMENT,0};return STEAM_IO_LIMIT;}
    char sum[GOG_CHECKSUM_MAX+1]={0},cached_sum[GOG_CHECKSUM_MAX+1]={0};
    if((rc=user_data(e,sum)))return rc;
    GogLibraryStats st={0};int64_t now=now_s(),saved=0;
    GogLibrary cache,lib;memset(&cache,0,sizeof(cache));memset(&lib,0,sizeof(lib));
    int crc=e->has_dir?gog_catalog_load(e->dir,e->token.user_id,&cache,cached_sum,&saved):1;
    if(crc<0){e->trace=(GogProviderTrace){GOG_TRACE_CATALOG,errno?errno:EIO,0};crc=1;}
    /* The same checksum.games and a cache younger than a day: no library request at all (GOG_DESIGN 2.4, UNVERIFIED that
     * the checksum changes with every purchase - the day bounds the staleness). */
    if(!crc&&sum[0]&&!strcmp(sum,cached_sum)&&now>=saved&&now-saved<(int64_t)GOG_CATALOG_FRESH_S){lib=cache;memset(&cache,0,sizeof(cache));st.cached=1;}
    else{
        if(gog_library_init(&lib,GOG_LIBRARY_ITEMS_MAX)){gog_library_free(&cache);return STEAM_IO_LIMIT;}
        GogLibraryRequest req={.token=e->token.access_token,.cancel=e->cancelled};
        rc=gog_library_sync(&req,&lib,crc?NULL:&cache,now-saved);
        if(rc==GOG_E_AUTH){   /* the access token was revoked early: one refresh, one more attempt */
            e->token.expires_at=0;int r=refresh(e,REFRESH_MARGIN_S);
            if(!r){req.token=e->token.access_token;rc=gog_library_sync(&req,&lib,crc?NULL:&cache,now-saved);}else rc=r;
        }
        gog_library_free(&cache);e->trace=(GogProviderTrace){GOG_TRACE_LIBRARY,rc,0};
        if(rc<0){gog_library_free(&lib);return lib_io(rc);}
        if(e->has_dir&&gog_catalog_save(e->dir,e->token.user_id,sum,now,&lib))e->trace=(GogProviderTrace){GOG_TRACE_CATALOG,errno?errno:EIO,0};   /* best effort */
    }
    wipe(sum,sizeof(sum));wipe(cached_sum,sizeof(cached_sum));
    /* Durable numbers (gog-ids.bin): a registry that cannot be read or saved fails the sync instead of numbering games
     * differently from the files (profiles, installs, covers) of earlier sessions. */
    GogRegistry *reg=NULL;int fresh=-1,error=0;
    if(!e->has_dir)error=EINVAL;
    else if(gog_registry_load(e->dir,&reg))error=errno?errno:EIO;
    else{fresh=gog_library_assign_ids(&lib,reg);if(gog_registry_save(reg,e->dir))error=errno?errno:EIO;}
    gog_registry_free(reg);
    if(error){e->trace=(GogProviderTrace){GOG_TRACE_REGISTRY,error,0};gog_library_free(&lib);return STEAM_IO_ERROR;}
    if(fresh<0)e->trace=(GogProviderTrace){GOG_TRACE_REGISTRY,ENOSPC,0};   /* registry full: unnumbered games are dropped (counted) */
    unsigned cap=lib.count?lib.count:1;ContractApp *apps=memory_calloc(cap,sizeof(*apps));
    if(!apps){gog_library_free(&lib);return STEAM_IO_LIMIT;}
    st.dropped=lib.truncated;uint32_t n=0;
    for(unsigned i=0;i<lib.count;++i){
        const GogGame *g=lib.games+i;int dlc=(g->flags&GOG_GAME_DLC)!=0,unsupported=!dlc&&(g->flags&GOG_GAME_UNSUPPORTED);
        if(!g->id){++st.dropped;continue;}
        ContractApp *a=apps+n++;a->appid=g->id;a->app_type=dlc?1:0;name_copy(a->name,sizeof(a->name),g->title);
        snprintf(a->source_type,sizeof(a->source_type),"%s",unsupported?GOG_SOURCE_NO_WINDOWS:dlc?"dlc":"game");
        st.games+=!dlc;st.dlc+=dlc;st.unsupported+=unsupported!=0;st.no_metadata+=!(g->flags&GOG_GAME_METADATA);
    }
    int art_rc=art_build(&lib,e->token.user_id);gog_library_free(&lib);
    if(art_rc){wipe(apps,(size_t)cap*sizeof(*apps));memory_free(apps);return STEAM_IO_LIMIT;}
    qsort(apps,n,sizeof(*apps),app_cmp);
    memset(out,0,sizeof(*out));out->apps=apps;out->count=n;
    for(uint32_t i=0;i<n;++i){out->counts[apps[i].app_type]++;out->missing_names+=!apps[i].name[0];}
    out->synchronized_at=out->updated_at=(uint64_t)now;
    e->stats=st;return 0;
}
static const ProviderOps gog_ops={
    .id=PROVIDER_GOG,.key="gog",.label="GOG",
    .create=create,.destroy=destroy,.login_begin=login_begin,.login_poll=login_poll,.login_cancel=login_cancel,.restore=restore,
    .reconnect=reconnect,.interrupt=interrupt,.logout=logout,.finish_logout=finish_logout,.status=status,
    .library=library,.artwork_known=artwork_known,.cover=cover,.artwork_refs=artwork_refs,.asset=asset,.artwork_owner=artwork_owner,
    .description=description,
};
const ProviderOps *provider_gog_ops(void){return &gog_ops;}
