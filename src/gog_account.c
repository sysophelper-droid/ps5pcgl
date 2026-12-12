/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(gog): GOG account worker thread owning the provider, session and caches | Wątek konta GOG: właściciel dostawcy, sesji i pamięci podręcznych */
/* GOG account worker (docs/GOG.md). The worker alone touches the provider instance, the session store and the GOG caches;
 * the UI thread only queues commands and copies the status; other workers copy the session (gog_account_session). */
#include "gog_account.h"
#include "provider_gog.h"
#include "gog_library.h"
#include "lan_paste.h"
#include "metadata_cache.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "diagnostics.h"
#include "steam_transport.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef GOG_ACCOUNT_TEST
unsigned gog_account_test_second_ms=1000u;
#define SECOND_MS ((uint64_t)gog_account_test_second_ms)
#else
#define SECOND_MS 1000u
#endif
#define TICK_MS 100u
#define REFRESH_CHECK_S 30u          /* signed in: access token checked (refreshed 5 min before expiry) */
#define RETRY_MAX_S 60u              /* reconnect backoff 5, 10, 20, 40, 60 s */
#define CODE_TEXT_MAX 511u           /* keyboard text (TEXT_EDITOR_BYTES): the whole redirect address fits */
_Static_assert(GOG_URL_BYTES>=LAN_PASTE_URL_MAX,"LAN address fits the status");
/* SHA-256 of "ps5steam-gog-library/1": identity of this adapter in metadata-gog.bin; not a credential. */
const char gog_account_cache_binding[65]="d5e7b5de39afc74eb9c36e05836baecd51c7b3afb692a00dcfaa65df7e82c757";
/* gog.library result codes (1..14 as epic.library; 20..23 provider traces). */
enum {LIB_SYNC_START=1,LIB_SYNC_OK=2,LIB_SYNC_FAILED=3,LIB_CACHE_LOADED=4,LIB_CACHE_MISS=5,LIB_ATTACHED=6,LIB_ATTACH_FAILED=7,
      LIB_UNSUPPORTED=8,LIB_DROPPED=9,LIB_LOGOUT=10,LIB_CACHE_SAVE=11,LIB_NO_METADATA=12,LIB_SHORTCUT=13,LIB_CACHE_CLEARED=14,
      LIB_GAMES=51,LIB_DLC=52,LIB_NO_WINDOWS=53};
struct GogAccount {
    pthread_t thread;pthread_mutex_t lock;pthread_cond_t condition;
    atomic_int cancelled,stopping;
    NetworkClient *library;char dir[1024];
    const ProviderOps *ops;Provider *p;              /* worker only */
    int command;char code[CODE_TEXT_MAX+1];          /* queued command (under lock) */
    int logout_pending,cache_clear;                  /* under lock */
    /* worker state */
    int started,sync_wanted,attach_dirty;unsigned retries;uint64_t retry_at,refresh_at,attach_at;
    ContractApp *part;uint32_t part_count;char owner[PROVIDER_OWNER_MAX];
    int last_state,phase,error,sync;uint64_t synchronized_at;GogLibraryStats stats;uint32_t attached;
    GogLanStats lan;                                 /* last reported LAN counters (diagnostic deltas) */
    GogAccountStatus status;                         /* published copy (under lock) */
    GogToken session;int session_valid;              /* signed-in session copy for other threads (under lock; secret) */
    GogToken scratch;                                /* worker: next copy */
    NetworkStatus net;                               /* worker: last copy of the library client's status */
};
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static int stopping(GogAccount *a){return atomic_load(&a->stopping);}
static void part_free(GogAccount *a){if(a->part){wipe(a->part,(size_t)(a->part_count?a->part_count:1)*sizeof(*a->part));memory_free(a->part);}a->part=NULL;a->part_count=0;}
static int classify(int rc,int state){
    if(!rc||rc==STEAM_IO_CANCELLED)return GOG_ERR_NONE;
    if(state==PROVIDER_AUTH_INVALID||rc==GOG_AUTH_E_REJECTED||rc==GOG_E_AUTH)return GOG_ERR_SESSION;
    if(rc==STEAM_IO_CERTIFICATE)return GOG_ERR_CERTIFICATE;
    if(rc==STEAM_IO_ERROR||rc==STEAM_IO_TIMEOUT||rc==STEAM_IO_DNS)return GOG_ERR_NETWORK;
    if(rc==STEAM_IO_LIMIT)return GOG_ERR_MEMORY;
    if(rc==GOG_AUTH_E_STORE)return GOG_ERR_STORAGE;
    return GOG_ERR_SERVICE;
}
static int clamp(int v){return v<-100?-100:v>20000?20000:v;}
static void lan_diag(GogAccount *a){
    GogLanStats s;provider_gog_lan_stats(a->p,&s);GogLanStats *o=&a->lan;
    if(s.port&&s.port!=o->port)diag_emit(DIAG_GOG_LAN,GOG_LAN_START,(int)s.port-9000);
    if(s.refused!=o->refused)diag_emit(DIAG_GOG_LAN,GOG_LAN_REFUSED,(int)s.refused);
    if(s.bad_token!=o->bad_token)diag_emit(DIAG_GOG_LAN,GOG_LAN_BAD_TOKEN,(int)s.bad_token);
    if(s.bad_posts!=o->bad_posts)diag_emit(DIAG_GOG_LAN,GOG_LAN_BAD_POST,(int)s.bad_posts);
    if(s.rejected!=o->rejected)diag_emit(DIAG_GOG_LAN,GOG_LAN_REJECTED,(int)s.rejected);
    if(s.oversized!=o->oversized)diag_emit(DIAG_GOG_LAN,GOG_LAN_OVERSIZED,(int)s.oversized);
    if(s.state!=o->state){
        if(s.state==LAN_PASTE_ACCEPTED)diag_emit(DIAG_GOG_LAN,GOG_LAN_ACCEPTED,0);
        else if(s.state==LAN_PASTE_EXPIRED)diag_emit(DIAG_GOG_LAN,GOG_LAN_EXPIRED,0);
        else if(s.state==LAN_PASTE_LOCKED)diag_emit(DIAG_GOG_LAN,GOG_LAN_LOCKED,(int)s.bad_posts);
        else if(s.state==LAN_PASTE_FAILED)diag_emit(DIAG_GOG_LAN,GOG_LAN_SOCKET,s.error);
    }
    *o=s;
}
/* Status copy for the UI; gog.state on every state change. */
static void publish(GogAccount *a){
    ProviderStatus st;a->ops->status(a->p,&st);
    GogAccountStatus s;memset(&s,0,sizeof(s));
    s.state=st.state;s.storage=st.storage;s.expires_at=st.expires_at;s.phase=a->phase;s.error=a->error;s.sync=a->sync;
    s.synchronized_at=a->synchronized_at;s.games=a->stats.games;s.dlc=a->stats.dlc;s.unsupported=a->stats.unsupported;s.dropped=a->stats.dropped;
    s.attached=a->attached;s.lan_posts=a->lan.bad_posts;
    snprintf(s.qr,sizeof(s.qr),"%s",st.qr);snprintf(s.display_name,sizeof(s.display_name),"%s",st.display_name);
    if(st.state!=a->last_state){a->last_state=st.state;diag_emit(DIAG_GOG_STATE,st.state,st.storage);}
    wipe(&st,sizeof(st));
    int valid=!provider_gog_session(a->p,&a->scratch);
    pthread_mutex_lock(&a->lock);
    if(valid){if(!a->session_valid||memcmp(&a->session,&a->scratch,sizeof(a->session)))a->session=a->scratch;}else if(a->session_valid)gog_token_wipe(&a->session);
    a->session_valid=valid;
    if(a->command||a->logout_pending)s.phase=a->status.phase;   /* a queued command keeps the phase the UI was promised */
    s.revision=a->status.revision;if(memcmp(&s,&a->status,sizeof(s))){s.revision=a->status.revision+1;a->status=s;}
    pthread_mutex_unlock(&a->lock);wipe(&s,sizeof(s));gog_token_wipe(&a->scratch);
}
static void auth_diag(GogAccount *a){
    GogProviderTrace t;provider_gog_trace(a->p,&t);
    if((t.stage>=1&&t.stage<=5)||t.stage==GOG_TRACE_LAN){diag_emit(DIAG_GOG_AUTH,t.stage,clamp(t.rc));if(t.rc<0&&t.http>=100&&t.http<=599)diag_emit(DIAG_GOG_AUTH,100+t.stage,t.http);}
    else if(t.stage>=GOG_TRACE_LIBRARY&&t.stage<=GOG_TRACE_CATALOG&&t.rc)diag_emit(DIAG_GOG_LIBRARY,t.stage,clamp(t.rc));
}
static int trace_rc(GogAccount *a){GogProviderTrace t;provider_gog_trace(a->p,&t);return t.rc;}
static int trace_stage(GogAccount *a){GogProviderTrace t;provider_gog_trace(a->p,&t);return t.stage;}
static int state_of(GogAccount *a){ProviderStatus st;a->ops->status(a->p,&st);int s=st.state;wipe(&st,sizeof(st));return s;}
static void owner_of(GogAccount *a,char out[PROVIDER_OWNER_MAX]){ProviderStatus st;a->ops->status(a->p,&st);memcpy(out,st.owner,PROVIDER_OWNER_MAX);wipe(&st,sizeof(st));}

/* ---- aggregated library (as epic_account.c: with or without the other providers' accounts) ---- */
static void attach(GogAccount *a,uint64_t now){
    if(!a->library||now<a->attach_at||(!a->part_count&&!a->attach_dirty))return;
    NetworkStatus *ns=&a->net;network_status(a->library,ns);
    int ready=!(ns->catalog&&ns->licenses_state==2&&(ns->library_providers&(1u<<PROVIDER_STEAM))&&!network_steam_known(ns)),
        present=(ns->library_parts>>PROVIDER_GOG)&1u;
    wipe(ns,sizeof(*ns));
    if(!ready){if(!present)a->attached=0;return;}
    if(a->part_count){
        if(!a->attach_dirty&&present)return;
        ContractApp *copy=memory_alloc((size_t)a->part_count*sizeof(*copy));
        if(!copy){a->attach_at=now+5000;diag_emit(DIAG_GOG_LIBRARY,LIB_ATTACH_FAILED,ENOMEM);return;}
        memcpy(copy,a->part,(size_t)a->part_count*sizeof(*copy));
        if(!network_catalog_attach(a->library,PROVIDER_GOG,copy,a->part_count)){a->attach_dirty=0;a->attached=a->part_count;diag_emit(DIAG_GOG_LIBRARY,LIB_ATTACHED,(int)a->part_count);}
        else if(errno!=EAGAIN){a->attach_at=now+5000;diag_emit(DIAG_GOG_LIBRARY,LIB_ATTACH_FAILED,errno);}
    }else if(present||a->attach_dirty){
        if(!network_catalog_attach(a->library,PROVIDER_GOG,NULL,0)||errno!=EAGAIN){a->attach_dirty=0;a->attached=0;}
    }
}
static void part_set(GogAccount *a,ContractApp *apps,uint32_t count){part_free(a);a->part=apps;a->part_count=apps?count:0;a->attach_dirty=1;a->attach_at=0;}
static void load_cache(GogAccount *a){
    owner_of(a,a->owner);if(!a->owner[0])return;
    MetadataSnapshot snap;memset(&snap,0,sizeof(snap));
    int rc=metadata_cache_load_provider(a->dir,PROVIDER_GOG,a->owner,gog_account_cache_binding,&snap);
    if(!rc){
        if(provider_gog_artwork_seed(a->dir,a->owner))diag_emit(DIAG_GOG_LIBRARY,LIB_CACHE_MISS,errno?errno:EIO);   /* covers then wait for a sync */
        diag_emit(DIAG_GOG_LIBRARY,LIB_CACHE_LOADED,(int)snap.count);
        a->stats.games=snap.counts[0];a->stats.dlc=snap.counts[1];
        for(uint32_t i=0;i<snap.count;++i)a->stats.unsupported+=!strcmp(snap.apps[i].source_type,GOG_SOURCE_NO_WINDOWS);
        part_set(a,snap.apps,snap.count);snap.apps=NULL;
    }else{
        if(rc==2)(void)metadata_cache_clear_provider(a->dir,PROVIDER_GOG);   /* another account's or adapter's file */
        diag_emit(DIAG_GOG_LIBRARY,LIB_CACHE_MISS,rc<0?(errno?errno:EIO):rc);
    }
    metadata_cache_release(&snap);
}
static void sync_library(GogAccount *a){
    a->phase=GOG_PHASE_SYNC;a->sync=GOG_SYNC_LOADING;publish(a);diag_emit(DIAG_GOG_LIBRARY,LIB_SYNC_START,0);
    MetadataSnapshot snap;memset(&snap,0,sizeof(snap));int rc=a->ops->library(a->p,&snap);auth_diag(a);
    int state=state_of(a);
    if(!rc){
        owner_of(a,a->owner);
        if(a->owner[0]&&metadata_cache_save_provider(a->dir,PROVIDER_GOG,a->owner,gog_account_cache_binding,&snap))diag_emit(DIAG_GOG_LIBRARY,LIB_CACHE_SAVE,errno?errno:EIO);
        provider_gog_library_stats(a->p,&a->stats);
        diag_emit(DIAG_GOG_LIBRARY,LIB_SYNC_OK,(int)snap.count);
        if(a->stats.cached)diag_emit(DIAG_GOG_LIBRARY,LIB_SHORTCUT,(int)snap.count);
        diag_emit(DIAG_GOG_LIBRARY,LIB_GAMES,(int)a->stats.games);diag_emit(DIAG_GOG_LIBRARY,LIB_DLC,(int)a->stats.dlc);
        if(a->stats.unsupported)diag_emit(DIAG_GOG_LIBRARY,LIB_NO_WINDOWS,(int)a->stats.unsupported);
        if(a->stats.dropped)diag_emit(DIAG_GOG_LIBRARY,LIB_DROPPED,clamp((int)a->stats.dropped));
        if(a->stats.no_metadata)diag_emit(DIAG_GOG_LIBRARY,LIB_NO_METADATA,clamp((int)a->stats.no_metadata));
        part_set(a,snap.apps,snap.count);snap.apps=NULL;
        a->sync=GOG_SYNC_READY;a->synchronized_at=(uint64_t)time(NULL);a->error=GOG_ERR_NONE;a->sync_wanted=0;
    }else{
        int t=trace_rc(a),stage=trace_stage(a);diag_emit(DIAG_GOG_LIBRARY,LIB_SYNC_FAILED,clamp(rc));
        a->sync=GOG_SYNC_FAILED;a->error=classify(stage==GOG_TRACE_LIBRARY&&t?t:rc,state);
        if(stage==GOG_TRACE_REGISTRY)a->error=GOG_ERR_STORAGE;
        else if(stage==GOG_TRACE_LIBRARY&&(t==GOG_E_RESPONSE||t==GOG_E_PAGING))a->error=GOG_ERR_LIBRARY;
        a->sync_wanted=state==PROVIDER_AUTH_RECONNECTING&&rc!=STEAM_IO_CANCELLED;
        if(rc==STEAM_IO_CANCELLED)a->sync=GOG_SYNC_NONE;
        if(state==PROVIDER_AUTH_INVALID){part_set(a,NULL,0);provider_gog_artwork_clear();}
    }
    metadata_cache_release(&snap);a->phase=GOG_PHASE_IDLE;
}
/* fresh: a new login syncs the library; a restored session keeps the cached library until the player syncs (as Epic),
 * unless there is no cache yet. */
static void signed_in(GogAccount *a,int fresh){a->error=GOG_ERR_NONE;a->retries=0;a->sync_wanted=fresh||!a->part_count;a->refresh_at=np_milliseconds()+REFRESH_CHECK_S*1000u;}
static void reconnect_later(GogAccount *a){
    unsigned s=5u<<(a->retries<4?a->retries:4);if(s>RETRY_MAX_S)s=RETRY_MAX_S;++a->retries;a->retry_at=np_milliseconds()+(uint64_t)s*SECOND_MS;
}
static void session_lost(GogAccount *a){a->error=GOG_ERR_SESSION;part_set(a,NULL,0);provider_gog_artwork_clear();memset(&a->stats,0,sizeof(a->stats));a->sync=GOG_SYNC_NONE;}
static void do_logout(GogAccount *a){
    a->phase=GOG_PHASE_LOGOUT;publish(a);
    int rc=a->ops->logout(a->p);auth_diag(a);
    part_set(a,NULL,0);attach(a,np_milliseconds());memset(&a->stats,0,sizeof(a->stats));a->sync=GOG_SYNC_NONE;a->synchronized_at=0;a->sync_wanted=0;
    /* The account's library goes; covers (public images), cover choices, titles of installed games and the registry (numbers
     * of installed games, never reused) stay. */
    int error=metadata_cache_clear_provider(a->dir,PROVIDER_GOG)?(errno?errno:EIO):0;
    if(gog_catalog_clear(a->dir)&&!error)error=errno?errno:EIO;
    if(!error&&!rc&&a->ops->finish_logout(a->p))error=errno?errno:EIO;
    diag_emit(DIAG_GOG_LIBRARY,LIB_LOGOUT,error?error:rc?EIO:0);
    a->error=error||rc?GOG_ERR_STORAGE:GOG_ERR_NONE;wipe(a->owner,sizeof(a->owner));a->phase=GOG_PHASE_IDLE;
}
static void startup(GogAccount *a){
    a->phase=GOG_PHASE_RESTORE;publish(a);
    int rc=a->ops->restore(a->p);
    if(rc==1){do_logout(a);return;}   /* a logout interrupted earlier is finished first */
    if(state_of(a)!=PROVIDER_AUTH_RECONNECTING){a->phase=GOG_PHASE_IDLE;return;}
    load_cache(a);attach(a,np_milliseconds());
    (void)a->ops->reconnect(a->p);auth_diag(a);int state=state_of(a);
    if(state==PROVIDER_AUTH_SIGNED_IN)signed_in(a,0);
    else if(state==PROVIDER_AUTH_RECONNECTING){a->error=classify(trace_rc(a),state);reconnect_later(a);}
    else session_lost(a);
    a->phase=GOG_PHASE_IDLE;
}
static int login_error(GogAccount *a){
    GogProviderTrace t;provider_gog_trace(a->p,&t);
    if(t.stage==GOG_TRACE_LAN)return GOG_ERR_LAN;
    if(t.rc==GOG_AUTH_E_INPUT)return GOG_ERR_ADDRESS;
    if(t.rc==GOG_AUTH_E_REJECTED)return GOG_ERR_CODE;
    return classify(t.rc,state_of(a));
}
static void run_command(GogAccount *a,int command,char *code){
    int state=state_of(a);
    switch(command){
    case GOG_CMD_LOGIN:
        if(state==PROVIDER_AUTH_SIGNED_IN||state==PROVIDER_AUTH_RECONNECTING)break;
        a->phase=GOG_PHASE_LOGIN;a->error=GOG_ERR_NONE;publish(a);memset(&a->lan,0,sizeof(a->lan));
        if(a->ops->login_begin(a->p))a->error=login_error(a);
        auth_diag(a);lan_diag(a);a->phase=GOG_PHASE_IDLE;break;
    case GOG_CMD_CANCEL:if(state==PROVIDER_AUTH_WAITING||state==PROVIDER_AUTH_CONNECTING){a->ops->login_cancel(a->p);lan_diag(a);}break;
    case GOG_CMD_CODE:{
        if(state==PROVIDER_AUTH_SIGNED_IN||state==PROVIDER_AUTH_RECONNECTING)break;
        if(state==PROVIDER_AUTH_WAITING||state==PROVIDER_AUTH_CONNECTING){a->ops->login_cancel(a->p);lan_diag(a);}
        a->phase=GOG_PHASE_CODE;a->error=GOG_ERR_NONE;publish(a);
        int rc=provider_gog_code_login(a->p,code);auth_diag(a);
        if(!rc)signed_in(a,1);else a->error=rc==GOG_AUTH_E_INPUT?GOG_ERR_ADDRESS:rc==GOG_AUTH_E_REJECTED?GOG_ERR_CODE:classify(rc,state_of(a));
        a->phase=GOG_PHASE_IDLE;break;
    }
    case GOG_CMD_LOGOUT:do_logout(a);break;
    case GOG_CMD_SYNC:if(state==PROVIDER_AUTH_SIGNED_IN)a->sync_wanted=1;else if(state==PROVIDER_AUTH_RECONNECTING)a->retry_at=0;break;
    case GOG_CMD_CLEAR_CACHE:{
        int error=gog_catalog_clear(a->dir)?(errno?errno:EIO):0;
        if(metadata_cache_clear_provider(a->dir,PROVIDER_GOG)&&!error)error=errno?errno:EIO;
        diag_emit(DIAG_GOG_LIBRARY,LIB_CACHE_CLEARED,error);
        pthread_mutex_lock(&a->lock);a->cache_clear=error?GOG_CLEAR_FAILED:GOG_CLEAR_DONE;pthread_mutex_unlock(&a->lock);break;
    }
    default:break;
    }
}
static void tick(GogAccount *a){
    uint64_t now=np_milliseconds();int state=state_of(a);
    if(state==PROVIDER_AUTH_WAITING||state==PROVIDER_AUTH_CONNECTING){   /* LAN page: CONNECTING while a pasted code is exchanged */
        int rc=a->ops->login_poll(a->p);int next=state_of(a);lan_diag(a);
        GogProviderTrace t;provider_gog_trace(a->p,&t);
        if(next!=state)auth_diag(a);
        if(next==PROVIDER_AUTH_SIGNED_IN){signed_in(a,1);a->error=GOG_ERR_NONE;}
        else if(next==PROVIDER_AUTH_DENIED)a->error=GOG_ERR_LOCKED;
        else if(next==PROVIDER_AUTH_WAITING&&t.stage==GOG_AUTH_STAGE_CODE&&t.rc)a->error=t.rc==GOG_AUTH_E_INPUT?GOG_ERR_ADDRESS:t.rc==GOG_AUTH_E_REJECTED?GOG_ERR_CODE:classify(t.rc,next);
        else if(rc&&next!=PROVIDER_AUTH_WAITING&&next!=PROVIDER_AUTH_CONNECTING)a->error=login_error(a);
    }else if(state==PROVIDER_AUTH_RECONNECTING&&now>=a->retry_at){
        a->phase=GOG_PHASE_RESTORE;publish(a);
        (void)a->ops->reconnect(a->p);auth_diag(a);int next=state_of(a);a->phase=GOG_PHASE_IDLE;
        if(next==PROVIDER_AUTH_SIGNED_IN)signed_in(a,0);
        else if(next==PROVIDER_AUTH_RECONNECTING){a->error=classify(trace_rc(a),next);reconnect_later(a);}
        else session_lost(a);
    }else if(state==PROVIDER_AUTH_SIGNED_IN&&now>=a->refresh_at){
        a->refresh_at=now+REFRESH_CHECK_S*1000u;(void)a->ops->login_poll(a->p);int next=state_of(a);
        if(next!=state)auth_diag(a);
        if(next==PROVIDER_AUTH_RECONNECTING){a->error=classify(trace_rc(a),next);a->retries=0;reconnect_later(a);}
        else if(next==PROVIDER_AUTH_INVALID)session_lost(a);
    }
    if(a->sync_wanted&&state_of(a)==PROVIDER_AUTH_SIGNED_IN)sync_library(a);
    attach(a,np_milliseconds());
}
static void *worker(void *arg){
    GogAccount *a=arg;char code[CODE_TEXT_MAX+1];
    pthread_mutex_lock(&a->lock);
    while(!stopping(a)){
        int command=a->command,logout=a->logout_pending;a->command=0;a->logout_pending=0;memcpy(code,a->code,sizeof(code));wipe(a->code,sizeof(a->code));
        if(command||logout)atomic_store(&a->cancelled,0);
        pthread_mutex_unlock(&a->lock);
        if(!a->p)a->p=a->ops->create(&a->cancelled,a->dir);
        if(a->p&&!np_init()){
            if(!a->started){a->started=1;startup(a);}
            if(logout)run_command(a,GOG_CMD_LOGOUT,NULL);
            if(command)run_command(a,command,code);
            if(!stopping(a))tick(a);
            publish(a);
        }else if(command||logout){   /* no provider instance or network stack: the command fails visibly, never hangs */
            pthread_mutex_lock(&a->lock);
            if(!a->command&&!a->logout_pending&&(a->status.phase!=GOG_PHASE_IDLE||a->status.error!=GOG_ERR_MEMORY)){
                a->status.phase=GOG_PHASE_IDLE;a->status.error=GOG_ERR_MEMORY;++a->status.revision;}
            pthread_mutex_unlock(&a->lock);
        }
        wipe(code,sizeof(code));
        pthread_mutex_lock(&a->lock);
        if(!a->command&&!a->logout_pending&&!stopping(a)){
            struct timespec at;clock_gettime(CLOCK_REALTIME,&at);at.tv_nsec+=(long)TICK_MS*1000000L;
            if(at.tv_nsec>=1000000000L){at.tv_nsec-=1000000000L;++at.tv_sec;}
            pthread_cond_timedwait(&a->condition,&a->lock,&at);
        }
    }
    pthread_mutex_unlock(&a->lock);return NULL;
}
const char *gog_account_login_url(void){return provider_gog_login_url();}
GogAccount *gog_account_create(const char *store_dir,NetworkClient *library){
    if(!store_dir||store_dir[0]!='/'||strlen(store_dir)>=sizeof(((GogAccount *)0)->dir)){errno=EINVAL;return NULL;}
    const ProviderOps *ops=provider_gog_ops();
    if(provider_register(ops))return NULL;
    GogAccount *a=memory_calloc(1,sizeof(*a));if(!a)return NULL;
    strcpy(a->dir,store_dir);a->library=library;a->ops=ops;a->last_state=-1;
    atomic_init(&a->cancelled,0);atomic_init(&a->stopping,0);
    int rc=pthread_mutex_init(&a->lock,NULL);if(rc){memory_free(a);errno=rc;return NULL;}
    if((rc=pthread_cond_init(&a->condition,NULL))){pthread_mutex_destroy(&a->lock);memory_free(a);errno=rc;return NULL;}
    pthread_attr_t attributes;rc=pthread_attr_init(&attributes);
    if(!rc){rc=pthread_attr_setstacksize(&attributes,512*1024);if(!rc)rc=pthread_create(&a->thread,&attributes,worker,a);pthread_attr_destroy(&attributes);}
    if(rc){pthread_cond_destroy(&a->condition);pthread_mutex_destroy(&a->lock);memory_free(a);errno=rc;return NULL;}
    return a;
}
int gog_account_command(GogAccount *a,int command,const char *text){
    if(!a||command<GOG_CMD_LOGIN||command>GOG_CMD_CLEAR_CACHE||(command==GOG_CMD_CODE&&(!text||strlen(text)>CODE_TEXT_MAX))){errno=EINVAL;return -1;}
    pthread_mutex_lock(&a->lock);
    if(a->logout_pending&&(command==GOG_CMD_SYNC||command==GOG_CMD_CANCEL||command==GOG_CMD_LOGOUT)){pthread_mutex_unlock(&a->lock);return 0;}
    wipe(a->code,sizeof(a->code));
    if(command==GOG_CMD_CLEAR_CACHE)a->cache_clear=GOG_CLEAR_RUNNING;
    if(command==GOG_CMD_LOGOUT){a->logout_pending=1;a->command=0;}
    else{if(command==GOG_CMD_CODE)memcpy(a->code,text,strlen(text));a->command=command;}
    if(command==GOG_CMD_CANCEL||command==GOG_CMD_LOGOUT||command==GOG_CMD_LOGIN||command==GOG_CMD_CODE)atomic_store(&a->cancelled,1);
    int phase=command==GOG_CMD_LOGOUT?GOG_PHASE_LOGOUT:a->logout_pending?0:command==GOG_CMD_LOGIN?GOG_PHASE_LOGIN:command==GOG_CMD_CODE?GOG_PHASE_CODE:0;
    if(phase){a->status.phase=phase;++a->status.revision;}
    pthread_cond_signal(&a->condition);pthread_mutex_unlock(&a->lock);return 0;
}
int gog_account_session(GogAccount *a,GogToken *out){
    if(!out){errno=EINVAL;return -1;}gog_token_wipe(out);if(!a){errno=EINVAL;return -1;}
    pthread_mutex_lock(&a->lock);int ok=a->session_valid&&!atomic_load(&a->stopping);
    if(ok&&(!a->session.expires_at||a->session.expires_at<(int64_t)time(NULL)+60))ok=0;   /* the worker refreshes 5 min before expiry */
    if(ok)*out=a->session;pthread_mutex_unlock(&a->lock);
    if(!ok){errno=ENOTCONN;return -1;}return 0;
}
int gog_account_ready(GogAccount *a){   /* the same rule as gog_account_session, without copying the secret */
    if(!a)return 0;pthread_mutex_lock(&a->lock);
    int r=a->session_valid&&!atomic_load(&a->stopping)&&a->session.expires_at&&a->session.expires_at>=(int64_t)time(NULL)+60;
    pthread_mutex_unlock(&a->lock);return r;
}
const char *gog_account_facts_dir(GogAccount *a){return a?a->dir:NULL;}
int gog_account_known(GogAccount *a){
    if(!a)return 0;pthread_mutex_lock(&a->lock);int s=a->status.state;pthread_mutex_unlock(&a->lock);
    return s==PROVIDER_AUTH_SIGNED_IN||s==PROVIDER_AUTH_RECONNECTING;
}
int gog_account_cache_clear_state(GogAccount *a){if(!a)return GOG_CLEAR_NONE;pthread_mutex_lock(&a->lock);int s=a->cache_clear;pthread_mutex_unlock(&a->lock);return s;}
void gog_account_status(GogAccount *a,GogAccountStatus *out){
    if(!out)return;memset(out,0,sizeof(*out));if(!a)return;
    pthread_mutex_lock(&a->lock);*out=a->status;pthread_mutex_unlock(&a->lock);
    if(out->sync==GOG_SYNC_LOADING){unsigned st,d,t;gog_library_progress(&st,&d,&t);out->sync_step=st;out->sync_done=d;out->sync_total=t;}
}
void gog_account_destroy(GogAccount *a){
    if(!a)return;
    pthread_mutex_lock(&a->lock);atomic_store(&a->stopping,1);atomic_store(&a->cancelled,1);pthread_cond_signal(&a->condition);pthread_mutex_unlock(&a->lock);
    pthread_join(a->thread,NULL);
    if(a->p)a->ops->destroy(a->p);
    part_free(a);provider_gog_artwork_clear();gog_token_wipe(&a->session);gog_token_wipe(&a->scratch);
    pthread_cond_destroy(&a->condition);pthread_mutex_destroy(&a->lock);wipe(a,sizeof(*a));memory_free(a);
}
