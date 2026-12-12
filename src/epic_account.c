/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(epic): Epic account worker thread owning the provider, tokens and caches | Wątek konta Epic: właściciel dostawcy, tokenów i pamięci podręcznych */
/* Epic Games account worker (docs/EPIC_ACCOUNT.md). The worker alone touches the provider instance, the token store
 * and the Epic caches; the UI thread only queues commands and copies the status. */
#include "epic_account.h"
#include "provider_epic.h"
#include "epic_auth.h"
#include "epic_library.h"
#include "metadata_cache.h"
#include "cover_cache.h"
#include "library_merge.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "diagnostics.h"
#include "steam_transport.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef EPIC_AUTH_TEST
#define SECOND_MS ((uint64_t)epic_test_second_ms)
#else
#define SECOND_MS 1000u
#endif
#define TICK_MS 100u
#define REFRESH_CHECK_S 30u          /* signed in: access token checked (refreshed 5 min before expiry) */
#define LOCALE_CHECK_S 30u           /* signed in: catalog language checked against the app language (docs/GAME_DESCRIPTIONS.md) */
#define RETRY_MAX_S 60u              /* reconnect backoff 5, 10, 20, 40, 60 s */
#define CODE_TEXT_MAX 256u
/* SHA-256 of "ps5steam-epic-library/1": identity of this adapter in metadata-epic.bin; not a credential. */
const char epic_account_cache_binding[65]="b6c1b207a5a8b389aa215d8d656d771a37591bbd350b85a54f62f49b13fa959a";
/* epic.library result codes. */
enum {LIB_SYNC_START=1,LIB_SYNC_OK=2,LIB_SYNC_FAILED=3,LIB_CACHE_LOADED=4,LIB_CACHE_MISS=5,LIB_ATTACHED=6,LIB_ATTACH_FAILED=7,
      LIB_UNSUPPORTED=8,LIB_DROPPED=9,LIB_LOGOUT=10,LIB_CACHE_SAVE=11,LIB_NO_METADATA=12,LIB_FACTS_FAILED=13,LIB_CACHE_CLEARED=14};
struct EpicAccount {
    pthread_t thread;pthread_mutex_t lock;pthread_cond_t condition;
    atomic_int cancelled,stopping;
    NetworkClient *library;char dir[1024];
    const ProviderOps *ops;Provider *p;              /* worker only */
    int command;char code[CODE_TEXT_MAX+1];          /* queued command (under lock) */
    int logout_pending;                              /* queued logout (under lock): never replaced by a later command */
    int cache_clear;                                 /* EPIC_CLEAR_* of the last EPIC_CMD_CLEAR_CACHE (under lock) */
    int playtime_wanted;                             /* B3: report the sessions after a game once signed in (under lock) */
    /* worker state */
    int started,sync_wanted,attach_dirty;unsigned retries;uint64_t retry_at,refresh_at,attach_at;
    uint64_t locale_check_at;char locale_synced[8];   /* catalog language (2026-11-02): the locale a sync was last started for */
    ContractApp *part;uint32_t part_count;char owner[PROVIDER_OWNER_MAX];
    int last_state,phase,error,sync;uint64_t synchronized_at;EpicLibraryStats stats;uint32_t attached;
    EpicAccountStatus status;                        /* published copy (under lock) */
    EpicSession session;int session_valid;           /* signed-in session copy for other threads (under lock; secret) */
    EpicSession scratch;                             /* worker: next copy */
    NetworkStatus net;                               /* worker: last copy of the library client's status */
};
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static int stopping(EpicAccount *a){return atomic_load(&a->stopping);}
static void part_free(EpicAccount *a){if(a->part){wipe(a->part,(size_t)(a->part_count?a->part_count:1)*sizeof(*a->part));memory_free(a->part);}a->part=NULL;a->part_count=0;}
static int classify(int rc,int state){
    if(!rc||rc==STEAM_IO_CANCELLED)return EPIC_ERR_NONE;   /* the player's cancel (or a logout stopping a request) is no failure */
    if(state==PROVIDER_AUTH_INVALID||rc==EPIC_AUTH_E_REJECTED||rc==EPIC_E_AUTH)return EPIC_ERR_SESSION;
    if(rc==STEAM_IO_CERTIFICATE)return EPIC_ERR_CERTIFICATE;
    if(rc==STEAM_IO_ERROR||rc==STEAM_IO_TIMEOUT||rc==STEAM_IO_DNS)return EPIC_ERR_NETWORK;
    if(rc==STEAM_IO_LIMIT)return EPIC_ERR_MEMORY;
    if(rc==EPIC_AUTH_E_SERVER||rc==EPIC_AUTH_E_THROTTLED||rc==EPIC_E_SERVER||rc==EPIC_E_THROTTLED)return EPIC_ERR_SERVICE;
    if(rc==EPIC_AUTH_E_CORRECTIVE)return EPIC_ERR_CORRECTIVE;
    if(rc==EPIC_AUTH_E_STORE)return EPIC_ERR_STORAGE;
    return EPIC_ERR_SERVICE;
}
/* Status copy for the UI; epic.state on every state change. */
static void publish(EpicAccount *a){
    ProviderStatus st;a->ops->status(a->p,&st);
    EpicAccountStatus s;memset(&s,0,sizeof(s));
    s.state=st.state;s.storage=st.storage;s.expires_at=st.expires_at;s.phase=a->phase;s.error=a->error;s.sync=a->sync;
    s.synchronized_at=a->synchronized_at;s.games=a->stats.games;s.dlc=a->stats.dlc;s.unsupported=a->stats.unsupported;s.dropped=a->stats.dropped;
    s.attached=a->attached;
    memcpy(s.qr,st.qr,sizeof(s.qr));memcpy(s.user_code,st.user_code,sizeof(s.user_code));
    provider_epic_display_name(a->p,s.display_name,sizeof(s.display_name));
    if(st.state!=a->last_state){a->last_state=st.state;diag_emit(DIAG_EPIC_STATE,st.state,st.storage);}
    wipe(&st,sizeof(st));
    int valid=!provider_epic_session(a->p,&a->scratch);
    pthread_mutex_lock(&a->lock);
    if(valid){if(!a->session_valid||memcmp(&a->session,&a->scratch,sizeof(a->session)))a->session=a->scratch;}else if(a->session_valid)epic_session_wipe(&a->session);
    a->session_valid=valid;
    if(a->command||a->logout_pending)s.phase=a->status.phase;   /* a queued command keeps the phase the UI was promised */
    s.revision=a->status.revision;if(memcmp(&s,&a->status,sizeof(s))){s.revision=a->status.revision+1;a->status=s;}
    pthread_mutex_unlock(&a->lock);wipe(&s,sizeof(s));epic_session_wipe(&a->scratch);
}
static void auth_diag(EpicAccount *a){
    EpicProviderTrace t;provider_epic_trace(a->p,&t);
    if(t.stage>=1&&t.stage<=9){diag_emit(DIAG_EPIC_AUTH,t.stage,t.rc<-100?-100:t.rc);if(t.rc<0&&t.http>=100&&t.http<=599)diag_emit(DIAG_EPIC_AUTH,100+t.stage,t.http);}
    else if(t.stage>=EPIC_TRACE_LIBRARY&&t.stage<=EPIC_TRACE_TOKEN&&t.rc)diag_emit(DIAG_EPIC_LIBRARY,t.stage,t.rc<-100?-100:t.rc>20000?20000:t.rc);
}
static int trace_rc(EpicAccount *a){EpicProviderTrace t;provider_epic_trace(a->p,&t);return t.rc;}
static int state_of(EpicAccount *a){ProviderStatus st;a->ops->status(a->p,&st);int s=st.state;wipe(&st,sizeof(st));return s;}
static void owner_of(EpicAccount *a,char out[PROVIDER_OWNER_MAX]){ProviderStatus st;a->ops->status(a->p,&st);memcpy(out,st.owner,PROVIDER_OWNER_MAX);wipe(&st,sizeof(st));}

/* ---- aggregated library ---- */
/* Hands a copy of the part to the NetworkClient when the library lacks it or the part changed - with or without a Steam
 * account (item 15: the part alone becomes the library; Steam's sign-out keeps it). EAGAIN (only while a Steam part
 * whose account is not known is still there) is retried on later ticks. */
static void attach(EpicAccount *a,uint64_t now){
    if(!a->library||now<a->attach_at||(!a->part_count&&!a->attach_dirty))return;
    NetworkStatus *ns=&a->net;network_status(a->library,ns);
    int ready=!(ns->catalog&&ns->licenses_state==2&&(ns->library_providers&(1u<<PROVIDER_STEAM))&&!network_steam_known(ns)),
        present=(ns->library_parts>>PROVIDER_EPIC)&1u;
    wipe(ns,sizeof(*ns));
    if(!ready){if(!present)a->attached=0;return;}
    if(a->part_count){
        if(!a->attach_dirty&&present)return;
        ContractApp *copy=memory_alloc((size_t)a->part_count*sizeof(*copy));
        if(!copy){a->attach_at=now+5000;diag_emit(DIAG_EPIC_LIBRARY,LIB_ATTACH_FAILED,ENOMEM);return;}
        memcpy(copy,a->part,(size_t)a->part_count*sizeof(*copy));
        if(!network_catalog_attach(a->library,PROVIDER_EPIC,copy,a->part_count)){a->attach_dirty=0;a->attached=a->part_count;diag_emit(DIAG_EPIC_LIBRARY,LIB_ATTACHED,(int)a->part_count);}
        else if(errno!=EAGAIN){a->attach_at=now+5000;diag_emit(DIAG_EPIC_LIBRARY,LIB_ATTACH_FAILED,errno);}
    }else if(present||a->attach_dirty){
        if(!network_catalog_attach(a->library,PROVIDER_EPIC,NULL,0)||errno!=EAGAIN){a->attach_dirty=0;a->attached=0;}
    }
}
/* New part (sync or cache): owned by the account, attached on the next tick. */
static void part_set(EpicAccount *a,ContractApp *apps,uint32_t count){part_free(a);a->part=apps;a->part_count=apps?count:0;a->attach_dirty=1;a->attach_at=0;}
static void load_cache(EpicAccount *a){
    owner_of(a,a->owner);if(!a->owner[0])return;
    MetadataSnapshot snap;memset(&snap,0,sizeof(snap));
    int rc=metadata_cache_load_provider(a->dir,PROVIDER_EPIC,a->owner,epic_account_cache_binding,&snap);
    if(!rc&&!provider_epic_artwork_seed(a->dir,a->owner,snap.apps,snap.count)){
        diag_emit(DIAG_EPIC_LIBRARY,LIB_CACHE_LOADED,(int)snap.count);
        a->stats.games=snap.counts[0];a->stats.dlc=snap.counts[1];
        for(uint32_t i=0;i<snap.count;++i)a->stats.unsupported+=!strcmp(snap.apps[i].source_type,EPIC_SOURCE_THIRD_PARTY);
        part_set(a,snap.apps,snap.count);snap.apps=NULL;
    }else{
        if(rc==2)(void)metadata_cache_clear_provider(a->dir,PROVIDER_EPIC);   /* another account's or adapter's file */
        diag_emit(DIAG_EPIC_LIBRARY,LIB_CACHE_MISS,rc<0?(errno?errno:EIO):rc);
    }
    metadata_cache_release(&snap);
}
static void sync_library(EpicAccount *a){
    a->phase=EPIC_PHASE_SYNC;a->sync=EPIC_SYNC_LOADING;publish(a);diag_emit(DIAG_EPIC_LIBRARY,LIB_SYNC_START,0);
    MetadataSnapshot snap;memset(&snap,0,sizeof(snap));int rc=a->ops->library(a->p,&snap);auth_diag(a);
    int state=state_of(a);
    if(!rc){
        owner_of(a,a->owner);
        if(a->owner[0]&&metadata_cache_save_provider(a->dir,PROVIDER_EPIC,a->owner,epic_account_cache_binding,&snap))diag_emit(DIAG_EPIC_LIBRARY,LIB_CACHE_SAVE,errno?errno:EIO);
        provider_epic_library_stats(a->p,&a->stats);
        diag_emit(DIAG_EPIC_LIBRARY,LIB_SYNC_OK,(int)snap.count);
        if(a->stats.unsupported)diag_emit(DIAG_EPIC_LIBRARY,LIB_UNSUPPORTED,(int)a->stats.unsupported);
        if(a->stats.dropped)diag_emit(DIAG_EPIC_LIBRARY,LIB_DROPPED,(int)(a->stats.dropped>20000?20000:a->stats.dropped));
        if(a->stats.no_metadata)diag_emit(DIAG_EPIC_LIBRARY,LIB_NO_METADATA,(int)a->stats.no_metadata);
        if(a->stats.facts_failed)diag_emit(DIAG_EPIC_LIBRARY,LIB_FACTS_FAILED,0);
        part_set(a,snap.apps,snap.count);snap.apps=NULL;
        a->sync=EPIC_SYNC_READY;a->synchronized_at=(uint64_t)time(NULL);a->error=EPIC_ERR_NONE;a->sync_wanted=0;
    }else{
        int t=trace_rc(a);diag_emit(DIAG_EPIC_LIBRARY,LIB_SYNC_FAILED,rc<-100?-100:rc);
        a->sync=EPIC_SYNC_FAILED;a->error=classify(t?t:rc,state);
        EpicProviderTrace tr;provider_epic_trace(a->p,&tr);if(tr.stage==EPIC_TRACE_REGISTRY)a->error=EPIC_ERR_STORAGE;
        else if(tr.stage==EPIC_TRACE_LIBRARY&&(t==EPIC_E_RESPONSE||t==EPIC_E_PAGING))a->error=EPIC_ERR_LIBRARY;
        /* Network trouble: the session waits for the reconnect and syncs then; anything else waits for the player. */
        a->sync_wanted=state==PROVIDER_AUTH_RECONNECTING&&rc!=STEAM_IO_CANCELLED;
        if(rc==STEAM_IO_CANCELLED)a->sync=EPIC_SYNC_NONE;
        if(state==PROVIDER_AUTH_INVALID){part_set(a,NULL,0);provider_epic_artwork_clear();}
    }
    metadata_cache_release(&snap);a->phase=EPIC_PHASE_IDLE;
}
/* fresh: a new login (QR/code) syncs the library; a restored session keeps the cached library until the player syncs
 * ("Synchronizuj bibliotekę"; the player's decision 2026-10-26), unless there is no cache yet. */
static void signed_in(EpicAccount *a,int fresh){a->error=EPIC_ERR_NONE;a->retries=0;a->sync_wanted=fresh||!a->part_count;a->refresh_at=np_milliseconds()+REFRESH_CHECK_S*1000u;}
static void reconnect_later(EpicAccount *a){
    unsigned s=5u<<(a->retries<4?a->retries:4);if(s>RETRY_MAX_S)s=RETRY_MAX_S;++a->retries;a->retry_at=np_milliseconds()+(uint64_t)s*SECOND_MS;
}
/* A session that can no longer be refreshed: the library leaves the aggregated view (files stay for the next login of
 * the same account; logout removes them). */
static void session_lost(EpicAccount *a){a->error=EPIC_ERR_SESSION;part_set(a,NULL,0);provider_epic_artwork_clear();memset(&a->stats,0,sizeof(a->stats));a->sync=EPIC_SYNC_NONE;}
static void do_logout(EpicAccount *a){
    pthread_mutex_lock(&a->lock);a->playtime_wanted=0;pthread_mutex_unlock(&a->lock);   /* B3: another account's sessions are not ours */
    a->phase=EPIC_PHASE_LOGOUT;publish(a);
    int rc=a->ops->logout(a->p);auth_diag(a);
    part_set(a,NULL,0);attach(a,np_milliseconds());memset(&a->stats,0,sizeof(a->stats));a->sync=EPIC_SYNC_NONE;a->synchronized_at=0;a->sync_wanted=0;
    /* The account's library goes; covers (public images, docs/GAME_COVERS.md "Okładki na dysku"), cover choices (the
     * player's decision) and the titles of installed games (titles.bin) stay. */
    int error=metadata_cache_clear_provider(a->dir,PROVIDER_EPIC)?(errno?errno:EIO):0;
    if(epic_games_save(a->dir,NULL,0)&&!error)error=errno?errno:EIO;   /* install/launch facts of this account */
    if(epic_catalog_cache_clear(a->dir)&&!error)error=errno?errno:EIO;  /* the account's catalog answers (titles of its games) */
    if(!error&&!rc&&a->ops->finish_logout(a->p))error=errno?errno:EIO;
    diag_emit(DIAG_EPIC_LIBRARY,LIB_LOGOUT,error?error:rc?EIO:0);
    a->error=error||rc?EPIC_ERR_STORAGE:EPIC_ERR_NONE;wipe(a->owner,sizeof(a->owner));a->phase=EPIC_PHASE_IDLE;
}
static void startup(EpicAccount *a){
    a->phase=EPIC_PHASE_RESTORE;publish(a);
    int rc=a->ops->restore(a->p);
    if(rc==1){do_logout(a);return;}   /* a logout interrupted earlier is finished first */
    if(state_of(a)!=PROVIDER_AUTH_RECONNECTING){a->phase=EPIC_PHASE_IDLE;return;}
    load_cache(a);attach(a,np_milliseconds());
    rc=a->ops->reconnect(a->p);auth_diag(a);int state=state_of(a);
    if(state==PROVIDER_AUTH_SIGNED_IN)signed_in(a,0);
    else if(state==PROVIDER_AUTH_RECONNECTING){a->error=classify(trace_rc(a),state);reconnect_later(a);}
    else session_lost(a);
    (void)rc;a->phase=EPIC_PHASE_IDLE;
}
static void run_command(EpicAccount *a,int command,char *code){
    int state=state_of(a);
    switch(command){
    case EPIC_CMD_LOGIN:
        if(state==PROVIDER_AUTH_SIGNED_IN||state==PROVIDER_AUTH_RECONNECTING)break;
        a->phase=EPIC_PHASE_LOGIN;a->error=EPIC_ERR_NONE;publish(a);
        if(a->ops->login_begin(a->p))a->error=classify(trace_rc(a),state_of(a));
        auth_diag(a);a->phase=EPIC_PHASE_IDLE;break;
    case EPIC_CMD_CANCEL:if(state==PROVIDER_AUTH_WAITING||state==PROVIDER_AUTH_CONNECTING)a->ops->login_cancel(a->p);break;
    case EPIC_CMD_CODE:{
        if(state==PROVIDER_AUTH_SIGNED_IN||state==PROVIDER_AUTH_RECONNECTING)break;
        if(state==PROVIDER_AUTH_WAITING)a->ops->login_cancel(a->p);
        a->phase=EPIC_PHASE_CODE;a->error=EPIC_ERR_NONE;publish(a);
        int rc=provider_epic_code_login(a->p,code);auth_diag(a);
        if(!rc)signed_in(a,1);else a->error=rc==EPIC_AUTH_E_INPUT||rc==EPIC_AUTH_E_REJECTED?EPIC_ERR_CODE:classify(rc,state_of(a));
        a->phase=EPIC_PHASE_IDLE;break;
    }
    case EPIC_CMD_LOGOUT:do_logout(a);break;
    case EPIC_CMD_SYNC:if(state==PROVIDER_AUTH_SIGNED_IN)a->sync_wanted=1;else if(state==PROVIDER_AUTH_RECONNECTING)a->retry_at=0;break;
    case EPIC_CMD_CLEAR_CACHE:{
        /* "Wyczyść cache": the Epic caches rebuilt by a sync (catalog answers, cover URLs, the library file); the library in
         * RAM stays attached, the session and the install/launch facts stay. A start without the library file syncs. */
        int error=epic_catalog_cache_clear(a->dir)?(errno?errno:EIO):0;
        if(provider_epic_artwork_forget(a->dir)&&!error)error=errno?errno:EIO;
        if(metadata_cache_clear_provider(a->dir,PROVIDER_EPIC)&&!error)error=errno?errno:EIO;
        diag_emit(DIAG_EPIC_LIBRARY,LIB_CACHE_CLEARED,error);
        pthread_mutex_lock(&a->lock);a->cache_clear=error?EPIC_CLEAR_FAILED:EPIC_CLEAR_DONE;pthread_mutex_unlock(&a->lock);break;
    }
    default:break;
    }
}
/* B3 (docs/PLAYTIME.md "Czas gry po sesji"): the queued play sessions go out with the signed-in session (also with Epic
 * Cloud off); a changed total refreshes the attached Epic part. The hook serializes with the Cloud thread's report. */
static _Atomic(EpicAfterSession) after_session;
void epic_account_set_playtime_hook(EpicAfterSession hook){atomic_store(&after_session,hook);}
static void playtime_report(EpicAccount *a){
    pthread_mutex_lock(&a->lock);int wanted=a->playtime_wanted;a->playtime_wanted=0;pthread_mutex_unlock(&a->lock);
    EpicAfterSession hook=atomic_load(&after_session);if(!wanted||!hook)return;
    EpicSession *s=memory_alloc(sizeof(*s));if(!s)return;
    if(!provider_epic_session(a->p,s)){int rc=hook(a->dir,s->access_token,s->account_id,&a->cancelled);if(rc==1&&a->library)(void)network_catalog_playtime_refresh(a->library);}
    epic_session_wipe(s);memory_free(s);
}
static void tick(EpicAccount *a){
    uint64_t now=np_milliseconds();int state=state_of(a);
    if(state==PROVIDER_AUTH_WAITING){
        int rc=a->ops->login_poll(a->p);int next=state_of(a);
        if(next!=state)auth_diag(a);
        if(next==PROVIDER_AUTH_SIGNED_IN){signed_in(a,1);diag_emit(DIAG_EPIC_AUTH,EPIC_AUTH_STAGE_LAUNCHER,0);}
        else if(rc&&next!=PROVIDER_AUTH_WAITING)a->error=classify(trace_rc(a),next);
    }else if(state==PROVIDER_AUTH_RECONNECTING&&now>=a->retry_at){
        a->phase=EPIC_PHASE_RESTORE;publish(a);
        (void)a->ops->reconnect(a->p);auth_diag(a);int next=state_of(a);a->phase=EPIC_PHASE_IDLE;
        if(next==PROVIDER_AUTH_SIGNED_IN)signed_in(a,0);
        else if(next==PROVIDER_AUTH_RECONNECTING){a->error=classify(trace_rc(a),next);reconnect_later(a);}
        else session_lost(a);
    }else if(state==PROVIDER_AUTH_SIGNED_IN&&now>=a->refresh_at){
        a->refresh_at=now+REFRESH_CHECK_S*1000u;(void)a->ops->login_poll(a->p);int next=state_of(a);
        if(next!=state)auth_diag(a);
        if(next==PROVIDER_AUTH_RECONNECTING){a->error=classify(trace_rc(a),next);a->retries=0;reconnect_later(a);}
        else if(next==PROVIDER_AUTH_INVALID)session_lost(a);
    }
    /* Catalog language (docs/GAME_DESCRIPTIONS.md): a cached catalog in another language than the app's is synced again once
     * per language (its titles and descriptions come from the sync), checked every LOCALE_CHECK_S while signed in. */
    if(!a->sync_wanted&&state_of(a)==PROVIDER_AUTH_SIGNED_IN&&now>=a->locale_check_at){
        a->locale_check_at=now+LOCALE_CHECK_S*SECOND_MS;char cached[8];const char *want=provider_epic_locale();
        if(!epic_catalog_cache_locale(a->dir,cached,sizeof(cached))&&strcmp(cached,want)&&strcmp(a->locale_synced,want)){
            snprintf(a->locale_synced,sizeof(a->locale_synced),"%s",want);a->sync_wanted=1;}}
    if(a->sync_wanted&&state_of(a)==PROVIDER_AUTH_SIGNED_IN)sync_library(a);
    attach(a,np_milliseconds());
    if(state_of(a)==PROVIDER_AUTH_SIGNED_IN)playtime_report(a);   /* B3: after the attach, so the refresh finds the part */
}
static void *worker(void *arg){
    EpicAccount *a=arg;char code[CODE_TEXT_MAX+1];
    pthread_mutex_lock(&a->lock);
    while(!stopping(a)){
        int command=a->command,logout=a->logout_pending;a->command=0;a->logout_pending=0;memcpy(code,a->code,sizeof(code));wipe(a->code,sizeof(a->code));
        /* A cancel/logout raised the flag to stop the request in flight; it is lowered under the lock together with taking
         * the commands, so a command queued after this point still cancels whatever runs next. */
        if(command||logout)atomic_store(&a->cancelled,0);
        pthread_mutex_unlock(&a->lock);
        if(!a->p)a->p=a->ops->create(&a->cancelled,a->dir);
        if(a->p&&!np_init()){
            if(!a->started){a->started=1;startup(a);}
            if(logout)run_command(a,EPIC_CMD_LOGOUT,NULL);
            if(command)run_command(a,command,code);
            if(!stopping(a))tick(a);
            publish(a);
        }else if(command||logout){   /* no provider instance or network stack: the command fails visibly, never hangs */
            pthread_mutex_lock(&a->lock);
            if(!a->command&&!a->logout_pending&&(a->status.phase!=EPIC_PHASE_IDLE||a->status.error!=EPIC_ERR_MEMORY)){
                a->status.phase=EPIC_PHASE_IDLE;a->status.error=EPIC_ERR_MEMORY;++a->status.revision;}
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
const char *epic_account_code_url(void){return epic_auth_code_url();}
EpicAccount *epic_account_create(const char *store_dir,NetworkClient *library){
    if(!store_dir||store_dir[0]!='/'||strlen(store_dir)>=sizeof(((EpicAccount *)0)->dir)){errno=EINVAL;return NULL;}
    const ProviderOps *ops=provider_epic_ops();
    if(provider_register(ops))return NULL;
    EpicAccount *a=memory_calloc(1,sizeof(*a));if(!a)return NULL;
    strcpy(a->dir,store_dir);a->library=library;a->ops=ops;a->last_state=-1;
    atomic_init(&a->cancelled,0);atomic_init(&a->stopping,0);
    int rc=pthread_mutex_init(&a->lock,NULL);if(rc){memory_free(a);errno=rc;return NULL;}
    if((rc=pthread_cond_init(&a->condition,NULL))){pthread_mutex_destroy(&a->lock);memory_free(a);errno=rc;return NULL;}
    pthread_attr_t attributes;rc=pthread_attr_init(&attributes);
    if(!rc){rc=pthread_attr_setstacksize(&attributes,512*1024);if(!rc)rc=pthread_create(&a->thread,&attributes,worker,a);pthread_attr_destroy(&attributes);}
    if(rc){pthread_cond_destroy(&a->condition);pthread_mutex_destroy(&a->lock);memory_free(a);errno=rc;return NULL;}
    return a;
}
int epic_account_command(EpicAccount *a,int command,const char *text){
    if(!a||command<EPIC_CMD_LOGIN||command>EPIC_CMD_CLEAR_CACHE||(command==EPIC_CMD_CODE&&(!text||strlen(text)>CODE_TEXT_MAX))){errno=EINVAL;return -1;}
    pthread_mutex_lock(&a->lock);
    /* A confirmed logout is never lost: it supersedes what was queued before it, a later sync/cancel is moot, and a later
     * login runs after it. */
    if(a->logout_pending&&(command==EPIC_CMD_SYNC||command==EPIC_CMD_CANCEL||command==EPIC_CMD_LOGOUT)){pthread_mutex_unlock(&a->lock);return 0;}
    wipe(a->code,sizeof(a->code));
    if(command==EPIC_CMD_CLEAR_CACHE)a->cache_clear=EPIC_CLEAR_RUNNING;
    if(command==EPIC_CMD_LOGOUT){a->logout_pending=1;a->command=0;}
    else{if(command==EPIC_CMD_CODE)memcpy(a->code,text,strlen(text));a->command=command;}
    if(command==EPIC_CMD_CANCEL||command==EPIC_CMD_LOGOUT||command==EPIC_CMD_LOGIN||command==EPIC_CMD_CODE)atomic_store(&a->cancelled,1);
    /* What the UI shows until the worker answers (a queued logout stays shown). */
    int phase=command==EPIC_CMD_LOGOUT?EPIC_PHASE_LOGOUT:a->logout_pending?0:command==EPIC_CMD_LOGIN?EPIC_PHASE_LOGIN:command==EPIC_CMD_CODE?EPIC_PHASE_CODE:0;
    if(phase){a->status.phase=phase;++a->status.revision;}
    pthread_cond_signal(&a->condition);pthread_mutex_unlock(&a->lock);return 0;
}
int epic_account_session(EpicAccount *a,EpicSession *out){
    if(!out){errno=EINVAL;return -1;}epic_session_wipe(out);if(!a){errno=EINVAL;return -1;}
    pthread_mutex_lock(&a->lock);int ok=a->session_valid&&!atomic_load(&a->stopping);
    /* A copy close to expiry is not handed out: the worker refreshes the token 5 min before it (REFRESH_CHECK_S). */
    if(ok&&a->session.expires_at&&a->session.expires_at<(int64_t)time(NULL)+60)ok=0;
    if(ok)*out=a->session;pthread_mutex_unlock(&a->lock);
    if(!ok){errno=ENOTCONN;return -1;}return 0;
}
/* Instance-free helpers for the launch (any worker thread): the launcher token of a session copy as an EpicToken. */
static EpicToken *session_token(const EpicSession *s){
    if(!s||!s->access_token[0])return NULL;EpicToken *t=memory_calloc(1,sizeof(*t));if(!t)return NULL;
    snprintf(t->access_token,sizeof(t->access_token),"%s",s->access_token);snprintf(t->account_id,sizeof(t->account_id),"%s",s->account_id);
    t->client=EPIC_CLIENT_LAUNCHER;return t;
}
int epic_account_exchange(const EpicSession *s,char *code,size_t capacity,atomic_int *cancel){
    if(!code||!capacity){errno=EINVAL;return -1;}code[0]=0;
    EpicToken *t=session_token(s);if(!t){errno=ENOMEM;return -1;}
    EpicAuthCall c;memset(&c,0,sizeof(c));c.cancelled=cancel;char got[EPIC_EXCHANGE_CODE_MAX+1];
    int rc=epic_auth_exchange_code(&c,t,got);epic_token_wipe(t);memory_free(t);
    diag_emit(DIAG_EPIC_AUTH,EPIC_AUTH_STAGE_EXCHANGE,rc<-100?-100:rc);
    if(!rc&&strlen(got)<capacity)memcpy(code,got,strlen(got)+1);else rc=rc?rc:-1;
    wipe(got,sizeof(got));return rc?-1:0;
}
int epic_account_ownership(const EpicSession *s,const char *ns,const char *catalog,unsigned char **token,size_t *size,atomic_int *cancel){
    EpicToken *t=session_token(s);if(!t){errno=ENOMEM;return -1;}
    EpicAuthCall c;memset(&c,0,sizeof(c));c.cancelled=cancel;
    int rc=epic_auth_ownership_token(&c,t,ns,catalog,token,size);epic_token_wipe(t);memory_free(t);
    diag_emit(DIAG_EPIC_AUTH,EPIC_AUTH_STAGE_OWNERSHIP,rc<-100?-100:rc);
    return rc?-1:0;
}
void epic_account_playtime_after_session(EpicAccount *a){
    if(!a)return;pthread_mutex_lock(&a->lock);a->playtime_wanted=1;pthread_cond_signal(&a->condition);pthread_mutex_unlock(&a->lock);}
int epic_account_known(EpicAccount *a){
    if(!a)return 0;pthread_mutex_lock(&a->lock);int s=a->status.state;pthread_mutex_unlock(&a->lock);
    return s==PROVIDER_AUTH_SIGNED_IN||s==PROVIDER_AUTH_RECONNECTING;
}
int epic_account_cache_clear_state(EpicAccount *a){if(!a)return EPIC_CLEAR_NONE;pthread_mutex_lock(&a->lock);int s=a->cache_clear;pthread_mutex_unlock(&a->lock);return s;}
int epic_account_ready(EpicAccount *a){if(!a)return 0;pthread_mutex_lock(&a->lock);int r=a->session_valid;pthread_mutex_unlock(&a->lock);return r;}
void epic_account_status(EpicAccount *a,EpicAccountStatus *out){
    if(!out)return;memset(out,0,sizeof(*out));if(!a)return;
    pthread_mutex_lock(&a->lock);*out=a->status;pthread_mutex_unlock(&a->lock);
    if(out->sync==EPIC_SYNC_LOADING){unsigned st,d,t;epic_library_progress(&st,&d,&t);out->sync_step=st;out->sync_done=d;out->sync_total=t;}
}
void epic_account_destroy(EpicAccount *a){
    if(!a)return;
    pthread_mutex_lock(&a->lock);atomic_store(&a->stopping,1);atomic_store(&a->cancelled,1);pthread_cond_signal(&a->condition);pthread_mutex_unlock(&a->lock);
    pthread_join(a->thread,NULL);
    if(a->p)a->ops->destroy(a->p);
    part_free(a);provider_epic_artwork_clear();epic_session_wipe(&a->session);epic_session_wipe(&a->scratch);
    pthread_cond_destroy(&a->condition);pthread_mutex_destroy(&a->lock);wipe(a,sizeof(*a));memory_free(a);
}
