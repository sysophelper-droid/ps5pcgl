/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): UI to backend adapter and worker threads (catalog, covers, accounts) | Adapter UI do backendu i wątki robocze (katalog, okładki, konta) */
#include "network_client.h"
#include "library_index.h"
#include "library_merge.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "diagnostics.h"
#include "network_config.h"
#include "contract.h"
#include "pairing_store.h"
#include "settings_store.h"
#include "app_paths.h"
#include "cover_choice.h"
#if PS5PCGL_BACKEND_NATIVE
#include "provider.h"
#include "steam_native.h"
#include "steam_artwork.h"
#include "steam_transport.h"
#include "cover_cache.h"
#include "steamgriddb.h"
#include "sgdb_match.h"
#endif
#include <errno.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <time.h>

/* Production bounds; shorter overrides are used only by the host fault harness. */
#ifndef PS5PCGL_QR_TIMEOUT_MS
#define PS5PCGL_QR_TIMEOUT_MS 120000
#endif
#ifndef PS5PCGL_QR_RETRY_BASE_MS
#define PS5PCGL_QR_RETRY_BASE_MS 1000
#endif


#if PS5PCGL_BACKEND_NATIVE
#define NETWORK_COVER_SLOTS 64
#else
#define NETWORK_COVER_SLOTS COVER_CACHE_SLOTS
#endif
#ifndef PS5PCGL_COVER_DELAY_MS
#define PS5PCGL_COVER_DELAY_MS 180
#endif
/* STEAM_IO_CANCELLED (steam_transport.h) for native calls, also in legacy builds. */
#define STEAM_IO_CANCELLED_CALL (-2)
#if PS5PCGL_BACKEND_NATIVE
_Static_assert(STEAM_IO_CANCELLED_CALL==STEAM_IO_CANCELLED,"native call cancellation code");
#endif

/* fresh: an UNAVAILABLE result of the cover fetchers the selection has not seen yet (its first visit is no retry). */
typedef struct {uint32_t appid;uint64_t used,until;uint32_t *pixels;int state;uint8_t fresh;} CoverEntry;
#if PS5PCGL_BACKEND_NATIVE
/* One cover fetcher thread (docs/GAME_COVERS.md "Równoległe pobieranie"): its item, the owner it was picked for and its
 * cancel flag (an owner change, a cancelled "Pobierz wszystkie okładki", "Wyczyść cache", destroy). */
typedef struct {struct NetworkClient *client;pthread_t thread;atomic_int cancel;uint32_t appid;int bulk;unsigned generation,epoch;char owner[PROVIDER_OWNER_MAX];} CoverFetcher;
#endif
struct NetworkClient {
#if PS5PCGL_BACKEND_NATIVE
    /* The account behind this client (item 65): Steam through ProviderOps; the instance exists from the first
     * account job on and belongs to the worker thread. */
    const ProviderOps *provider_ops;
    Provider *provider;
#endif
    CoverEntry covers[NETWORK_COVER_SLOTS];
    uint64_t cover_clock,cover_selected_at;
    uint32_t cover_selected,cover_job,cover_revision;
    unsigned cover_limit;               /* RAM slots in use (network_cover_capacity) */
    char cover_owner[21];
    uint64_t cover_others;              /* key of the other providers' artwork owners (an Epic sign-in/out clears the RAM covers) */
    /* Full-quality covers (network_large_update/take): one selection, one result. */
    uint32_t large_selected,large_job;int large_kind,large_job_kind,large_state;
    uint64_t large_selected_at;uint32_t *large_pixels;
    struct {uint32_t appid;int kind;uint64_t until;} large_failed[8];unsigned large_failed_next;
    /* Custom covers (network_cover_pick/apply): the picker of one game and one apply at a time. */
    uint32_t pick_appid,pick_revision;unsigned pick_generation;int pick_state,pick_sgdb,pick_index;unsigned pick_count;uint8_t pick_custom;
    struct {uint8_t kind,state,chosen,source;uint16_t width,height;char ref[COVER_CHOICE_REF],thumb[COVER_CHOICE_REF];uint32_t *pixels;} pick[NETWORK_PICK_MAX];
    char pick_sgdb_title[NETWORK_SGDB_TITLE];uint8_t pick_search;   /* the title search's matched SteamGridDB game (shown, never logged) */
    uint32_t apply_appid,apply_index,apply_epoch,apply_changed;int apply_state,apply_requested;uint8_t apply_source;char apply_ref[COVER_CHOICE_REF];
#if PS5PCGL_BACKEND_NATIVE
    /* Parallel thumbnails (network_cover_prefetch), "Pobierz wszystkie okładki" (bulk) and "Wyczyść cache" (clear) run on
     * the fetchers, started on first use; fetch_condition wakes them. */
    CoverFetcher fetchers[NETWORK_COVER_FETCHERS];unsigned fetchers_started;pthread_cond_t fetch_condition;
    uint32_t prefetch[NETWORK_PREFETCH_MAX];unsigned prefetch_count;
    uint32_t *bulk;uint32_t bulk_count,bulk_next,bulk_total,bulk_done,bulk_failed,bulk_skipped;int bulk_state,bulk_listed,bulk_listing;unsigned bulk_epoch;
    int clear_state,clear_error,clear_requested;
    /* B3 (network_playtime_after_session): one pending playtime read after a Steam session, run as a native call. */
    struct {uint32_t appid,since,attempt;uint64_t due,deadline;NetworkNativeCall call;} playtime;
    /* SteamGridDB by title (network_cover_titles/pick_query/sgdb_auto): the title source, the "Szukaj inną nazwą…" query
     * of one game (RAM only), the automatic covers of GOG/Epic games. */
    NetworkTitleFn title_fn;void *title_context;uint32_t sgdb_query_appid;char sgdb_query[NETWORK_SGDB_QUERY];atomic_int sgdb_auto;
#endif
    /* Titles of installed games kept across sign-outs (network_titles_keep, titles.bin): ascending, at most METADATA_TITLES_MAX. */
    ContractApp *titles;uint32_t title_count;int titles_loaded;

    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t condition;
    pthread_cond_t call_condition;      /* NetworkNativeCall completion */
    NetworkNativeCall *calls;unsigned call_count;int last_was_call,call_running;
    atomic_int cancelled,stopping,resolver;
    int requested;
    unsigned login_generation;
    uint64_t login_deadline,next_poll;
    int auto_poll,pending_start,cancel_publish,session_watch;
    uint64_t session_next,session_deadline;
    char pending_cancel[33],job_attempt[33];
    unsigned job_generation;
    uint32_t owned_ids[CONTRACT_MAX_LIBRARY_GAMES];
    ContractApp *owned_apps;size_t owned_capacity;int logout_requested;
    LibraryIndex *catalog_index;int default_catalog_sort;
    unsigned catalog_epoch;             /* grows with every commit/clear of owned_apps (merge of provider parts, item 66) */
    int steam_committed;                /* owned_apps holds Steam's part (item 15: the catalog may hold only other parts) */
    ContractApp *parts[PROVIDER_COUNT]; /* item 66: full part of every attached non-Steam provider (index 0 unused): the
                                         * merge always starts from it, so entries dropped over the total limit come back
                                         * when room frees up and library_dropped stays exact */
    uint32_t part_counts[PROVIDER_COUNT];
    int ownership_mode,default_catalog_filter;
    char ownership_cursor[33],ownership_snapshot[33];
    int ownership_loading;
    uint64_t ownership_deadline,ownership_next,ownership_cooldown;
    char credential_directory[1024];
    NetworkStatus incoming;
    ContractApp *incoming_apps;
    size_t incoming_capacity;
    uint32_t incoming_ids[CONTRACT_MAX_LIBRARY_GAMES];
    char metadata_owner[21],metadata_binding[65];
    int metadata_checked;
    NetworkStatus status;
};

static void release_owned_locked(NetworkClient *c)
{
    if(c->owned_apps)memset(c->owned_apps,0,c->owned_capacity*sizeof(ContractApp));
    memory_free(c->owned_apps);c->owned_apps=NULL;c->owned_capacity=0;
    library_index_destroy(c->catalog_index);c->catalog_index=NULL;++c->catalog_epoch;c->steam_committed=0;
    c->status.library_providers=0;c->status.library_dropped=0;c->status.family_games=0;memset(c->status.provider_games,0,sizeof(c->status.provider_games));
}
static void release_part_locked(NetworkClient *c,unsigned p)
{
    if(c->parts[p])memset(c->parts[p],0,(size_t)c->part_counts[p]*sizeof(ContractApp));
    memory_free(c->parts[p]);c->parts[p]=NULL;c->part_counts[p]=0;
}
/* The account's library is gone (sign-out, other account, full re-sync): every provider part with it. */
static void clear_owned_locked(NetworkClient *c){release_owned_locked(c);for(unsigned p=1;p<PROVIDER_COUNT;++p)release_part_locked(c,p);}
static void clear_incoming_locked(NetworkClient *c)
{
    if(c->incoming_apps)memset(c->incoming_apps,0,c->incoming_capacity*sizeof(ContractApp));
    memory_free(c->incoming_apps);
    c->incoming_apps=NULL;c->incoming_capacity=0;
    memset(&c->incoming,0,sizeof(c->incoming));memset(c->incoming_ids,0,sizeof(c->incoming_ids));
}
static int committed(NetworkClient *c){return c->status.catalog&&c->status.licenses_state==2;}
/* Item 15: the committed catalog may be used - Steam's part only while its account is known (signed in, or 7 offline
 * with the saved owner); a catalog of other providers' parts alone (Epic without a Steam account) always. */
static int catalog_ready_locked(NetworkClient *c){return committed(c)&&c->catalog_index&&(!c->steam_committed||network_steam_known(&c->status));}
static void catalog_view_locked(NetworkClient *c);
/* Aggregated library (item 66, library_merge.h): owned_apps holds every provider's entries ascending by the tagged
 * game id, so one provider's part is one contiguous range. A new part of one provider replaces its range; the other
 * providers' committed ranges are merged in. Steam alone (today's only account) is used as delivered (alias, no copy). */
typedef struct {ContractApp *apps;uint32_t count;LibraryIndex *index;unsigned epoch;int alias;LibraryMergeStats stats;} CatalogBuild;
static int catalog_merge_locked(NetworkClient *c,unsigned provider,const ContractApp *apps,uint32_t count,CatalogBuild *b)
{
    LibraryPart parts[PROVIDER_COUNT];unsigned n=0;int others=0;
    parts[n++]=(LibraryPart){provider,apps,count};
    /* Steam's committed part is its range of owned_apps (first in the merge order, never cut by the total); the
     * others come from their full stored parts. */
    if(provider!=PROVIDER_STEAM&&c->steam_committed&&c->owned_apps){uint32_t first=0,k=library_merge_range(c->owned_apps,(uint32_t)c->owned_capacity,PROVIDER_STEAM,&first);
        if(k){parts[n++]=(LibraryPart){PROVIDER_STEAM,c->owned_apps+first,k};others=1;}}
    for(unsigned p=1;p<PROVIDER_COUNT;++p)if(p!=provider&&c->parts[p]&&c->part_counts[p]){parts[n++]=(LibraryPart){p,c->parts[p],c->part_counts[p]};others=1;}
    b->epoch=c->catalog_epoch;b->index=NULL;
    if(!others&&provider==PROVIDER_STEAM){
        /* Used as delivered: ascending, so the last id is the largest; an AppID >= 2^28 has no game id (game_id.h). */
        if(count&&!game_id_steam_appid(apps[count-1].appid)){errno=EINVAL;return -1;}
        b->apps=(ContractApp *)apps;b->count=count;b->alias=1;library_merge_stats(apps,count,&b->stats);return 0;}
    b->alias=0;return library_merge(parts,n,&b->apps,&b->count,&b->stats);
}
static void catalog_build_release(CatalogBuild *b)
{
    library_index_destroy(b->index);
    if(!b->alias&&b->apps){memset(b->apps,0,(size_t)b->count*sizeof(*b->apps));memory_free(b->apps);}
    memset(b,0,sizeof(*b));
}
/* Worker: merge under the lock (copies only), index build without it. 0 or -1 (errno). */
static int catalog_build(NetworkClient *c,unsigned provider,const ContractApp *apps,uint32_t count,CatalogBuild *b)
{
    memset(b,0,sizeof(*b));pthread_mutex_lock(&c->lock);int rc=catalog_merge_locked(c,provider,apps,count,b);pthread_mutex_unlock(&c->lock);
    if(rc){memset(b,0,sizeof(*b));return -1;}
    b->index=library_index_build(b->apps,b->count);if(!b->index){int error=errno?errno:ENOMEM;catalog_build_release(b);errno=error;return -1;}
    return 0;
}
static void catalog_view_locked(NetworkClient *c);
/* Commits b (built from data->apps of provider): owned_apps = merged library. Takes data->apps (freed or kept as the
 * alias) and b; data->apps is NULL afterwards. A part committed by another provider since the build is merged in
 * again here (rare). 0, or -1 (memory) with the previous catalog kept and data->apps/b released. */
static int apply_metadata_locked(NetworkClient *c,MetadataSnapshot *data,unsigned provider,CatalogBuild *b,int disk)
{
    if(b->epoch!=c->catalog_epoch){
        CatalogBuild again;catalog_build_release(b);memset(&again,0,sizeof(again));
        if(catalog_merge_locked(c,provider,data->apps,data->count,&again)||!(again.index=library_index_build(again.apps,again.count))){
            int error=errno?errno:ENOMEM;catalog_build_release(&again);if(data->apps)memset(data->apps,0,(size_t)data->count*sizeof(*data->apps));
            memory_free(data->apps);data->apps=NULL;errno=error;return -1;}
        *b=again;
    }
    ContractApp *part=data->apps;uint32_t part_count=data->count;data->apps=NULL;
    int steam=provider==PROVIDER_STEAM||c->steam_committed;   /* another provider's part keeps Steam's; PROVIDER_COUNT: parts only */
    release_owned_locked(c);c->owned_apps=b->apps;c->owned_capacity=b->count;c->catalog_index=b->index;c->steam_committed=steam;
    if(provider!=PROVIDER_STEAM&&provider<PROVIDER_COUNT){release_part_locked(c,provider);if(part&&part_count){c->parts[provider]=part;c->part_counts[provider]=part_count;part=NULL;}}
    if(!b->alias&&part){memset(part,0,(size_t)part_count*sizeof(*part));memory_free(part);}
    NetworkStatus *s=&c->status;s->catalog=1;s->show_playtime=data->show_playtime;
    s->licenses_total=s->licenses_fetched=b->count;s->licenses_packages=data->packages;
    s->licenses_sync=data->synchronized_at;s->metadata_updated_at=data->updated_at;
    s->playtime_sync=data->playtime_sync;s->playtime_ready=data->playtime_ready;
    memcpy(s->playtime_counts,b->stats.playtime_counts,sizeof(s->playtime_counts));
    memcpy(s->catalog_counts,b->stats.counts,sizeof(s->catalog_counts));s->catalog_missing_names=b->stats.missing_names;
    for(uint32_t i=0;i<b->count&&GAME_ID_IS_STEAM(b->apps[i].appid);++i)s->family_games+=b->apps[i].entitlement==CONTRACT_FAMILY;
    s->library_providers=b->stats.mask;s->library_dropped=b->stats.dropped;memcpy(s->provider_games,b->stats.provider_games,sizeof(s->provider_games));
    s->licenses_state=2;s->licenses_page=0;s->catalog_filter=c->default_catalog_filter;s->catalog_providers=LIBRARY_PROVIDERS_ALL;
    s->metadata_from_disk=disk;s->refresh_state=REFRESH_IDLE;s->licenses_failure=s->licenses_error=0;
    if(provider==PROVIDER_STEAM){s->steam_synced_at=data->synchronized_at;s->steam_from_disk=disk;s->family_state=data->family_unavailable?NET_FAMILY_UNCONFIRMED:0;}   /* Konto Steam: its own part only */
    memset(b,0,sizeof(*b));++c->catalog_epoch;++s->catalog_revision;   /* B3: lists and open details read the catalog again */
    catalog_view_locked(c);++s->revision;return 0;
}
/* Item 15: the other providers' stored parts become the whole catalog (Steam's part left: sign-out, another account,
 * a session that is no longer known). Nothing when there are none; a memory failure leaves the catalog uncommitted (the
 * provider attaches its part again: network_catalog_attach). Caller holds the lock; Steam's part is already released. */
static void parts_commit_locked(NetworkClient *c)
{
    LibraryPart parts[PROVIDER_COUNT];unsigned n=0;
    for(unsigned p=1;p<PROVIDER_COUNT;++p)if(c->parts[p]&&c->part_counts[p])parts[n++]=(LibraryPart){p,c->parts[p],c->part_counts[p]};
    if(!n||c->steam_committed)return;
    CatalogBuild b;memset(&b,0,sizeof(b));b.epoch=c->catalog_epoch;
    if(library_merge(parts,n,&b.apps,&b.count,&b.stats)||!(b.index=library_index_build(b.apps,b.count))){catalog_build_release(&b);return;}
    MetadataSnapshot data;memset(&data,0,sizeof(data));
    (void)apply_metadata_locked(c,&data,PROVIDER_COUNT,&b,0);
}
/* Steam's part leaves the library; the other providers' parts stay (item 15). Status fields are the caller's. */
static void steam_clear_locked(NetworkClient *c){release_owned_locked(c);c->steam_committed=0;c->status.steam_synced_at=0;c->status.steam_from_disk=0;c->status.family_state=0;}
#if PS5PCGL_BACKEND_NATIVE||defined(NETWORK_CLIENT_TEST)
/* Steam's account is no longer known (error, signed out): its part leaves, the others are shown alone; the saved
 * Steam library is read again when the account is known again (load_metadata). */
static void steam_drop_locked(NetworkClient *c)
{
    steam_clear_locked(c);c->metadata_checked=0;memset(c->metadata_owner,0,sizeof(c->metadata_owner));
    NetworkStatus *s=&c->status;s->catalog=0;s->licenses_state=0;s->licenses_count=s->licenses_total=s->licenses_fetched=0;s->catalog_matches=0;
    memset(s->catalog_counts,0,sizeof(s->catalog_counts));memset(s->catalog_apps,0,sizeof(s->catalog_apps));memset(s->catalog_query,0,sizeof(s->catalog_query));
    parts_commit_locked(c);++s->revision;
}
#endif
/* Runs only on the network worker. Disk reads/writes never hold the UI mutex. */
static void load_metadata(NetworkClient *c,const char *binding,unsigned generation)
{
    char owner[21];pthread_mutex_lock(&c->lock);
    int known=c->status.auth_state==3||(c->status.auth_state==7&&c->status.auth_steam_id[0]);   /* 7: offline, saved session */
    if(c->login_generation!=generation||!known||c->ownership_loading||c->steam_committed||c->metadata_checked){pthread_mutex_unlock(&c->lock);return;}
    c->metadata_checked=1;memcpy(owner,c->status.auth_steam_id,sizeof(owner));
    memcpy(c->metadata_owner,owner,sizeof(owner));memcpy(c->metadata_binding,binding,65);pthread_mutex_unlock(&c->lock);
    MetadataSnapshot data={0};int rc=metadata_cache_load(c->credential_directory,owner,binding,&data);
    CatalogBuild build={0};
    if(!rc&&catalog_build(c,PROVIDER_STEAM,data.apps,data.count,&build)){rc=-1;if(!errno)errno=ENOMEM;}
#if PS5PCGL_BACKEND_NATIVE
    /* Cached metadata has no PICS asset path. Only authenticated, owner-bound
     * records may use the canonical public artwork path until a fresh sync. */
    if(!rc){SteamArtwork *art=memory_calloc(data.count,sizeof(*art));if(!art){rc=-1;errno=ENOMEM;}
        else {for(uint32_t i=0;i<data.count;++i){art[i].appid=data.apps[i].appid;strcpy(art[i].path,"library_600x900.jpg");}if(steam_artwork_replace(owner,art,data.count)){memory_free(art);rc=-1;errno=EINVAL;}}}
#endif
    if(rc==2){if(metadata_cache_clear(c->credential_directory))rc=-1;else diag_emit(DIAG_METADATA_CLEARED,0,0);}
    int error=rc<0?(errno?errno:EIO):0;
    pthread_mutex_lock(&c->lock);
    if(c->login_generation==generation&&(c->status.auth_state==3||c->status.auth_state==7)&&!strcmp(owner,c->status.auth_steam_id)&&!c->ownership_loading){
        c->status.metadata_error=error;
        if(!rc&&apply_metadata_locked(c,&data,PROVIDER_STEAM,&build,1)){error=errno?errno:ENOMEM;c->status.metadata_error=error;rc=-1;}
        if(!rc)diag_emit(DIAG_METADATA_LOADED,(int)c->status.licenses_total,0);
        else if(error)diag_emit(DIAG_METADATA_FAILED,1,error);
        else diag_emit(DIAG_METADATA_MISS,rc,0);
        ++c->status.revision;
    }
    pthread_mutex_unlock(&c->lock);catalog_build_release(&build);memory_free(data.apps);
}
/* All library failures hide staged rows. Retry state survives only until its
 * server-mandated cooldown; leaving the view cancels the pending operation. */
static void library_fail_locked(NetworkClient *c,int failure,int code)
{
    c->ownership_loading=0;c->status.refresh_state=REFRESH_FAILED;
    if(!committed(c)){c->status.licenses_state=3;c->status.licenses_count=0;memset(c->status.catalog_apps,0,sizeof(c->status.catalog_apps));}
    clear_incoming_locked(c);
    c->status.licenses_failure=failure;c->status.licenses_error=code;
    diag_emit(DIAG_LIBRARY_FAILED,failure,code);
}
static void library_auth_locked(NetworkClient *c,int pairing)
{
    steam_clear_locked(c);clear_incoming_locked(c);c->metadata_checked=0;
    memset(c->metadata_owner,0,sizeof(c->metadata_owner));memset(c->metadata_binding,0,sizeof(c->metadata_binding));
    memset(c->owned_ids,0,sizeof(c->owned_ids));
    memset(c->status.catalog_apps,0,sizeof(c->status.catalog_apps));
    c->ownership_loading=c->session_watch=c->auto_poll=0;c->ownership_cooldown=0;
    c->status.licenses_state=c->status.licenses_count=c->status.licenses_total=0;
    c->status.catalog_matches=0;memset(c->status.catalog_counts,0,sizeof(c->status.catalog_counts));
    memset(c->status.catalog_query,0,sizeof(c->status.catalog_query));
    memset(c->status.auth_steam_id,0,sizeof(c->status.auth_steam_id));memset(c->status.auth_display_name,0,sizeof(c->status.auth_display_name));
    memset(&c->status.qr,0,sizeof(c->status.qr));c->status.auth_present=1;
    c->status.auth_state=pairing?9:8;c->status.auth_error=pairing?3:0;
    if(pairing)c->status.pairing=PAIR_DENIED;
    diag_emit(DIAG_LIBRARY_FAILED,pairing?LIBERR_PAIRING:LIBERR_SESSION,0);
    diag_emit(DIAG_AUTH_STATE,c->status.auth_state,0);
    parts_commit_locked(c);   /* the other providers' games stay (item 15) */
}
static int library_http_error(const char *code,int status)
{
    if(!strcmp(code,"STEAM_UNAVAILABLE"))return status==503?LIBERR_STEAM:LIBERR_RESPONSE;
    if(!strcmp(code,"RATE_LIMITED"))return status==429?LIBERR_RATE:LIBERR_RESPONSE;
    if(!strcmp(code,"AUTH_REQUIRED"))return status==401?LIBERR_SESSION:LIBERR_RESPONSE;
    if(!strcmp(code,"AUTH_EXPIRED"))return status==410?LIBERR_SESSION:LIBERR_RESPONSE;
    if(!strcmp(code,"AUTH_DENIED"))return status==403?LIBERR_SESSION:LIBERR_RESPONSE;
    if(!strcmp(code,"PAIRING_REQUIRED"))return status==403?LIBERR_PAIRING:LIBERR_RESPONSE;
    if(!strcmp(code,"SNAPSHOT_EXPIRED"))return status==409?LIBERR_INCOMPLETE:LIBERR_RESPONSE;
    if(!strcmp(code,"UNSUPPORTED_VERSION"))return status==426?LIBERR_VERSION:LIBERR_RESPONSE;
    return !strcmp(code,"INTERNAL_ERROR")&&status==500?LIBERR_INTERNAL:LIBERR_RESPONSE;
}
static void wipe_account_locked(NetworkClient *c,int state)
{
    int busy=c->status.busy;uint32_t revision=c->status.revision,catalog_revision=c->status.catalog_revision;
    steam_clear_locked(c);clear_incoming_locked(c);c->metadata_checked=0;
    memset(c->metadata_owner,0,sizeof(c->metadata_owner));memset(c->metadata_binding,0,sizeof(c->metadata_binding));
    memset(c->owned_ids,0,sizeof(c->owned_ids));
    memset(c->ownership_snapshot,0,sizeof(c->ownership_snapshot));memset(c->ownership_cursor,0,sizeof(c->ownership_cursor));
    memset(c->pending_cancel,0,sizeof(c->pending_cancel));c->pending_start=0;c->ownership_loading=0;c->ownership_cooldown=0;
    c->auto_poll=c->session_watch=0;c->session_deadline=0;
#if PS5PCGL_BACKEND_NATIVE
    c->playtime.appid=0;c->playtime.attempt=0;   /* B3: a pending playtime read belongs to the account that signed out */
#endif
    memset(&c->status,0,sizeof(c->status));c->status.busy=busy;c->status.auth_present=1;
    c->status.catalog_sort=c->default_catalog_sort;c->status.logout_state=state;c->status.revision=revision+1;c->status.catalog_revision=catalog_revision+1;
    parts_commit_locked(c);   /* Steam's sign-out never removes another provider's library (item 15) */
}



static void phase(NetworkClient *c,int value,int result,uint32_t flags)
{
    pthread_mutex_lock(&c->lock);
    c->status.phase=value;c->status.result=result;c->status.verify_flags=flags;++c->status.revision;
    pthread_mutex_unlock(&c->lock);
}
static int cancelled(NetworkClient *c) {return atomic_load(&c->cancelled) || atomic_load(&c->stopping);}
static int bio_send(void *context,const unsigned char *buf,size_t len)
{
    int rc=np_send(*(int *)context,buf,len);
    if(rc>=0) return rc;
    return np_retry_error(np_error()) ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED;
}
static int bio_recv(void *context,unsigned char *buf,size_t len)
{
    int rc=np_recv(*(int *)context,buf,len);
    if(rc>=0) return rc;
    return np_retry_error(np_error()) ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_RECV_FAILED;
}
static int waiting(int rc) {return rc==MBEDTLS_ERR_SSL_WANT_READ || rc==MBEDTLS_ERR_SSL_WANT_WRITE;}

/* A deliberately small, versioned bootstrap response, not a general HTTP
 * library. Reject redirects, chunks, duplicate lengths and trailing bytes. */
static int response(const char *buf,size_t length,int json,const char **body,size_t *body_size,int *status)
{
    const char *end=strstr(buf,"\r\n\r\n");
    size_t header_limit=json ? CONTRACT_MAX_HEADER_BYTES : 2048;
    if(!end) return length>=header_limit ? -1 : 0;
    if((size_t)(end+4-buf)>header_limit || length<13 ||
       (memcmp(buf,"HTTP/1.1 ",9) && memcmp(buf,"HTTP/1.0 ",9))) return -1;
    if(buf[9]<'0' || buf[9]>'9' || buf[10]<'0' || buf[10]>'9' || buf[11]<'0' || buf[11]>'9' || buf[12]!=' ') return -1;
    *status=(buf[9]-'0')*100+(buf[10]-'0')*10+buf[11]-'0';
    if(*status!=200 && (json!=1 || *status<400 || *status>599)) return -1;
    const char *line=strstr(buf,"\r\n");
    if(!line) return -1;
    line+=2;size_t body_length=0;int found=0,type_found=0;
    while(line<end) {
        const char *next=strstr(line,"\r\n");if(!next || next>end) return -1;
        if(*line==' ' || *line=='\t') return -1;
        if(!strncasecmp(line,"Transfer-Encoding:",18)) return -1;
        if(!strncasecmp(line,"Content-Length:",15)) {
            if(found++) return -1;
            const char *p=line+15;while(p<next && (*p==' ' || *p=='\t')) ++p;
            if(p==next) return -1;
            for(;p<next;++p) {if(*p<'0' || *p>'9') return -1;body_length=body_length*10+(size_t)(*p-'0');if(body_length>(json==2 ? COVER_MAX_BYTES+80 : json ? CONTRACT_MAX_BODY_BYTES : 256)) return -1;}
        }
        if(json && !strncasecmp(line,"Content-Type:",13)) {
            if(type_found++) return -1;
            const char *p=line+13;while(p<next && (*p==' ' || *p=='\t')) ++p;
            size_t n=(size_t)(next-p);
            if(json==2) {if(n!=24||strncasecmp(p,"application/octet-stream",24))return -1;}
            else if(!((n==16 && !strncasecmp(p,"application/json",16)) ||
                 (n==31 && !strncasecmp(p,"application/json; charset=utf-8",31)))) return -1;
        }
        line=next+2;
    }
    if(!found || (json && !type_found)) return -1;
    size_t total=(size_t)(end+4-buf)+body_length;
    if(length<total) return 0;
    if(length!=total) return -1;
    *body=end+4;*body_size=body_length;
    return 1;
}

/* Sort orders are prepared by the worker before publication. Changing a page
 * reads only its eight records; query/filter work is cached by LibraryIndex. */
#ifdef NETWORK_CLIENT_TEST
static _Atomic unsigned long view_computes;   /* host tests: full selections computed (O14) */
unsigned long network_test_view_computes(void){return atomic_load(&view_computes);}
#endif
static void catalog_view_locked(NetworkClient *c)
{
    NetworkStatus *s=&c->status;
#ifdef NETWORK_CLIENT_TEST
    atomic_fetch_add(&view_computes,1);
#endif
    (void)library_index_select_providers(c->catalog_index,s->catalog_query,s->catalog_filter,s->catalog_providers?s->catalog_providers:LIBRARY_PROVIDERS_ALL,s->catalog_sort);
    uint32_t matches=library_index_count(c->catalog_index);
    s->catalog_matches=matches;s->licenses_pages=matches?(matches+7)/8:1;
    if(s->licenses_page>=s->licenses_pages)s->licenses_page=s->licenses_pages-1;
    s->licenses_count=library_index_page(c->catalog_index,s->licenses_page,s->catalog_apps);
}

/* Least recently used slot among the first cover_limit slots. */
static unsigned cover_slot_locked(const NetworkClient *c)
{
    unsigned slot=0,limit=c->cover_limit&&c->cover_limit<=NETWORK_COVER_SLOTS?c->cover_limit:NETWORK_COVER_SLOTS;
    for(unsigned i=1;i<limit;++i)if(c->covers[i].used<c->covers[slot].used)slot=i;
    return slot;
}
/* appid's RAM slot (its own, else the least recently used) takes pixels (ownership moves) and state. */
static void cover_store_locked(NetworkClient *c,uint32_t appid,uint32_t *pixels,int state,uint64_t until,uint8_t fresh)
{
    unsigned slot=NETWORK_COVER_SLOTS;for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i)if(c->covers[i].appid==appid){slot=i;break;}
    if(slot==NETWORK_COVER_SLOTS)slot=cover_slot_locked(c);
    memory_free(c->covers[slot].pixels);c->covers[slot]=(CoverEntry){appid,++c->cover_clock,until,pixels,state,fresh};++c->cover_revision;
}
static void cover_failure_locked(NetworkClient *c,uint32_t appid){cover_store_locked(c,appid,NULL,COVER_UNAVAILABLE,np_milliseconds()+30000,0);}
static void perform(NetworkClient *c,int mode,unsigned login_generation,const char *job_attempt)
{
    uint32_t cover_appid=0;
    if(mode==19){pthread_mutex_lock(&c->lock);cover_appid=c->cover_job;pthread_mutex_unlock(&c->lock);}
    uint64_t start=np_milliseconds(),deadline=start+PS5PCGL_REQUEST_TIMEOUT_MS;
    int fd=-1,rc=0,final=NET_ERROR;
    uint32_t flags=0;
    char *buffer=NULL;
    char token[65]={0},cache_binding[65]={0},request[1024]={0},attempt[33]={0};
    memcpy(attempt,job_attempt,33);
    char ownership_cursor[33];pthread_mutex_lock(&c->lock);memcpy(ownership_cursor,c->ownership_cursor,33);pthread_mutex_unlock(&c->lock);
    if(mode==18||mode==8||mode==6){
        int error=metadata_cache_clear(c->credential_directory)?(errno?errno:EIO):0;
        pthread_mutex_lock(&c->lock);c->status.metadata_error=error;c->metadata_checked=0;
        if(error){c->status.phase=NET_ERROR;c->status.busy=0;if(mode==18)c->status.logout_state=LOGOUT_ERROR;else {c->status.auth_state=9;c->auto_poll=c->pending_start=0;}++c->status.revision;}
        pthread_mutex_unlock(&c->lock);
        diag_emit(error?DIAG_METADATA_FAILED:DIAG_METADATA_CLEARED,error?3:0,error);
        if(error)return;
    }
    if(mode>=4&&mode!=7&&mode!=18&&pairing_logout_pending(c->credential_directory)!=0){
        pthread_mutex_lock(&c->lock);c->status.busy=0;++c->status.revision;pthread_mutex_unlock(&c->lock);return;
    }
    if(mode>=4 && mode!=7) {
        unsigned char hash[32];char binding[65];
        char identity[sizeof(PS5PCGL_SERVICE_CA)+200];
        snprintf(identity,sizeof(identity),"%s:%u:%s\n%s",PS5PCGL_SERVICE_HOST,(unsigned)PS5PCGL_SERVICE_PORT,PS5PCGL_TLS_NAME,PS5PCGL_SERVICE_CA);
        rc=mbedtls_sha256((const unsigned char *)identity,strlen(identity),hash,0);
        if(!rc) for(unsigned i=0;i<32;++i) snprintf(binding+2*i,3,"%02x",hash[i]);
        int loaded=rc ? -1 : pairing_load(c->credential_directory,binding,token);
        if(loaded==1 && mode==4) {
            if(np_random(hash,sizeof(hash))) loaded=-1;
            else {for(unsigned i=0;i<32;++i) snprintf(token+2*i,3,"%02x",hash[i]);loaded=pairing_save(c->credential_directory,binding,token);}
        }
        if(!loaded&&token[0]){
            char material[129];memcpy(material,binding,64);memcpy(material+64,token,64);material[128]=0;
            if(mbedtls_sha256((const unsigned char *)material,128,hash,0)==0)for(unsigned i=0;i<32;++i)snprintf(cache_binding+2*i,3,"%02x",hash[i]);
            memset(material,0,sizeof(material));
        }
        memset(hash,0,sizeof(hash));
        /* An absent key after revocation is an ordinary unauthenticated state.
         * Corrupt/unsafe files still fail closed without regenerating them. */
        if(loaded==1 && (mode==5 || mode==6 || mode>=8)) {if(mode==6) mode=7;loaded=0;}
        if(loaded) {
            pthread_mutex_lock(&c->lock);c->status.pairing=PAIR_STORAGE_ERROR;c->status.phase=NET_ERROR;c->status.result=errno ? errno : ENOENT;c->status.busy=0;if(mode==18)c->status.logout_state=LOGOUT_ERROR;if((mode>=12 && mode<=15)){library_fail_locked(c,LIBERR_STORAGE,PAIR_STORAGE_ERROR);}else if(mode>=8){c->session_watch=0;c->auto_poll=0;c->status.auth_present=1;c->status.auth_state=9;memset(&c->status.qr,0,sizeof(c->status.qr));memset(c->status.auth_steam_id,0,21);memset(c->status.auth_display_name,0,sizeof(c->status.auth_display_name));}++c->status.revision;pthread_mutex_unlock(&c->lock);
            if(mode==19){pthread_mutex_lock(&c->lock);if(c->login_generation==login_generation)cover_failure_locked(c,cover_appid);pthread_mutex_unlock(&c->lock);}
            diag_emit(DIAG_PAIR_STORAGE_FAILED,mode,errno);return;
        }
    }
    if(mode==18&&!token[0]){
        int error=pairing_logout_finish(c->credential_directory);
        pthread_mutex_lock(&c->lock);wipe_account_locked(c,error?LOGOUT_ERROR:LOGOUT_COMPLETE);c->status.busy=0;c->status.phase=error?NET_ERROR:NET_READY;c->status.pairing=error?PAIR_STORAGE_ERROR:PAIR_REVOKED;pthread_mutex_unlock(&c->lock);
        diag_emit(DIAG_PAIR_STATE,error?PAIR_STORAGE_ERROR:PAIR_REVOKED,0);return;
    }
    mbedtls_ssl_context ssl;mbedtls_ssl_config config;mbedtls_x509_crt ca;
    mbedtls_entropy_context entropy;mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_init(&ssl);mbedtls_ssl_config_init(&config);mbedtls_x509_crt_init(&ca);
    mbedtls_entropy_init(&entropy);mbedtls_ctr_drbg_init(&drbg);
    phase(c,NET_DNS,0,0);
    rc=np_resolve(PS5PCGL_DNS_PROBE,&c->resolver,&c->cancelled);
    pthread_mutex_lock(&c->lock);c->status.dns_ok=rc==0;c->status.dns_code=rc;++c->status.revision;pthread_mutex_unlock(&c->lock);
    if(cancelled(c)) {final=NET_CANCELLED;goto done;}
    phase(c,NET_CONNECT,0,0);
    fd=np_socket(0);
    if(fd<0 || np_nonblock(fd)) {rc=np_error();goto done;}
    unsigned port=mode==1 ? PS5PCGL_UNTRUSTED_PORT : mode==2 ? PS5PCGL_SLOW_PORT : PS5PCGL_SERVICE_PORT;
    rc=np_connect(fd,PS5PCGL_SERVICE_HOST,port);
    if(rc && !np_retry_error(np_error())) {rc=np_error();goto done;}
    uint64_t connect_end=np_milliseconds()+PS5PCGL_CONNECT_TIMEOUT_MS;
    while(rc) {
        if(cancelled(c)) {final=NET_CANCELLED;goto done;}
        if(np_milliseconds()>=connect_end || np_milliseconds()>=deadline) {final=NET_TIMEOUT;rc=MBEDTLS_ERR_SSL_TIMEOUT;goto done;}
        int ready=np_connected(fd);
        if(ready<0) {rc=np_error();goto done;}
        if(ready) break;
        usleep(4000);
    }
    phase(c,NET_TLS,0,0);
    if(mode!=9 && mode!=11 && mode<12) diag_emit(DIAG_NET_TLS_SEED_START,0,0);
    rc=mbedtls_ctr_drbg_seed(&drbg,mbedtls_entropy_func,&entropy,(const unsigned char *)"ps5steam client v1",18);
    if(rc) goto done;
    if(mode!=9 && mode!=11 && mode<12) diag_emit(DIAG_NET_TLS_SEED_READY,0,0);
    rc=mbedtls_x509_crt_parse(&ca,(const unsigned char *)PS5PCGL_SERVICE_CA,sizeof(PS5PCGL_SERVICE_CA));
    if(rc) goto done;
    if(mode!=9 && mode!=11 && mode<12) diag_emit(DIAG_NET_TLS_CA_READY,0,0);
    rc=mbedtls_ssl_config_defaults(&config,MBEDTLS_SSL_IS_CLIENT,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT);
    if(rc) goto done;
    mbedtls_ssl_conf_authmode(&config,MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&config,&ca,NULL);
    mbedtls_ssl_conf_rng(&config,mbedtls_ctr_drbg_random,&drbg);
    rc=mbedtls_ssl_setup(&ssl,&config);if(rc) goto done;
    rc=mbedtls_ssl_set_hostname(&ssl,PS5PCGL_TLS_NAME);if(rc) goto done;
    mbedtls_ssl_set_bio(&ssl,&fd,bio_send,bio_recv,NULL);
    if(mode!=9 && mode!=11 && mode<12) diag_emit(DIAG_NET_TLS_HANDSHAKE_START,0,0);
    for(;;) {
        if(cancelled(c)) {final=NET_CANCELLED;goto done;}
        if(np_milliseconds()>=deadline) {final=NET_TIMEOUT;rc=MBEDTLS_ERR_SSL_TIMEOUT;goto done;}
        rc=mbedtls_ssl_handshake(&ssl);
        if(!rc) break;
        if(waiting(rc)) {usleep(4000);continue;}
        flags=mbedtls_ssl_get_verify_result(&ssl);
        if(rc==MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) final=NET_CERT_REJECTED;
        goto done;
    }
    flags=mbedtls_ssl_get_verify_result(&ssl);
    if(flags) {final=NET_CERT_REJECTED;goto done;}
    if(mode!=9 && mode!=11 && mode<12) diag_emit(DIAG_NET_TLS_HANDSHAKE_READY,0,0);
    phase(c,NET_HTTP,0,0);
    unsigned char random[16];char nonce[33],expected[100];
    if(np_random(random,sizeof(random))) {rc=-1;goto done;}
    for(unsigned i=0;i<16;++i) snprintf(nonce+2*i,3,"%02x",random[i]);
    if(mode>=8) {
        const char *target=mode==11 ? "/v1/session" : mode==8 ? "/v1/auth/qr" : mode==10 ? "/v1/auth/cancel" : "/v1/auth";
        char authorization[100]={0};
        if(token[0]) snprintf(authorization,sizeof(authorization),"Authorization: Bearer %s\r\n",token);
        if(mode==19)snprintf(request,sizeof(request),"GET /v1/covers?request_id=%s&appid=%u HTTP/1.1\r\nHost: %s\r\n%sContent-Length: 0\r\nConnection: close\r\nUser-Agent: PS5Steam/1\r\n\r\n",nonce,cover_appid,PS5PCGL_TLS_NAME,authorization);
        else if((mode>=12 && mode<=15)) snprintf(request,sizeof(request),"%s %s?request_id=%s&limit=32%s%s HTTP/1.1\r\nHost: %s\r\n%sContent-Length: 0\r\nConnection: close\r\nUser-Agent: PS5Steam/1\r\n\r\n",mode==14?"POST":"GET",mode>=14?"/v1/playtime":mode==13?"/v1/catalog":"/v1/licenses",nonce,ownership_cursor[0]?"&cursor=":"",ownership_cursor,PS5PCGL_TLS_NAME,authorization);
        else if(mode==11 || mode==16 || mode==17 || mode==18) snprintf(request,sizeof(request),"%s /v1/session%s?request_id=%s HTTP/1.1\r\nHost: %s\r\n%sContent-Length: 0\r\nConnection: close\r\nUser-Agent: PS5Steam/1\r\n\r\n",mode>=16?"POST":"GET",mode==16?"/retry":mode==17?"/cancel":mode==18?"/logout":"",nonce,PS5PCGL_TLS_NAME,authorization);
        else snprintf(request,sizeof(request),"%s %s?request_id=%s&attempt_id=%s HTTP/1.1\r\nHost: %s\r\n%sContent-Length: 0\r\nConnection: close\r\nUser-Agent: PS5Steam/1\r\n\r\n",mode==9 ? "GET" : "POST",target,nonce,attempt,PS5PCGL_TLS_NAME,authorization);
        memset(authorization,0,sizeof(authorization));
    }
    else if(mode>=4) {
        const char *target=mode==4 ? "/v1/pairings" : mode==6 ? "/v1/pairings/revoke" : "/v1/session";
        char authorization[100]={0};
        if(mode!=7 && token[0]) snprintf(authorization,sizeof(authorization),"Authorization: Bearer %s\r\n",token);
        snprintf(request,sizeof(request),"%s %s?request_id=%s HTTP/1.1\r\nHost: %s\r\n%sContent-Length: 0\r\nConnection: close\r\nUser-Agent: PS5Steam/1\r\n\r\n",mode==4||mode==6 ? "POST" : "GET",target,nonce,PS5PCGL_TLS_NAME,authorization);
        memset(authorization,0,sizeof(authorization));
    }
    else if(mode==3) snprintf(request,sizeof(request),"GET /v1/fixtures/library?request_id=%s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nUser-Agent: PS5Steam/1\r\n\r\n",nonce,PS5PCGL_TLS_NAME);
    else snprintf(request,sizeof(request),"GET /v1/health?nonce=%s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nUser-Agent: PS5Steam/1\r\n\r\n",nonce,PS5PCGL_TLS_NAME);
    snprintf(expected,sizeof(expected),"PS5STEAM/1 %s READY\n",nonce);
    size_t sent=0,request_len=strlen(request);
    while(sent<request_len) {
        if(cancelled(c)) {final=NET_CANCELLED;goto done;}
        if(np_milliseconds()>=deadline) {final=NET_TIMEOUT;rc=MBEDTLS_ERR_SSL_TIMEOUT;goto done;}
        rc=mbedtls_ssl_write(&ssl,(unsigned char *)request+sent,request_len-sent);
        if(waiting(rc)) {usleep(4000);continue;}
        if(rc<=0) goto done;
        sent+=(size_t)rc;
    }
    size_t capacity=mode==19 ? CONTRACT_MAX_HEADER_BYTES+COVER_MAX_BYTES+80 : mode>=3 ? CONTRACT_MAX_HEADER_BYTES+CONTRACT_MAX_BODY_BYTES : 2048;
    buffer=memory_alloc(capacity+1);if(!buffer) {rc=ENOMEM;goto done;}
    size_t used=0;buffer[0]=0;
    for(;;) {
        if(cancelled(c)) {final=NET_CANCELLED;goto done;}
        if(np_milliseconds()>=deadline) {final=NET_TIMEOUT;rc=MBEDTLS_ERR_SSL_TIMEOUT;goto done;}
        if(used==capacity) {final=NET_BAD_RESPONSE;goto done;}
        rc=mbedtls_ssl_read(&ssl,(unsigned char *)buffer+used,capacity-used);
        if(waiting(rc)) {usleep(4000);continue;}
        if(rc<=0) {final=NET_BAD_RESPONSE;goto done;}
        if(mode!=19&&memchr(buffer+used,0,(size_t)rc)) {final=NET_BAD_RESPONSE;goto done;}
        used+=(size_t)rc;buffer[used]=0;
        const char *body=NULL;size_t body_size=0;int http_status=0;
        int parsed=response(buffer,used,mode==19 ? 2 : mode==3 || mode==5 || mode>=7,&body,&body_size,&http_status);
        if(parsed<0) {final=NET_BAD_RESPONSE;goto done;}
        if(parsed==1) {
            if(mode==19){
                char prefix[80];int n=snprintf(prefix,sizeof(prefix),"PS5COVER/1 %s %u\n",nonce,cover_appid);
                if(n<1||body_size<=(size_t)n||memcmp(body,prefix,(size_t)n)){final=NET_BAD_RESPONSE;goto done;}
                uint32_t *image=memory_alloc(COVER_PIXELS*sizeof(uint32_t));
                if(!image||cover_image_decode((const unsigned char *)body+n,body_size-(size_t)n,image)){memory_free(image);final=NET_BAD_RESPONSE;goto done;}
                pthread_mutex_lock(&c->lock);
                if(c->login_generation==login_generation&&!cancelled(c)){
                    cover_store_locked(c,cover_appid,image,COVER_READY,0,0);image=NULL;
                }
                pthread_mutex_unlock(&c->lock);memory_free(image);
            }else if(mode==18){
                ContractMessage message;rc=contract_decode(body,body_size,nonce,&message);
                if(rc||message.is_fixture||http_status!=200||message.kind!=CONTRACT_AUTH||message.auth_state!=0){final=NET_BAD_RESPONSE;goto done;}
                if(pairing_logout_finish(c->credential_directory)){rc=errno;goto done;}
                pthread_mutex_lock(&c->lock);wipe_account_locked(c,LOGOUT_COMPLETE);c->status.pairing=PAIR_REVOKED;pthread_mutex_unlock(&c->lock);
                diag_emit(DIAG_AUTH_STATE,0,0);diag_emit(DIAG_PAIR_STATE,PAIR_REVOKED,0);
            }else if((mode>=12 && mode<=15)) {
                ContractMessage message;rc=contract_decode(body,body_size,nonce,&message);
                if(rc||message.is_fixture){final=NET_BAD_RESPONSE;goto done;}
                pthread_mutex_lock(&c->lock);
                if(c->login_generation!=login_generation||cancelled(c)||!c->ownership_loading){pthread_mutex_unlock(&c->lock);final=NET_CANCELLED;goto done;}
                if(message.kind==CONTRACT_ERROR) {
                    int failure=library_http_error(message.error_code,http_status);
                    c->status.licenses_failure=failure;
                    if(failure==LIBERR_SESSION||failure==LIBERR_PAIRING)library_auth_locked(c,failure==LIBERR_PAIRING);
                    else if(failure==LIBERR_STEAM||failure==LIBERR_RATE){
                        uint64_t now=np_milliseconds();
                        c->ownership_cooldown=now+message.retry_after_ms;
                        if(c->status.licenses_retries<LIBRARY_MAX_RETRIES&&c->ownership_cooldown<c->ownership_deadline){
                            ++c->status.licenses_retries;c->ownership_next=c->ownership_cooldown;
                            if(mode==14)c->ownership_mode=15;
                            diag_emit(DIAG_LIBRARY_RETRY,failure,(int)c->status.licenses_retries);
                        }else library_fail_locked(c,failure,http_status);
                    }else library_fail_locked(c,failure,http_status);
                    pthread_mutex_unlock(&c->lock);final=NET_READY;rc=0;break;
                }
                NetworkStatus *incoming=&c->incoming;
                uint32_t received=incoming->licenses_fetched;
                if(http_status!=200||message.kind!=(mode>=14?CONTRACT_PLAYTIME_PAGE:mode==13?CONTRACT_CATALOG_PAGE:CONTRACT_LICENSES_PAGE)||message.offset!=received||
                   strcmp(message.steam_id,c->status.auth_steam_id)||
                   (received && (strcmp(message.snapshot_id,c->ownership_snapshot)||message.total_count!=incoming->licenses_total||
                    message.package_count!=incoming->licenses_packages||message.synchronized_at!=incoming->licenses_sync))||
                   (received&&message.license_count&&(mode>=13?c->incoming_apps[received-1].appid:c->incoming_ids[received-1])>=(mode>=13?message.apps[0].appid:message.appids[0]))) {
                    pthread_mutex_unlock(&c->lock);final=NET_BAD_RESPONSE;goto done;
                }
                if(mode>=13&&received&&(memcmp(incoming->catalog_counts,message.counts,sizeof(message.counts))||incoming->catalog_missing_names!=message.missing_names)) {
                    pthread_mutex_unlock(&c->lock);final=NET_BAD_RESPONSE;goto done;
                }
                if(mode>=14&&received&&(memcmp(incoming->playtime_counts,message.playtime_counts,sizeof(message.playtime_counts))||incoming->playtime_ready!=message.playtime_ready||incoming->playtime_sync!=message.playtime_sync)){
                    pthread_mutex_unlock(&c->lock);final=NET_BAD_RESPONSE;goto done;
                }
                if(mode>=14){memcpy(incoming->playtime_counts,message.playtime_counts,sizeof(message.playtime_counts));incoming->playtime_ready=message.playtime_ready;incoming->playtime_sync=message.playtime_sync;}
                if(mode>=13){
                    if(!received&&!c->incoming_apps) {
                        c->incoming_apps=memory_alloc((message.total_count?message.total_count:1)*sizeof(ContractApp));
                        if(c->incoming_apps)c->incoming_capacity=message.total_count?message.total_count:1;
                        if(!c->incoming_apps){pthread_mutex_unlock(&c->lock);rc=ENOMEM;goto done;}
                    }
                    memcpy(c->incoming_apps+received,message.apps,message.license_count*sizeof(ContractApp));
                    memcpy(incoming->catalog_counts,message.counts,sizeof(message.counts));incoming->catalog_missing_names=message.missing_names;}
                memcpy(c->ownership_snapshot,message.snapshot_id,33);memcpy(c->ownership_cursor,message.next_cursor,33);
                memcpy(c->incoming_ids+received,message.appids,message.license_count*sizeof(uint32_t));
                incoming->licenses_fetched=received+message.license_count;incoming->licenses_total=message.total_count;
                incoming->licenses_packages=message.package_count;incoming->licenses_sync=message.synchronized_at;
                c->status.sync_fetched=incoming->licenses_fetched;c->status.sync_total=incoming->licenses_total;c->status.sync_step=NET_SYNC_APPS;
                if(!committed(c)){c->status.licenses_fetched=incoming->licenses_fetched;c->status.licenses_total=incoming->licenses_total;}
                ++c->status.revision;
                c->ownership_next=np_milliseconds();
                diag_emit(mode>=13?DIAG_CATALOG_PAGE:DIAG_LICENSES_PAGE,(int)incoming->licenses_fetched,(int)message.total_count);
                if(!message.next_cursor[0]) {
                    if(mode>=13) {
                        uint32_t counts[6]={0},missing=0;
                        for(uint32_t i=0;i<message.total_count;++i){++counts[c->incoming_apps[i].app_type];missing+=!c->incoming_apps[i].name[0];}
                        if(memcmp(counts,message.counts,sizeof(counts))||missing!=message.missing_names){pthread_mutex_unlock(&c->lock);final=NET_BAD_RESPONSE;goto done;}
                    }
                    if(mode>=14){
                        uint32_t known=0,zero=0;
                        for(uint32_t i=0;i<message.total_count;++i){known+=c->incoming_apps[i].has_playtime;zero+=c->incoming_apps[i].has_playtime&&!c->incoming_apps[i].playtime_minutes;}
                        if(known!=message.playtime_counts[0]||zero!=message.playtime_counts[1]||message.total_count-known!=message.playtime_counts[2]){pthread_mutex_unlock(&c->lock);final=NET_BAD_RESPONSE;goto done;}
                        diag_emit(DIAG_PLAYTIME_COMPLETE,(int)known,(int)(message.total_count-known));diag_emit(DIAG_PLAYTIME_ZERO,(int)zero,0);diag_emit(DIAG_PLAYTIME_STATE,message.playtime_ready,0);
                    }
                    if(mode>=13){
                        MetadataSnapshot data={.apps=c->incoming_apps,.count=incoming->licenses_total,.packages=incoming->licenses_packages,
                            .missing_names=incoming->catalog_missing_names,.show_playtime=mode>=14,.playtime_ready=incoming->playtime_ready,
                            .synchronized_at=incoming->licenses_sync,.playtime_sync=incoming->playtime_sync};
                        time_t now=time(NULL);data.updated_at=now>0&&(uint64_t)now<=253402300799ULL?(uint64_t)now:0;
                        memcpy(data.counts,incoming->catalog_counts,sizeof(data.counts));memcpy(data.playtime_counts,incoming->playtime_counts,sizeof(data.playtime_counts));
                        c->incoming_apps=NULL;c->incoming_capacity=0;
                        char owner[21];memcpy(owner,c->status.auth_steam_id,sizeof(owner));
                        pthread_mutex_unlock(&c->lock);
                        CatalogBuild build;
                        if(catalog_build(c,PROVIDER_STEAM,data.apps,data.count,&build)){memory_free(data.apps);rc=ENOMEM;goto done;}
                        int error=metadata_cache_save(c->credential_directory,owner,cache_binding,&data)?(errno?errno:EIO):0;
                        pthread_mutex_lock(&c->lock);
                        if(c->login_generation!=login_generation||cancelled(c)||!c->ownership_loading||strcmp(owner,c->status.auth_steam_id)){
                            pthread_mutex_unlock(&c->lock);catalog_build_release(&build);memory_free(data.apps);final=NET_CANCELLED;goto done;
                        }
                        if(apply_metadata_locked(c,&data,PROVIDER_STEAM,&build,0)){pthread_mutex_unlock(&c->lock);rc=ENOMEM;goto done;}
                        c->status.metadata_error=error;
                        c->metadata_checked=1;memcpy(c->metadata_owner,owner,sizeof(owner));memcpy(c->metadata_binding,cache_binding,65);
                        diag_emit(error?DIAG_METADATA_FAILED:DIAG_METADATA_SAVED,error?2:(int)data.count,error);
                    }else{
                        clear_owned_locked(c);c->status.catalog=0;c->status.show_playtime=0;
                        c->status.licenses_total=c->status.licenses_fetched=incoming->licenses_total;c->status.licenses_packages=incoming->licenses_packages;
                        c->status.licenses_sync=incoming->licenses_sync;c->status.licenses_state=2;c->status.licenses_page=0;
                        c->status.licenses_pages=message.total_count?(message.total_count+31)/32:1;c->status.licenses_count=message.total_count<32?message.total_count:32;
                        memcpy(c->owned_ids,c->incoming_ids,message.total_count*sizeof(uint32_t));memcpy(c->status.licenses_ids,c->owned_ids,c->status.licenses_count*sizeof(uint32_t));
                    }
                    c->ownership_loading=0;c->ownership_cooldown=0;c->status.refresh_state=REFRESH_IDLE;c->status.licenses_failure=c->status.licenses_error=0;
                    clear_incoming_locked(c);
                    diag_emit(mode>=13?DIAG_CATALOG_COMPLETE:DIAG_LICENSES_COMPLETE,(int)message.total_count,(int)message.package_count);
                }
                pthread_mutex_unlock(&c->lock);
            } else if(mode>=8) {
                ContractMessage message;SteamQRCode qr={0};
                rc=contract_decode(body,body_size,nonce,&message);
                if(rc || message.is_fixture) {final=NET_BAD_RESPONSE;goto done;}
                pthread_mutex_lock(&c->lock);
                if(c->login_generation!=login_generation || cancelled(c)) {pthread_mutex_unlock(&c->lock);final=NET_CANCELLED;goto done;}
                pthread_mutex_unlock(&c->lock);
                if(message.kind==CONTRACT_ERROR && http_status>=400) {
                    pthread_mutex_lock(&c->lock);
                    if(c->login_generation==login_generation) {
                        c->status.auth_error=!strcmp(message.error_code,"STALE_ATTEMPT") ? 1 :
                            !strcmp(message.error_code,"RATE_LIMITED") ? 2 : !strcmp(message.error_code,"PAIRING_REQUIRED") ? 3 : 4;
                        if(c->status.auth_error==2) c->status.auth_cooldown_until=np_milliseconds()+message.retry_after_ms;
                        if(c->status.auth_error==3) c->status.pairing=PAIR_DENIED;
                        c->status.auth_present=1;c->status.auth_state=9;c->auto_poll=0;c->session_watch=0;c->status.auth_cancel_pending=0;
                        memset(&c->status.qr,0,sizeof(c->status.qr));memset(c->status.auth_steam_id,0,21);memset(c->status.auth_display_name,0,sizeof(c->status.auth_display_name));
                    }
                    pthread_mutex_unlock(&c->lock);
                    pthread_mutex_lock(&c->lock);clear_owned_locked(c);clear_incoming_locked(c);c->metadata_checked=0;c->status.licenses_state=c->status.licenses_count=0;pthread_mutex_unlock(&c->lock);
                    diag_emit(DIAG_AUTH_STATE,9,0);
                } else {
                    if(http_status!=200 || message.kind!=CONTRACT_AUTH ||
                       ((mode!=11 && mode!=16 && mode!=17) && message.auth_state!=3 && message.auth_state!=7 && message.auth_state!=8 && strcmp(message.attempt_id,attempt))) {final=NET_BAD_RESPONSE;goto done;}
                    if(message.auth_state==1 && steam_qr_generate(message.challenge_uri,&qr)) {final=NET_BAD_RESPONSE;goto done;}
                    pthread_mutex_lock(&c->lock);
                    if(c->login_generation!=login_generation || cancelled(c)) {pthread_mutex_unlock(&c->lock);final=NET_CANCELLED;goto done;}
                    int changed=!c->status.auth_present || c->status.auth_state!=message.auth_state || c->status.auth_cancel_pending;
                    int new_qr=qr.size && (!c->status.qr.size || memcmp(&c->status.qr,&qr,sizeof(qr)));
                    if((mode==11 || mode==16 || mode==17 || mode==18) && (message.auth_state==1 || message.auth_state==2)) {
                        if(strcmp(c->status.auth_attempt,message.attempt_id)) c->login_deadline=np_milliseconds()+PS5PCGL_QR_TIMEOUT_MS;
                        memcpy(c->status.auth_attempt,message.attempt_id,33);
                    }
                    if(message.auth_state!=3||strcmp(c->status.auth_steam_id,message.steam_id)){
                        c->metadata_checked=0;clear_owned_locked(c);clear_incoming_locked(c);c->status.licenses_state=c->status.licenses_count=0;
                        c->status.metadata_updated_at=0;c->status.metadata_from_disk=0;
                    }
                    memcpy(c->status.auth_steam_id,message.steam_id,21);
                    c->status.auth_present=1;c->status.auth_state=message.auth_state;c->status.auth_poll_ms=message.poll_after_ms;
                    c->status.auth_expires_at=message.expires_at;c->status.qr=qr;
                    c->status.auth_error=0;c->status.auth_cancel_pending=0;c->status.auth_retries=0;
                    c->auto_poll=message.auth_state==1 || message.auth_state==2;
                    if(message.auth_state==3 || message.auth_state==7) {
                        c->session_watch=1;
                        c->session_next=np_milliseconds()+(message.auth_state==7 ? message.poll_after_ms : 2000);
                        if(message.auth_state==7 && !c->session_deadline)c->session_deadline=np_milliseconds()+300000;
                        if(message.auth_state==3)c->session_deadline=0;
                    }else c->session_watch=0;
                    if(message.auth_state!=3) {
                        memset(c->status.catalog_query,0,sizeof(c->status.catalog_query));
                        c->ownership_loading=0;c->status.licenses_state=0;c->status.licenses_count=0;
                        clear_owned_locked(c);clear_incoming_locked(c);
                    }
                    c->next_poll=np_milliseconds()+(message.poll_after_ms ? message.poll_after_ms : 1000);
                    pthread_mutex_unlock(&c->lock);
                    if(changed) diag_emit(DIAG_AUTH_STATE,message.auth_state,0);
                    if(new_qr) diag_emit(DIAG_AUTH_QR_READY,(int)qr.size,0);
                    if(message.auth_state==3&&cache_binding[0])load_metadata(c,cache_binding,login_generation);
                }
            } else if(mode==4 || mode==6) {
                snprintf(expected,sizeof(expected),"PS5PAIR/1 %s %s\n",nonce,mode==6 ? "REVOKED" : "PAIRED");
                int state=mode==6 ? PAIR_REVOKED : PAIR_GRANTED;
                char code[7]={0};
                if(mode==4 && (body_size!=strlen(expected)||memcmp(body,expected,body_size))) {
                    snprintf(expected,sizeof(expected),"PS5PAIR/1 %s PENDING ",nonce);
                    size_t prefix=strlen(expected);
                    if(body_size!=prefix+7 || memcmp(body,expected,prefix) || body[prefix+6]!='\n') {final=NET_BAD_RESPONSE;goto done;}
                    for(unsigned i=0;i<6;++i) if(body[prefix+i]<'0'||body[prefix+i]>'9') {final=NET_BAD_RESPONSE;goto done;}
                    memcpy(code,body+prefix,6);state=PAIR_PENDING;
                } else if(body_size!=strlen(expected)||memcmp(body,expected,body_size)) {final=NET_BAD_RESPONSE;goto done;}
                if(mode==6 && pairing_clear(c->credential_directory)) {final=NET_ERROR;rc=errno;goto done;}
                pthread_mutex_lock(&c->lock);c->status.pairing=state;memcpy(c->status.pairing_code,code,7);pthread_mutex_unlock(&c->lock);
                diag_emit(DIAG_PAIR_STATE,state,0);
            } else if(mode==5 || mode==7) {
                ContractMessage message;
                rc=contract_decode(body,body_size,nonce,&message);
                int allowed=!rc && http_status==200 && message.kind==CONTRACT_AUTH && !message.is_fixture;
                int denied=!rc && http_status==403 && message.kind==CONTRACT_ERROR && !strcmp(message.error_code,"PAIRING_REQUIRED");
                if((mode==7 && !denied)||(!allowed&&!denied)) {final=NET_BAD_RESPONSE;goto done;}
                pthread_mutex_lock(&c->lock);c->status.pairing=allowed ? PAIR_GRANTED : PAIR_DENIED;pthread_mutex_unlock(&c->lock);
                diag_emit(DIAG_PAIR_STATE,allowed ? PAIR_GRANTED : PAIR_DENIED,0);
            } else if(mode==3) {
                ContractMessage message;
                rc=contract_decode(body,body_size,nonce,&message);
                if(rc || http_status!=200 || message.kind!=CONTRACT_LIBRARY_PAGE || !message.is_fixture ||
                   strcmp(message.steam_id,"76561198000000001")) {final=NET_BAD_RESPONSE;if(!rc) rc=-http_status;goto done;}
                unsigned zero=0,unknown=0;
                for(unsigned i=0;i<message.game_count;++i) {
                    if(!message.games[i].has_playtime) ++unknown;
                    else if(!message.games[i].playtime_minutes) ++zero;
                }
                pthread_mutex_lock(&c->lock);
                c->status.contract_ok=1;c->status.contract_items=message.game_count;
                c->status.contract_zero_minutes=zero;c->status.contract_unknown_minutes=unknown;
                pthread_mutex_unlock(&c->lock);
                diag_emit(DIAG_CONTRACT_LIBRARY,(int)message.game_count,CONTRACT_API_VERSION);
                diag_emit(DIAG_CONTRACT_PLAYTIME,(int)zero,(int)unknown);
                diag_emit(DIAG_CONTRACT_IDENTITY,1,0);
            } else if(body_size!=strlen(expected) || memcmp(body,expected,body_size)) {final=NET_BAD_RESPONSE;goto done;}
            final=NET_READY;rc=0;break;
        }
    }
done:
    if(mode>=8&&mode!=19){
        pthread_mutex_lock(&c->lock);int purge=c->login_generation==login_generation&&(c->status.auth_state==8||c->status.pairing==PAIR_DENIED);pthread_mutex_unlock(&c->lock);
        if(purge){int error=metadata_cache_clear(c->credential_directory)?(errno?errno:EIO):0;diag_emit(error?DIAG_METADATA_FAILED:DIAG_METADATA_CLEARED,error?3:0,error);}
    }
    if(buffer) memset(buffer,0,strlen(buffer));
    memset(token,0,sizeof(token));memset(request,0,sizeof(request));
    memory_free(buffer);
    np_close(fd);
    mbedtls_ssl_free(&ssl);mbedtls_ssl_config_free(&config);mbedtls_x509_crt_free(&ca);
    mbedtls_ctr_drbg_free(&drbg);mbedtls_entropy_free(&entropy);
    pthread_mutex_lock(&c->lock);
    if(mode<8 || c->login_generation==login_generation) {
        c->status.phase=final;c->status.result=rc;c->status.verify_flags=flags;
        c->status.elapsed_ms=(uint32_t)(np_milliseconds()-start);
        if((mode>=12 && mode<=15) && final!=NET_READY && final!=NET_CANCELLED) {
            int failure=rc==ENOMEM?LIBERR_MEMORY:final==NET_TIMEOUT?LIBERR_TIMEOUT:final==NET_CERT_REJECTED?LIBERR_CERTIFICATE:
                final==NET_BAD_RESPONSE?(c->incoming.licenses_fetched?LIBERR_INCOMPLETE:LIBERR_RESPONSE):LIBERR_SERVICE;
            library_fail_locked(c,failure,final);
        }
        if(mode==18&&c->status.logout_state!=LOGOUT_COMPLETE)c->status.logout_state=LOGOUT_ERROR;
        if(mode>=8 && mode!=18 && mode!=19 && (mode<=11 || mode>=16) && final!=NET_READY && final!=NET_CANCELLED) {
            memset(&c->status.qr,0,sizeof(c->status.qr));memset(c->status.auth_steam_id,0,21);memset(c->status.auth_display_name,0,sizeof(c->status.auth_display_name));
            if((mode==9 || (mode==11 && c->session_watch)) && (final==NET_ERROR || final==NET_TIMEOUT) && c->status.auth_retries<3) {
                ++c->status.auth_retries;c->next_poll=np_milliseconds()+((uint64_t)PS5PCGL_QR_RETRY_BASE_MS<<c->status.auth_retries);c->session_next=c->next_poll;
            } else {c->auto_poll=0;c->session_watch=0;c->status.auth_present=1;c->status.auth_state=9;c->status.auth_cancel_pending=0;diag_emit(DIAG_AUTH_STATE,9,0);}
        }
    }
    if(mode==19&&c->login_generation==login_generation&&!cancelled(c)){
        if(final!=NET_READY){
            cover_failure_locked(c,cover_appid);
        }
        ++c->cover_revision;diag_emit(DIAG_COVER_RESULT,final==NET_READY?COVER_READY:COVER_UNAVAILABLE,final);
    }
    if(c->status.auth_state!=3)memset(c->status.catalog_query,0,sizeof(c->status.catalog_query));
    c->status.busy=0;++c->status.revision;
    pthread_mutex_unlock(&c->lock);
}

#if PS5PCGL_BACKEND_NATIVE
static void large_fail_locked(NetworkClient *c,uint32_t appid,int kind);
#include "steam_backend.h"
static void call_deadline(struct timespec *at,unsigned ms);
static void cover_worker_wait(pthread_cond_t *cond,pthread_mutex_t *lock){
    unsigned ms=steam_http_worker_idle_ms();
    if(ms){struct timespec at;call_deadline(&at,ms);pthread_cond_timedwait(cond,lock,&at);}
    else pthread_cond_wait(cond,lock);
}
/* ---- Cover fetchers (docs/GAME_COVERS.md "Równoległe pobieranie", "Pobierz wszystkie okładki", "Wyczyść cache") ----
 * NETWORK_COVER_FETCHERS threads beside the images worker: the prefetch list first (the rows the UI is about to show,
 * visible first), then the bulk download, each thumbnail through thumb_fetch (disk, else network + disk). The images
 * worker keeps the selected cover, large covers and the picker; an item in flight on one side is never started on the
 * other. Results of an earlier owner (generation) or a cancelled bulk (epoch) are dropped. */
enum {FETCH_NONE,FETCH_PREFETCH,FETCH_BULK,FETCH_LIST,FETCH_CLEAR};
static int cover_inflight_locked(const NetworkClient *c,uint32_t appid)
{
    if(c->status.busy&&c->status.mode==19&&c->cover_job==appid)return 1;
    for(unsigned i=0;i<c->fetchers_started;++i)if(c->fetchers[i].appid==appid)return 1;
    return 0;
}
static int cover_held_locked(const NetworkClient *c,uint32_t appid,uint64_t now)
{
    for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i)if(c->covers[i].appid==appid)return c->covers[i].state==COVER_READY||(c->covers[i].state==COVER_UNAVAILABLE&&now<c->covers[i].until);
    return 0;
}
static void bulk_release_locked(NetworkClient *c){memory_free(c->bulk);c->bulk=NULL;c->bulk_count=c->bulk_next=0;c->bulk_listed=c->bulk_listing=0;}
/* The bulk download ends (DONE / CANCELLED): fetchers on its items stop, the id list is freed. */
static void bulk_end_locked(NetworkClient *c,int state)
{
    if(c->bulk_state!=NET_BULK_RUNNING)return;
    c->bulk_state=state;++c->bulk_epoch;bulk_release_locked(c);
    for(unsigned i=0;i<c->fetchers_started;++i)if(c->fetchers[i].appid&&c->fetchers[i].bulk)atomic_store(&c->fetchers[i].cancel,1);
    diag_emit(DIAG_STEAM_RESULT,41,(int)(c->bulk_done>8388608u?8388608u:c->bulk_done));   /* covers present after the bulk download */
    diag_emit(DIAG_STEAM_RESULT,42,(int)(c->bulk_failed>8388608u?8388608u:c->bulk_failed));
}
static void bulk_finish_locked(NetworkClient *c)
{
    if(c->bulk_state!=NET_BULK_RUNNING||!c->bulk_listed||c->bulk_next<c->bulk_count)return;
    for(unsigned i=0;i<c->fetchers_started;++i)if(c->fetchers[i].appid&&c->fetchers[i].bulk)return;
    bulk_end_locked(c,NET_BULK_DONE);
}
static int fetch_pick_locked(NetworkClient *c,CoverFetcher *f)
{
    if(c->clear_requested){c->clear_requested=0;return FETCH_CLEAR;}
    uint64_t now=np_milliseconds();
    for(unsigned i=0;i<c->prefetch_count;++i){uint32_t id=c->prefetch[i];
        if(!id||cover_held_locked(c,id,now)||cover_inflight_locked(c,id))continue;
        f->appid=id;f->bulk=0;f->generation=c->login_generation;job_owner_locked(c,id,f->owner);atomic_store(&f->cancel,0);return FETCH_PREFETCH;}
    if(c->bulk_state!=NET_BULK_RUNNING)return FETCH_NONE;
    if(!c->bulk_listed){if(c->bulk_listing)return FETCH_NONE;c->bulk_listing=1;f->epoch=c->bulk_epoch;return FETCH_LIST;}
    while(c->bulk_next<c->bulk_count){uint32_t id=c->bulk[c->bulk_next++];if(!id)continue;
        if(cover_inflight_locked(c,id)){++c->bulk_done;continue;}   /* the other side stores it on the disk */
        f->appid=id;f->bulk=1;f->epoch=c->bulk_epoch;f->generation=c->login_generation;job_owner_locked(c,id,f->owner);atomic_store(&f->cancel,0);return FETCH_BULK;}
    bulk_finish_locked(c);return FETCH_NONE;
}
static int id_compare(const void *a,const void *b){uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;return x<y?-1:x>y;}
/* Covers already on the disk count as done before anything is fetched (one index read per provider). */
static void fetch_list(NetworkClient *c,CoverFetcher *f)
{
    unsigned counts[PROVIDER_COUNT]={0};uint32_t *lists[PROVIDER_COUNT]={0};
    for(unsigned p=0;p<PROVIDER_COUNT;++p){
        if(!(lists[p]=memory_alloc((size_t)COVER_DISK_SLOTS*sizeof(uint32_t))))break;
        if(cover_cache_list(c->credential_directory,p,COVER_KIND_THUMB,lists[p],COVER_DISK_SLOTS,&counts[p]))counts[p]=0;
        /* Automatic SteamGridDB covers: a GOG/Epic thumbnail whose decision is still open (or that must go back to the
         * provider's) is fetched again (auto_cover), not counted as done. */
        if(p==PROVIDER_EPIC||p==PROVIDER_GOG){unsigned kept=0;uint32_t now=unix_now();for(unsigned i=0;i<counts[p];++i)if(auto_settled(c,lists[p][i],now))lists[p][kept++]=lists[p][i];counts[p]=kept;}
    }
    pthread_mutex_lock(&c->lock);
    if(c->bulk_state==NET_BULK_RUNNING&&c->bulk_epoch==f->epoch){
        for(uint32_t i=c->bulk_next;i<c->bulk_count;++i){uint32_t id=c->bulk[i];unsigned p=GAME_ID_PROVIDER(id);
            if(id&&p<PROVIDER_COUNT&&lists[p]&&bsearch(&id,lists[p],counts[p],sizeof(uint32_t),id_compare)){c->bulk[i]=0;++c->bulk_done;}}
        c->bulk_listed=1;c->bulk_listing=0;bulk_finish_locked(c);
    }
    pthread_cond_broadcast(&c->fetch_condition);pthread_mutex_unlock(&c->lock);
    for(unsigned p=0;p<PROVIDER_COUNT;++p)memory_free(lists[p]);
}
/* "Wyczyść cache": RAM thumbnails and large covers, the bulk download and every fetch in flight go; then the files. */
static void fetch_clear(NetworkClient *c)
{
    pthread_mutex_lock(&c->lock);
    ++c->login_generation;atomic_store(&c->cancelled,1);c->prefetch_count=0;bulk_end_locked(c,NET_BULK_CANCELLED);
    for(unsigned i=0;i<c->fetchers_started;++i)if(c->fetchers[i].appid)atomic_store(&c->fetchers[i].cancel,1);
    for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i){memory_free(c->covers[i].pixels);c->covers[i]=(CoverEntry){0};}
    c->cover_selected=c->cover_job=0;++c->cover_revision;
    memory_free(c->large_pixels);c->large_pixels=NULL;c->large_selected=c->large_job=0;c->large_kind=c->large_job_kind=0;c->large_state=COVER_NONE;
    memset(c->large_failed,0,sizeof(c->large_failed));
    pthread_mutex_unlock(&c->lock);
    int error=0;
    if(cover_cache_clear_all(c->credential_directory))error=errno?errno:EIO;
    if(metadata_cache_clear_all(c->credential_directory)&&!error)error=errno?errno:EIO;
    if(sgdb_match_clear(c->credential_directory)&&!error)error=errno?errno:EIO;   /* automatic SteamGridDB decisions: searched again */
    pthread_mutex_lock(&c->lock);
    c->clear_state=error?NET_CLEAR_FAILED:NET_CLEAR_DONE;c->clear_error=error;++c->cover_revision;
    diag_emit(DIAG_STEAM_RESULT,43,error>8388608?8388608:error);
    pthread_mutex_unlock(&c->lock);
}
static void *cover_fetcher(void *context)
{
    CoverFetcher *f=context;NetworkClient *c=f->client;
    steam_http_worker_begin();
    pthread_mutex_lock(&c->lock);
    while(!atomic_load(&c->stopping)){
        int work=fetch_pick_locked(c,f);
        if(work==FETCH_NONE){cover_worker_wait(&c->fetch_condition,&c->lock);continue;}
        pthread_mutex_unlock(&c->lock);
        if(work==FETCH_CLEAR){fetch_clear(c);pthread_mutex_lock(&c->lock);continue;}
        if(work==FETCH_LIST){fetch_list(c,f);pthread_mutex_lock(&c->lock);continue;}
        uint32_t appid=f->appid;uint32_t *image=memory_alloc(COVER_PIXELS*sizeof(uint32_t));int disk_hit=0,stage=0;CoverDecodeInfo decode={0};
        int rc=image?thumb_fetch(c,f->owner,appid,&f->cancel,image,&disk_hit,&stage,&decode):STEAM_IO_LIMIT;
        pthread_mutex_lock(&c->lock);
        int live=!atomic_load(&f->cancel)&&!atomic_load(&c->stopping)&&f->generation==c->login_generation;
        if(f->bulk){
            if(c->bulk_state==NET_BULK_RUNNING&&c->bulk_epoch==f->epoch&&rc!=STEAM_IO_CANCELLED){if(rc)++c->bulk_failed;else ++c->bulk_done;}
            /* A cover the screen waits for is published too (it was in flight here). */
            if(live&&!rc&&appid==c->cover_selected){cover_store_locked(c,appid,image,COVER_READY,0,0);image=NULL;}
        }else if(live&&rc!=STEAM_IO_CANCELLED){
            if(!rc){cover_store_locked(c,appid,image,COVER_READY,0,0);image=NULL;}
            else cover_store_locked(c,appid,NULL,COVER_UNAVAILABLE,np_milliseconds()+30000,1);
            if(appid==c->cover_selected)diag_emit(DIAG_COVER_RESULT,!rc?COVER_READY:COVER_UNAVAILABLE,native_phase(rc));
        }
        f->appid=0;f->bulk=0;memset(f->owner,0,sizeof(f->owner));bulk_finish_locked(c);
        pthread_mutex_unlock(&c->lock);memory_free(image);pthread_mutex_lock(&c->lock);
    }
    pthread_mutex_unlock(&c->lock);steam_http_worker_end();return NULL;
}
/* Starts the fetchers once (caller holds the lock). 0, or -1 when none could be started. */
static int fetchers_start_locked(NetworkClient *c)
{
    while(c->fetchers_started<NETWORK_COVER_FETCHERS){
        CoverFetcher *f=&c->fetchers[c->fetchers_started];f->client=c;atomic_init(&f->cancel,0);f->appid=0;
        pthread_attr_t attributes;if(pthread_attr_init(&attributes))break;
        int rc=pthread_attr_setstacksize(&attributes,1024*1024);if(!rc)rc=pthread_create(&f->thread,&attributes,cover_fetcher,f);pthread_attr_destroy(&attributes);
        if(rc){diag_emit(DIAG_NET_INIT_FAILED,15,rc);break;}
        ++c->fetchers_started;
    }
    return c->fetchers_started?0:-1;
}
static void fetchers_cancel_locked(NetworkClient *c)
{
    c->prefetch_count=0;bulk_end_locked(c,NET_BULK_CANCELLED);
    for(unsigned i=0;i<c->fetchers_started;++i)if(c->fetchers[i].appid)atomic_store(&c->fetchers[i].cancel,1);
}
#endif

/* Jobs (single slot) and native calls (FIFO) share the worker; when both
 * are pending they alternate so neither can starve the other. */
static void *worker(void *context)
{
    NetworkClient *c=context;
#if PS5PCGL_BACKEND_NATIVE
    steam_http_worker_begin();
#endif
    pthread_mutex_lock(&c->lock);
    while(!atomic_load(&c->stopping)) {
        while(!c->requested && !c->calls && !atomic_load(&c->stopping)){
#if PS5PCGL_BACKEND_NATIVE
            cover_worker_wait(&c->condition,&c->lock);
#else
            pthread_cond_wait(&c->condition,&c->lock);
#endif
        }
        if(atomic_load(&c->stopping)) break;
#if PS5PCGL_BACKEND_NATIVE
        if(c->calls&&(!c->requested||!c->last_was_call)){
            NetworkNativeCall *call=c->calls;c->calls=call->next;call->next=NULL;--c->call_count;call->state=NETWORK_CALL_RUNNING;c->last_was_call=1;
            int ready=native_call_ready_locked(c,call);c->call_running=1;
            pthread_mutex_unlock(&c->lock);
            int result=ready?perform_native_call(c,call):NETWORK_CALL_OFFLINE;
            pthread_mutex_lock(&c->lock);
            c->call_running=0;
            if(c->requested&&c->job_generation==c->login_generation&&!atomic_load(&c->stopping))atomic_store(&c->cancelled,0);
            call->result=result;call->state=NETWORK_CALL_DONE;pthread_cond_broadcast(&c->call_condition);
            continue;
        }
#endif
        c->last_was_call=0;
        if(!c->requested)continue;
        int mode=c->requested-1;c->requested=0;unsigned generation=c->job_generation;char attempt[33];memcpy(attempt,c->job_attempt,33);
        pthread_mutex_unlock(&c->lock);
#if PS5PCGL_BACKEND_NATIVE
        (void)perform;perform_native(c,mode,generation,attempt);
#else
        perform(c,mode,generation,attempt);
#endif
        pthread_mutex_lock(&c->lock);
    }
    /* Stopping: queued calls complete as cancelled so no waiter hangs. */
    while(c->calls){NetworkNativeCall *call=c->calls;c->calls=call->next;call->next=NULL;call->result=STEAM_IO_CANCELLED_CALL;call->state=NETWORK_CALL_DONE;}
    c->call_count=0;pthread_cond_broadcast(&c->call_condition);
    pthread_mutex_unlock(&c->lock);
#if PS5PCGL_BACKEND_NATIVE
    if(c->provider){c->provider_ops->destroy(c->provider);c->provider=NULL;}
    steam_http_worker_end();
#endif
    return NULL;
}

/* Stores live in the active private root (app_paths_init ran in main). */
NetworkClient *network_create(void) {return network_create_with_store(app_paths_private_root());}
NetworkClient *network_create_with_store(const char *directory)
{
    if(!directory || directory[0]!='/' || strlen(directory)>=1024) return NULL;
    NetworkClient *c=memory_calloc(1,sizeof(*c));if(!c) {diag_emit(DIAG_NET_INIT_FAILED,10,errno);return NULL;}
    c->default_catalog_filter=-1;
    strcpy(c->credential_directory,directory);
#if PS5PCGL_BACKEND_NATIVE
    c->provider_ops=provider_steam_ops();(void)provider_register(c->provider_ops);
#endif
    int logout=0;
#if !PS5PCGL_BACKEND_NATIVE
    logout=pairing_logout_pending(directory);
#endif
    if(logout){c->status.auth_present=1;c->status.logout_state=logout<0?LOGOUT_ERROR:LOGOUT_PENDING;c->logout_requested=logout>0;}
    atomic_init(&c->cancelled,0);atomic_init(&c->stopping,0);atomic_init(&c->resolver,-1);
    int init_rc=pthread_mutex_init(&c->lock,NULL);if(init_rc) {diag_emit(DIAG_NET_INIT_FAILED,11,init_rc);memory_free(c);return NULL;}
    init_rc=pthread_cond_init(&c->condition,NULL);if(init_rc) {diag_emit(DIAG_NET_INIT_FAILED,12,init_rc);pthread_mutex_destroy(&c->lock);memory_free(c);return NULL;}
    init_rc=pthread_cond_init(&c->call_condition,NULL);if(init_rc) {diag_emit(DIAG_NET_INIT_FAILED,12,init_rc);pthread_cond_destroy(&c->condition);pthread_mutex_destroy(&c->lock);memory_free(c);return NULL;}
#if PS5PCGL_BACKEND_NATIVE
    init_rc=pthread_cond_init(&c->fetch_condition,NULL);if(init_rc) {diag_emit(DIAG_NET_INIT_FAILED,12,init_rc);pthread_cond_destroy(&c->call_condition);pthread_cond_destroy(&c->condition);pthread_mutex_destroy(&c->lock);memory_free(c);return NULL;}
#define FETCH_COND_DESTROY() pthread_cond_destroy(&c->fetch_condition)
#else
#define FETCH_COND_DESTROY() ((void)0)
#endif
    c->cover_limit=NETWORK_COVER_SLOTS;
    pthread_attr_t attributes;
    init_rc=pthread_attr_init(&attributes);if(init_rc) {
        diag_emit(DIAG_NET_INIT_FAILED,13,init_rc);FETCH_COND_DESTROY();
        pthread_cond_destroy(&c->call_condition);pthread_cond_destroy(&c->condition);pthread_mutex_destroy(&c->lock);memory_free(c);return NULL;
    }
    int rc=pthread_attr_setstacksize(&attributes,2*1024*1024);
    if(!rc) rc=pthread_create(&c->thread,&attributes,worker,c);
    pthread_attr_destroy(&attributes);
    if(rc) {
        diag_emit(DIAG_NET_INIT_FAILED,14,rc);FETCH_COND_DESTROY();
        pthread_cond_destroy(&c->call_condition);pthread_cond_destroy(&c->condition);pthread_mutex_destroy(&c->lock);memory_free(c);return NULL;
    }
    return c;
}
/* The scheduler owns retry policy and queued replacements. Generation changes
 * invalidate in-flight replies before an old QR can be published. */
static void queue_locked(NetworkClient *c,int mode,const char *attempt,unsigned generation)
{
    /* The running CM call still owns the transport cancellation flag. */
    if(!c->call_running)atomic_store(&c->cancelled,0);
    c->status.busy=1;c->status.phase=NET_DNS;c->status.mode=mode;
    c->status.result=0;c->status.verify_flags=0;c->status.elapsed_ms=0;++c->status.revision;
    c->job_generation=generation;
    memset(c->job_attempt,0,sizeof(c->job_attempt));
    snprintf(c->job_attempt,sizeof(c->job_attempt),"%s",attempt);
    c->requested=mode+1;pthread_cond_signal(&c->condition);
}
static void cancel_locked(NetworkClient *c,int state,int publish)
{
    if(c->status.auth_attempt[0] && (c->auto_poll || c->status.auth_state==1 || c->status.auth_state==2 || c->status.auth_state==9)) {
        memcpy(c->pending_cancel,c->status.auth_attempt,33);c->cancel_publish=publish;
    } else if(c->status.busy && c->status.mode==10 && c->job_attempt[0]) {
        memcpy(c->pending_cancel,c->job_attempt,33);c->cancel_publish=publish;
    }
    c->session_watch=0;c->session_deadline=0;
    c->ownership_loading=0;c->status.licenses_state=0;c->status.licenses_count=0;
    steam_clear_locked(c);clear_incoming_locked(c);c->metadata_checked=0;
    memset(c->status.catalog_query,0,sizeof(c->status.catalog_query));
    ++c->login_generation;atomic_store(&c->cancelled,1);c->auto_poll=0;c->pending_start=0;
    memset(&c->status.qr,0,sizeof(c->status.qr));memset(c->status.auth_steam_id,0,21);memset(c->status.auth_display_name,0,sizeof(c->status.auth_display_name));c->status.auth_present=1;c->status.auth_state=state;
    c->status.auth_cancel_pending=publish && c->pending_cancel[0];c->status.auth_retries=0;c->status.auth_error=0;
    parts_commit_locked(c);++c->status.revision;
}
#if PS5PCGL_BACKEND_NATIVE
static void playtime_tick_locked(NetworkClient *c,uint64_t now);
#endif
void network_login_tick(NetworkClient *c)
{
    if(!c) return;
    pthread_mutex_lock(&c->lock);uint64_t now=np_milliseconds();
    if(c->logout_requested&&!c->status.busy){c->logout_requested=0;queue_locked(c,18,"",c->login_generation);pthread_mutex_unlock(&c->lock);return;}
    if(c->status.logout_state==LOGOUT_PENDING||c->status.logout_state==LOGOUT_ERROR){pthread_mutex_unlock(&c->lock);return;}
    if(c->ownership_loading&&now>=c->ownership_deadline){library_fail_locked(c,LIBERR_TIMEOUT,NET_TIMEOUT);++c->status.revision;}
    if(c->session_watch && c->session_deadline && now>=c->session_deadline) {c->session_watch=0;c->status.auth_state=9;memset(c->status.auth_steam_id,0,21);memset(c->status.auth_display_name,0,sizeof(c->status.auth_display_name));++c->status.revision;diag_emit(DIAG_AUTH_STATE,9,0);}
    if(c->status.auth_state!=3)memset(c->status.catalog_query,0,sizeof(c->status.catalog_query));
    if(c->auto_poll && now>=c->login_deadline) {cancel_locked(c,6,0);diag_emit(DIAG_AUTH_STATE,6,0);}
    if(!c->status.busy) {
        if(c->pending_cancel[0]) {
            queue_locked(c,10,c->pending_cancel,c->cancel_publish ? c->login_generation : c->login_generation-1);
            c->pending_cancel[0]=0;
        } else if(c->pending_start) {
            unsigned char random[16];char id[33]={0};c->pending_start=0;
            if(np_random(random,16)) {c->status.auth_state=9;c->status.phase=NET_ERROR;++c->status.revision;}
            else {
                for(unsigned i=0;i<16;++i) snprintf(id+2*i,3,"%02x",random[i]);
                memcpy(c->status.auth_attempt,id,33);c->status.auth_cancel_pending=0;
                c->login_deadline=now+PS5PCGL_QR_TIMEOUT_MS;c->auto_poll=1;c->next_poll=now+1000;
                queue_locked(c,8,id,c->login_generation);diag_emit(DIAG_AUTH_STATE,2,0);
            }
        } else if(c->ownership_loading && now>=c->ownership_next && !(c->status.native_backend&&c->status.auth_state==7)) {
            /* A native retry needs the reconnected CM session; while it is
             * reconnecting the session watch below drives it instead. */
            if(c->status.native_backend&&c->status.auth_state!=3){library_fail_locked(c,c->status.licenses_failure?c->status.licenses_failure:LIBERR_STEAM,c->status.licenses_error?c->status.licenses_error:NET_ERROR);++c->status.revision;}
            else queue_locked(c,c->ownership_mode,c->status.auth_attempt,c->login_generation);
        }
        else if(c->auto_poll && now>=c->next_poll) queue_locked(c,9,c->status.auth_attempt,c->login_generation);
        else if(c->session_watch && now>=c->session_next) queue_locked(c,11,c->status.auth_attempt,c->login_generation);
    }
#if PS5PCGL_BACKEND_NATIVE
    playtime_tick_locked(c,now);   /* B3: playtime read after a Steam session */
#endif
    pthread_mutex_unlock(&c->lock);
}
int network_start(NetworkClient *c,int mode)
{
    if(!c || mode<0 || mode>18) return -1;
    if(mode==18)return network_logout(c);
    if(mode==10) {network_login_hide(c);return 0;}
    pthread_mutex_lock(&c->lock);
    if((c->status.logout_state==LOGOUT_PENDING||c->status.logout_state==LOGOUT_ERROR)&&mode>=4&&mode!=7){pthread_mutex_unlock(&c->lock);return -1;}
    if(mode==4&&c->status.logout_state==LOGOUT_COMPLETE)c->status.logout_state=LOGOUT_NONE;
    if((mode>=12 && mode<=15)) {
        if(np_milliseconds()<c->ownership_cooldown){pthread_mutex_unlock(&c->lock);return 1;}
        if(c->status.auth_state!=3){pthread_mutex_unlock(&c->lock);return -1;}
        if(c->status.busy||c->ownership_loading||c->pending_start||c->pending_cancel[0]){pthread_mutex_unlock(&c->lock);return 1;}
        clear_incoming_locked(c);
        c->session_watch=0;++c->login_generation;c->ownership_mode=mode;
        c->status.refresh_state=REFRESH_LOADING;c->status.sync_fetched=c->status.sync_total=0;c->status.sync_step=NET_SYNC_CONNECT;
        c->status.licenses_error=c->status.licenses_failure=0;c->status.licenses_retries=0;c->ownership_cooldown=0;
        if(!committed(c)){
            steam_clear_locked(c);c->status.catalog=mode>=13;c->status.show_playtime=mode>=14;c->status.playtime_ready=0;c->status.playtime_sync=0;memset(c->status.playtime_counts,0,sizeof(c->status.playtime_counts));
            c->status.catalog_filter=c->default_catalog_filter;c->status.catalog_matches=0;memset(c->status.catalog_counts,0,sizeof(c->status.catalog_counts));c->status.catalog_missing_names=0;
            c->status.licenses_state=1;c->status.licenses_fetched=c->status.licenses_total=c->status.licenses_count=0;
        }
        ++c->status.revision;c->ownership_loading=1;c->ownership_deadline=np_milliseconds()+600000;c->ownership_next=0;
        c->ownership_cursor[0]=c->ownership_snapshot[0]=0;
        queue_locked(c,c->ownership_mode,c->status.auth_attempt,c->login_generation);pthread_mutex_unlock(&c->lock);return 0;
    }
    if((mode==8 || mode==11 || mode==16) && np_milliseconds()<c->status.auth_cooldown_until) {pthread_mutex_unlock(&c->lock);return 1;}
    if(mode==8) {
        if(np_milliseconds()<c->status.auth_cooldown_until) {pthread_mutex_unlock(&c->lock);return 1;}
        cancel_locked(c,2,0);c->pending_start=1;c->status.auth_attempt[0]=0;
        pthread_mutex_unlock(&c->lock);np_abort_resolver(&c->resolver);network_login_tick(c);return 0;
    }
    if(c->status.busy || c->pending_start || c->pending_cancel[0]) {pthread_mutex_unlock(&c->lock);return 1;}
    if(mode==9 && (!c->status.auth_attempt[0] || c->status.auth_cancel_pending || c->status.auth_error)) {pthread_mutex_unlock(&c->lock);return -1;}
    if(mode<8) {
        c->status.pairing=PAIR_NONE;memset(c->status.pairing_code,0,7);
        c->status.contract_ok=c->status.contract_items=c->status.contract_zero_minutes=c->status.contract_unknown_minutes=0;
    }
    queue_locked(c,mode,c->status.auth_attempt,c->login_generation);
    pthread_mutex_unlock(&c->lock);return 0;
}
int network_logout(NetworkClient *c)
{
    if(!c)return -1;
    pthread_mutex_lock(&c->lock);
    if(c->status.logout_state==LOGOUT_PENDING&&c->status.busy){pthread_mutex_unlock(&c->lock);return 1;}
    ++c->login_generation;c->logout_requested=0;atomic_store(&c->cancelled,1);wipe_account_locked(c,LOGOUT_PENDING);
    pthread_mutex_unlock(&c->lock);np_abort_resolver(&c->resolver);
    if(
#if PS5PCGL_BACKEND_NATIVE
       0
#else
       pairing_logout_begin(c->credential_directory)
#endif
    ){
        pthread_mutex_lock(&c->lock);c->status.logout_state=LOGOUT_ERROR;c->status.result=errno;++c->status.revision;pthread_mutex_unlock(&c->lock);return -1;
    }
    pthread_mutex_lock(&c->lock);c->logout_requested=1;pthread_mutex_unlock(&c->lock);network_login_tick(c);return 0;
}
void network_cancel(NetworkClient *c)
{
    if(!c) return;
    atomic_store(&c->cancelled,1);np_abort_resolver(&c->resolver);
}
void network_login_hide(NetworkClient *c)
{
    if(!c) return;
    pthread_mutex_lock(&c->lock);
    c->session_watch=
#if PS5PCGL_BACKEND_NATIVE
        c->status.auth_state==3||c->status.auth_state==7;
#else
        0;
#endif
    if(c->status.auth_state==3 || c->status.auth_state==7 || c->status.auth_cancel_pending ||
       (!c->auto_poll && !c->pending_start && !(c->status.auth_state==9 && c->status.auth_attempt[0]))) {pthread_mutex_unlock(&c->lock);return;}
    cancel_locked(c,5,1);pthread_mutex_unlock(&c->lock);
    np_abort_resolver(&c->resolver);network_login_tick(c);
}
void network_licenses_page(NetworkClient *c,int delta)
{
    if(!c)return;pthread_mutex_lock(&c->lock);
    if(c->status.licenses_state==2) {
        if(delta<0&&c->status.licenses_page)c->status.licenses_page--;
        if(delta>0&&c->status.licenses_page+1<c->status.licenses_pages)c->status.licenses_page++;
        if(c->status.catalog){catalog_view_locked(c);++c->status.revision;pthread_mutex_unlock(&c->lock);return;}
        uint32_t offset=c->status.licenses_page*32,left=c->status.licenses_total-offset;
        c->status.licenses_count=left<32?left:32;
        memcpy(c->status.licenses_ids,c->owned_ids+offset,c->status.licenses_count*sizeof(uint32_t));++c->status.revision;
    }
    pthread_mutex_unlock(&c->lock);
}
int network_catalog_query(NetworkClient *c,const char *query)
{
    if(!c||!search_query_valid(query))return -1;pthread_mutex_lock(&c->lock);
    if(!catalog_ready_locked(c)){pthread_mutex_unlock(&c->lock);return -1;}   /* 7 offline and parts-only too (items 6, 15) */
    memset(c->status.catalog_query,0,sizeof(c->status.catalog_query));memcpy(c->status.catalog_query,query,strlen(query)+1);search_query_trim(c->status.catalog_query);
    c->status.licenses_page=0;catalog_view_locked(c);++c->status.revision;diag_emit(DIAG_SEARCH_APPLIED,(int)c->status.catalog_matches,(int)search_characters(c->status.catalog_query));pthread_mutex_unlock(&c->lock);return 0;
}
int network_catalog_sort(NetworkClient *c,int mode,uint32_t selected_appid)
{
    if(!c||mode<SORT_NAME_ASC||mode>=SORT_COUNT)return -1;
    pthread_mutex_lock(&c->lock);
    NetworkStatus *s=&c->status;
    if(!catalog_ready_locked(c)){pthread_mutex_unlock(&c->lock);return -1;}
    s->catalog_sort=mode;s->licenses_page=0;catalog_view_locked(c);
    int position=library_index_find(c->catalog_index,selected_appid),row=0;
    if(position>=0){s->licenses_page=(uint32_t)position/8;row=position%8;}
    catalog_view_locked(c);++s->revision;
    diag_emit(DIAG_SORT_APPLIED,mode,(int)s->catalog_matches);
    pthread_mutex_unlock(&c->lock);return row;
}
void network_catalog_default_sort(NetworkClient *c,int mode)
{
    if(!c||mode<SORT_NAME_ASC||mode>=SORT_COUNT)return;
    pthread_mutex_lock(&c->lock);c->default_catalog_sort=mode;
    if(!c->status.catalog)c->status.catalog_sort=mode;
    pthread_mutex_unlock(&c->lock);
}
void network_catalog_filter(NetworkClient *c)
{
    if(!c)return;pthread_mutex_lock(&c->lock);
    if(c->status.catalog&&c->status.licenses_state==2){c->status.catalog_filter++;
        if(c->status.catalog_filter>5)c->status.catalog_filter=-1;
        c->status.licenses_page=0;catalog_view_locked(c);++c->status.revision;}
    pthread_mutex_unlock(&c->lock);
}
_Static_assert(NETWORK_FILTER_NOT_GAMES==LIBRARY_FILTER_NOT_GAMES,"filter codes");
static int id_order(const void *a,const void *b){uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;return x<y?-1:x>y;}
/* owned_apps is strictly ascending by AppID (contract/metadata validation). */
static const ContractApp *owned_find_locked(const NetworkClient *c,uint32_t appid)
{
    size_t low=0,high=c->owned_apps?c->owned_capacity:0;
    while(low<high){size_t mid=low+(high-low)/2;uint32_t at=c->owned_apps[mid].appid;
        if(at==appid)return &c->owned_apps[mid];if(at<appid)low=mid+1;else high=mid;}
    return NULL;
}
int network_catalog_set_filter(NetworkClient *c,int filter)
{
    if(!c||filter<NETWORK_FILTER_NOT_GAMES||filter>5){errno=EINVAL;return -1;}
    pthread_mutex_lock(&c->lock);
    if(!catalog_ready_locked(c)){pthread_mutex_unlock(&c->lock);return -1;}
    if(c->status.catalog_filter!=filter){c->status.catalog_filter=filter;c->status.licenses_page=0;catalog_view_locked(c);++c->status.revision;}
    pthread_mutex_unlock(&c->lock);return 0;
}
int network_catalog_set_providers(NetworkClient *c,unsigned providers)
{
    if(!c||!(providers&LIBRARY_PROVIDERS_ALL)||(providers&~LIBRARY_PROVIDERS_ALL)){errno=EINVAL;return -1;}
    pthread_mutex_lock(&c->lock);
    if(!catalog_ready_locked(c)){pthread_mutex_unlock(&c->lock);return -1;}
    if(c->status.catalog_providers!=providers){c->status.catalog_providers=providers;c->status.licenses_page=0;catalog_view_locked(c);++c->status.revision;}
    pthread_mutex_unlock(&c->lock);return 0;
}
/* O14: type filter and provider mask in one step (a tab change usually moves both): one selection pass instead of
 * two, same result as set_filter then set_providers (page reset when either changes, nothing when neither does). */
int network_catalog_set_view(NetworkClient *c,int filter,unsigned providers)
{
    if(!c||filter<NETWORK_FILTER_NOT_GAMES||filter>5||!(providers&LIBRARY_PROVIDERS_ALL)||(providers&~(LIBRARY_PROVIDERS_ALL|LIBRARY_HIDE_FAMILY))){errno=EINVAL;return -1;}
    pthread_mutex_lock(&c->lock);
    if(!catalog_ready_locked(c)){pthread_mutex_unlock(&c->lock);return -1;}
    if(c->status.catalog_filter!=filter||c->status.catalog_providers!=providers){c->status.catalog_filter=filter;c->status.catalog_providers=providers;
        c->status.licenses_page=0;catalog_view_locked(c);++c->status.revision;}
    pthread_mutex_unlock(&c->lock);return 0;
}
static _Atomic(NetworkPlaytimeHook) playtime_hook;
void network_set_playtime_hook(NetworkPlaytimeHook hook){atomic_store(&playtime_hook,hook);}
int network_catalog_playtime_refresh(NetworkClient *c)
{
    if(!c){errno=EINVAL;return -1;}
    pthread_mutex_lock(&c->lock);uint32_t n=c->parts[PROVIDER_EPIC]?c->part_counts[PROVIDER_EPIC]:0;ContractApp *copy=n?memory_alloc((size_t)n*sizeof(*copy)):NULL;
    if(copy)memcpy(copy,c->parts[PROVIDER_EPIC],(size_t)n*sizeof(*copy));pthread_mutex_unlock(&c->lock);
    if(!n)return 1;if(!copy){errno=ENOMEM;return -1;}
    return network_catalog_attach(c,PROVIDER_EPIC,copy,n);
}
int network_catalog_attach(NetworkClient *c,unsigned provider,ContractApp *apps,uint32_t count)
{
    int error=EINVAL;
    if(!c||provider==PROVIDER_STEAM||provider>=PROVIDER_COUNT||(!apps&&count)||count>library_provider_limit(provider))goto fail;
    for(uint32_t i=0;i<count;++i)if(!game_id_valid(apps[i].appid)||GAME_ID_PROVIDER(apps[i].appid)!=provider)goto fail;
    {NetworkPlaytimeHook h=atomic_load(&playtime_hook);if(h&&provider==PROVIDER_EPIC&&count)(void)h(apps,count);}   /* Epic playtime (docs/PLAYTIME.md) */
    for(unsigned attempt=0;attempt<4;++attempt){
        CatalogBuild build;
        pthread_mutex_lock(&c->lock);
        /* Item 15: no Steam account is needed - without a committed catalog this part (with the other stored parts) becomes
         * the catalog. Only a Steam part whose account is not known (never kept: steam_drop_locked) waits. */
        if(c->steam_committed&&!catalog_ready_locked(c)){pthread_mutex_unlock(&c->lock);error=EAGAIN;goto fail;}
        if(!count&&!c->steam_committed){
            /* The provider's part leaves; with no other part there is no catalog any more (signed out, not "no games"). */
            int others=0;for(unsigned p=1;p<PROVIDER_COUNT;++p)others|=p!=provider&&c->parts[p]&&c->part_counts[p];
            if(!others){
                NetworkStatus *s=&c->status;int had=committed(c);release_owned_locked(c);release_part_locked(c,provider);
                if(had){s->licenses_state=c->ownership_loading?1:0;s->catalog=c->ownership_loading?s->catalog:0;s->licenses_count=s->licenses_total=s->licenses_fetched=0;
                    s->catalog_matches=0;memset(s->catalog_counts,0,sizeof(s->catalog_counts));memset(s->catalog_apps,0,sizeof(s->catalog_apps));
                    memset(s->catalog_query,0,sizeof(s->catalog_query));++s->revision;}
                pthread_mutex_unlock(&c->lock);memory_free(apps);return 0;
            }
        }
        int rc=catalog_merge_locked(c,provider,apps,count,&build);pthread_mutex_unlock(&c->lock);
        if(rc){error=errno?errno:EINVAL;goto fail;}
        if(!(build.index=library_index_build(build.apps,build.count))){error=errno?errno:ENOMEM;catalog_build_release(&build);goto fail;}
        pthread_mutex_lock(&c->lock);
        if(c->steam_committed&&!catalog_ready_locked(c)){pthread_mutex_unlock(&c->lock);catalog_build_release(&build);error=EAGAIN;goto fail;}
        if(build.epoch!=c->catalog_epoch){pthread_mutex_unlock(&c->lock);catalog_build_release(&build);continue;}
        /* Same account state as the committed catalog: only the parts change. */
        NetworkStatus *s=&c->status;int had=committed(c);
        unsigned filter=(unsigned)(had?s->catalog_filter:c->default_catalog_filter),providers=had?s->catalog_providers:LIBRARY_PROVIDERS_ALL;uint32_t page=had?s->licenses_page:0;
        /* A Steam refresh in flight (or its failure banner) is not this provider's business. */
        int refresh=s->refresh_state,failure=s->licenses_failure,failure_code=s->licenses_error;
        MetadataSnapshot data={.apps=apps,.count=count,.show_playtime=had&&s->show_playtime,.playtime_ready=had&&s->playtime_ready,.packages=had?s->licenses_packages:0,
            .synchronized_at=had?s->licenses_sync:0,.updated_at=had?s->metadata_updated_at:0,.playtime_sync=had?s->playtime_sync:0};
        int disk=had&&s->metadata_from_disk;
        rc=apply_metadata_locked(c,&data,provider,&build,disk);
        if(!rc){s->catalog_filter=(int)filter;s->catalog_providers=providers&s->library_providers?providers:LIBRARY_PROVIDERS_ALL;s->licenses_page=page;
            s->refresh_state=refresh;s->licenses_failure=failure;s->licenses_error=failure_code;catalog_view_locked(c);++s->revision;}
        else error=errno?errno:ENOMEM;
        pthread_mutex_unlock(&c->lock);if(rc){apps=NULL;goto fail;}
        return 0;
    }
    error=EAGAIN;
fail:
    if(apps){memset(apps,0,(size_t)count*sizeof(*apps));memory_free(apps);}
    errno=error;return -1;
}
int network_catalog_window(NetworkClient *c,uint32_t first,uint32_t count,ContractApp *out,uint32_t *total)
{
    if(!c||!total||(!out&&count)){errno=EINVAL;return -1;}
    if(count>CONTRACT_MAX_LIBRARY_GAMES)count=CONTRACT_MAX_LIBRARY_GAMES;
    pthread_mutex_lock(&c->lock);
    if(!catalog_ready_locked(c)){pthread_mutex_unlock(&c->lock);return -1;}
    *total=library_index_count(c->catalog_index);
    uint32_t copied=count?library_index_window(c->catalog_index,first,count,out):0;
    pthread_mutex_unlock(&c->lock);return (int)copied;
}
int network_catalog_find(NetworkClient *c,uint32_t appid)
{
    if(!c||!appid)return -1;
    pthread_mutex_lock(&c->lock);
    int at=catalog_ready_locked(c)?library_index_find(c->catalog_index,appid):-1;
    pthread_mutex_unlock(&c->lock);return at;
}
int network_catalog_lookup(NetworkClient *c,uint32_t appid,ContractApp *out)
{
    if(!c||!out){errno=EINVAL;return -1;}
    pthread_mutex_lock(&c->lock);
    if(!catalog_ready_locked(c)){pthread_mutex_unlock(&c->lock);return -1;}
    const ContractApp *app=appid?owned_find_locked(c,appid):NULL;
    if(app)*out=*app;
    pthread_mutex_unlock(&c->lock);return app?0:1;
}
uint32_t network_provider_sample(NetworkClient *c,unsigned provider)
{
    if(!c||provider>=PROVIDER_LOCAL)return 0;
    pthread_mutex_lock(&c->lock);uint32_t id=0;
    for(size_t i=0;c->owned_apps&&i<c->owned_capacity&&!id;++i){const ContractApp *a=&c->owned_apps[i];
        if(!a->app_type&&game_id_valid(a->appid)&&GAME_ID_PROVIDER(a->appid)==provider)id=a->appid;}
    pthread_mutex_unlock(&c->lock);return id;
}
void network_catalog_default_filter(NetworkClient *c,int filter)
{
    if(!c||filter< -1||filter>5)return;
    pthread_mutex_lock(&c->lock);c->default_catalog_filter=filter;pthread_mutex_unlock(&c->lock);
}
void network_licenses_hide(NetworkClient *c)
{
    if(!c)return;pthread_mutex_lock(&c->lock);
    if(c->ownership_loading) {c->ownership_loading=0;++c->login_generation;c->status.refresh_state=REFRESH_CANCELLED;
        if(c->status.family_state==NET_FAMILY_CHECKING)c->status.family_state=NET_FAMILY_UNCONFIRMED;
        if(!committed(c)){c->status.licenses_state=0;c->status.licenses_count=0;}
        clear_incoming_locked(c);atomic_store(&c->cancelled,1);++c->status.revision;}
    pthread_mutex_unlock(&c->lock);
}
void network_status(NetworkClient *c,NetworkStatus *s)
{
    if(!c) {*s=(NetworkStatus){.phase=NET_ERROR,.result=-1,.revision=1};return;}
    pthread_mutex_lock(&c->lock);*s=c->status;
    s->library_parts=0;for(unsigned p=1;p<PROVIDER_COUNT;++p)if(c->parts[p])s->library_parts|=1u<<p;
    s->steam_catalog=c->steam_committed&&committed(c);
#if PS5PCGL_BACKEND_NATIVE
    s->native_backend=1;s->pairing=PAIR_GRANTED;
#endif
    uint64_t now=np_milliseconds();
#if PS5PCGL_BACKEND_NATIVE
    uint64_t retry=c->ownership_loading?c->ownership_next:0;
#else
    uint64_t retry=c->ownership_cooldown;
#endif
    s->licenses_retry_seconds=retry>now?(uint32_t)((retry-now+999)/1000):0;
    pthread_mutex_unlock(&c->lock);
}
/* Large result states besides COVER_*: handed over to the caller (nothing queued until the selection changes). */
#define LARGE_TAKEN 16
static void large_reset_locked(NetworkClient *c)
{
    memory_free(c->large_pixels);c->large_pixels=NULL;c->large_selected=c->large_job=0;c->large_kind=c->large_job_kind=0;c->large_state=COVER_NONE;
}
static void pick_reset_locked(NetworkClient *c)
{
    for(unsigned i=0;i<NETWORK_PICK_MAX;++i){memory_free(c->pick[i].pixels);c->pick[i].pixels=NULL;}
    memset(c->pick,0,sizeof(c->pick));c->pick_count=0;c->pick_custom=0;c->pick_sgdb=NET_SGDB_NO_KEY;c->pick_index=-1;++c->pick_generation;++c->pick_revision;
    memset(c->pick_sgdb_title,0,sizeof(c->pick_sgdb_title));c->pick_search=0;
}
static void cover_clear_locked(NetworkClient *c)
{
    pick_reset_locked(c);c->pick_appid=0;c->pick_state=NET_PICK_NONE;
    c->apply_requested=0;if(c->apply_state==NET_APPLY_RUNNING)c->apply_state=NET_APPLY_FAILED;memset(c->apply_ref,0,sizeof(c->apply_ref));
    for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i){memory_free(c->covers[i].pixels);c->covers[i]=(CoverEntry){0};}
    c->cover_selected=c->cover_job=0;++c->cover_revision;
    large_reset_locked(c);memset(c->large_failed,0,sizeof(c->large_failed));c->large_failed_next=0;
}
static int large_failed_locked(const NetworkClient *c,uint32_t appid,int kind,uint64_t now)
{
    for(unsigned i=0;i<8;++i)if(c->large_failed[i].appid==appid&&c->large_failed[i].kind==kind&&now<c->large_failed[i].until)return 1;
    return 0;
}
#if PS5PCGL_BACKEND_NATIVE
static void large_fail_locked(NetworkClient *c,uint32_t appid,int kind)
{
    unsigned i=c->large_failed_next++%8u;c->large_failed[i].appid=appid;c->large_failed[i].kind=kind;c->large_failed[i].until=np_milliseconds()+30000;
}
#endif
#if PS5PCGL_BACKEND_NATIVE
static void job_owner_locked(const NetworkClient *c,uint32_t appid,char owner[PROVIDER_OWNER_MAX]);
/* FNV-1a of the other providers' artwork owners (Epic account id; never stored or logged as text). */
static uint64_t cover_others_key(void)
{
    uint64_t h=1469598103934665603ull;
    for(unsigned p=1;p<PROVIDER_COUNT;++p){
        const ProviderOps *o=provider_ops(p);char owner[PROVIDER_OWNER_MAX];memset(owner,0,sizeof(owner));
        if(o&&o->artwork_owner){o->artwork_owner(owner,sizeof(owner));owner[sizeof(owner)-1]=0;}
        for(size_t i=0;owner[i];++i){h^=(unsigned char)owner[i];h*=1099511628211ull;}
        h^=0xffu;h*=1099511628211ull;memset(owner,0,sizeof(owner));
    }
    return h;
}
#endif
/* appid's artwork may be fetched from the network now (picker, apply): its provider's account is known (Steam:
 * cover_owner; others: their own artwork owner - no Steam account needed, item 15). */
static int cover_fetch_allowed_locked(const NetworkClient *c,uint32_t appid)
{
    if(!appid)return 0;
#if PS5PCGL_BACKEND_NATIVE
    char owner[PROVIDER_OWNER_MAX];job_owner_locked(c,appid,owner);int ok=owner[0]!=0;memset(owner,0,sizeof(owner));return ok;
#else
    return c->cover_owner[0]!=0;
#endif
}
/* appid's thumbnail/large cover may be asked for (native): any valid game id - the disk cache holds public images, also of
 * a provider that is signed out (an installed game keeps its cover); the network is used only for an authorized owner
 * (thumb_fetch, the large job). Legacy service: as before, the signed-in account's covers only. */
static int cover_allowed_locked(const NetworkClient *c,uint32_t appid)
{
#if PS5PCGL_BACKEND_NATIVE
    (void)c;return appid&&game_id_valid(appid);
#else
    return cover_fetch_allowed_locked(c,appid);
#endif
}
static void cover_owner_locked(NetworkClient *c,const NetworkStatus *account,const char **owner_out)
{
    /* Steam's caches belong to the known account (signed in, or 7 offline: covers from the disk cache, item 1). */
    const char *owner=network_steam_known(account)?account->auth_steam_id:"";
    uint64_t others=0;
#if PS5PCGL_BACKEND_NATIVE
    others=cover_others_key();
#endif
    if(strcmp(owner,c->cover_owner)||others!=c->cover_others){
        ++c->login_generation;atomic_store(&c->cancelled,1);cover_clear_locked(c);snprintf(c->cover_owner,sizeof(c->cover_owner),"%s",owner);c->cover_others=others;
#if PS5PCGL_BACKEND_NATIVE
        fetchers_cancel_locked(c);   /* the prefetch list and a bulk download belong to the previous accounts */
#endif
    }
    *owner_out=owner;
}
void network_large_update(NetworkClient *c,const NetworkStatus *account,uint32_t appid,int kind)
{
    if(!c||!account)return;
    if(kind!=COVER_KIND_DETAIL&&kind!=COVER_KIND_CAROUSEL&&kind!=COVER_KIND_HERO)appid=0;
    pthread_mutex_lock(&c->lock);uint64_t now=np_milliseconds();const char *owner;cover_owner_locked(c,account,&owner);(void)owner;
    if(!cover_allowed_locked(c,appid))appid=0;
    if(appid!=c->large_selected||(appid&&kind!=c->large_kind)){
        /* A large cover nobody shows any more is dropped: the single images worker must not keep the thumbnails of
         * newly scrolled rows waiting behind it (they would time out as unavailable). */
        if(c->status.busy&&c->status.mode==20&&(c->large_job!=appid||c->large_job_kind!=kind))atomic_store(&c->cancelled,1);
        memory_free(c->large_pixels);c->large_pixels=NULL;c->large_selected=appid;c->large_kind=appid?kind:0;c->large_state=COVER_NONE;c->large_selected_at=now;
    }
    if(appid&&c->large_state==COVER_NONE&&large_failed_locked(c,appid,kind,now))c->large_state=COVER_UNAVAILABLE;
#if PS5PCGL_BACKEND_NATIVE
    if(appid&&c->large_state==COVER_NONE&&!c->status.busy&&now-c->large_selected_at>=PS5PCGL_COVER_DELAY_MS){
        c->large_job=appid;c->large_job_kind=kind;c->large_state=COVER_LOADING;queue_locked(c,20,"",c->login_generation);
    }
#else
    if(appid&&c->large_state==COVER_NONE)c->large_state=COVER_UNAVAILABLE;   /* the legacy service has no full-size artwork */
#endif
    pthread_mutex_unlock(&c->lock);
}
int network_large_take(NetworkClient *c,uint32_t appid,int kind,uint32_t **pixels,unsigned *width,unsigned *height)
{
    if(pixels)*pixels=NULL;if(width)*width=0;if(height)*height=0;
    if(!c||!appid||!pixels)return COVER_NONE;
    pthread_mutex_lock(&c->lock);int state=COVER_NONE;
    if(appid==c->large_selected&&kind==c->large_kind){
        state=c->large_state==LARGE_TAKEN?COVER_NONE:c->large_state==COVER_NONE?COVER_LOADING:c->large_state;
        if(state==COVER_READY){
            if(c->large_pixels){*pixels=c->large_pixels;c->large_pixels=NULL;(void)cover_kind_size(kind,width,height);c->large_state=LARGE_TAKEN;}
            else state=COVER_UNAVAILABLE;
        }
    }
    pthread_mutex_unlock(&c->lock);return state;
}
void network_cover_update(NetworkClient *c,const NetworkStatus *account,uint32_t appid)
{
    if(!c||!account)return;
    pthread_mutex_lock(&c->lock);uint64_t now=np_milliseconds();const char *owner;cover_owner_locked(c,account,&owner);(void)owner;
    if(!cover_allowed_locked(c,appid))appid=0;
    int selection_changed=appid!=c->cover_selected;
    if(selection_changed){
        /* The 180 ms debounce holds back a fetch while the focus is still moving. When the previous
         * selection already finished (cached ready/unavailable) the bridge is walking its prefetch
         * list (visible rows, next/previous page): the next cover starts at once. */
        int previous_done=0;
        for(unsigned i=0;i<NETWORK_COVER_SLOTS&&c->cover_selected;++i)
            if(c->covers[i].appid==c->cover_selected){previous_done=c->covers[i].state==COVER_READY||c->covers[i].state==COVER_UNAVAILABLE;break;}
        c->cover_selected=appid;c->cover_selected_at=previous_done&&!c->status.busy&&now>=PS5PCGL_COVER_DELAY_MS?now-PS5PCGL_COVER_DELAY_MS:now;++c->cover_revision;
    }
    int found=0;
    for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i)if(c->covers[i].appid==appid&&appid){
        int retry=c->covers[i].until&&now>=c->covers[i].until;
#if PS5PCGL_BACKEND_NATIVE
        /* Revisiting a missing image is an explicit retry. Staying on that
         * row never launches an unbounded background retry loop. */
        retry=selection_changed&&c->covers[i].state==COVER_UNAVAILABLE&&!c->covers[i].fresh;
        if(selection_changed)c->covers[i].fresh=0;   /* a fetcher's failure counts as this visit's attempt */
#endif
        if(retry){memory_free(c->covers[i].pixels);c->covers[i]=(CoverEntry){0};}
        else {found=1;c->covers[i].used=++c->cover_clock;}
        break;
    }
#if PS5PCGL_BACKEND_NATIVE
    /* Custom covers go first: an apply, then the picker's listing and previews (the picker covers the grid). */
    if(!c->status.busy){
        if(c->apply_requested&&!cover_fetch_allowed_locked(c,c->apply_appid)){c->apply_requested=0;c->apply_state=NET_APPLY_FAILED;}
        if(c->apply_requested){c->apply_requested=0;queue_locked(c,22,"",c->login_generation);pthread_mutex_unlock(&c->lock);return;}
        if(c->pick_appid&&!cover_fetch_allowed_locked(c,c->pick_appid)){pick_reset_locked(c);c->pick_appid=0;c->pick_state=NET_PICK_NONE;}
        if(c->pick_appid&&c->pick_state==NET_PICK_LISTING){queue_locked(c,21,"",c->login_generation);pthread_mutex_unlock(&c->lock);return;}
        if(c->pick_appid&&c->pick_state==NET_PICK_READY)for(unsigned i=0;i<c->pick_count;++i)if(c->pick[i].state==COVER_LOADING){
            c->pick_index=(int)i;queue_locked(c,23,"",c->login_generation);pthread_mutex_unlock(&c->lock);return;}
    }
#endif
    int inflight=0;
#if PS5PCGL_BACKEND_NATIVE
    inflight=appid&&cover_inflight_locked(c,appid);   /* a fetcher has it: published when it ends */
#endif
    if(appid&&!found&&!inflight&&!c->status.busy&&now-c->cover_selected_at>=PS5PCGL_COVER_DELAY_MS){
        c->cover_job=appid;queue_locked(c,19,"",c->login_generation);++c->cover_revision;
    }
    pthread_mutex_unlock(&c->lock);
}
void network_cover_pick(NetworkClient *c,const NetworkStatus *account,uint32_t appid)
{
    if(!c||!account)return;
    pthread_mutex_lock(&c->lock);const char *owner;cover_owner_locked(c,account,&owner);(void)owner;
    if(!cover_fetch_allowed_locked(c,appid))appid=0;
    if(appid!=c->pick_appid){
        /* A preview or listing of the previous picker still running is dropped (its result is not published). */
        if(c->status.busy&&(c->status.mode==21||c->status.mode==23))atomic_store(&c->cancelled,1);
        pick_reset_locked(c);c->pick_appid=appid;
#if PS5PCGL_BACKEND_NATIVE
        c->pick_state=appid?NET_PICK_LISTING:NET_PICK_NONE;c->pick_sgdb=NET_SGDB_LISTING;
#else
        c->pick_state=appid?NET_PICK_FAILED:NET_PICK_NONE;   /* the legacy service has no artwork choice */
#endif
    }
    pthread_mutex_unlock(&c->lock);
}
void network_cover_pick_status(NetworkClient *c,NetworkPickStatus *out)
{
    if(!out)return;memset(out,0,sizeof(*out));if(!c)return;
    pthread_mutex_lock(&c->lock);
    out->appid=c->pick_appid;out->revision=c->pick_revision;out->state=c->pick_state;out->sgdb=c->pick_sgdb;out->custom=c->pick_custom;
    out->sgdb_search=c->pick_search;memcpy(out->sgdb_title,c->pick_sgdb_title,sizeof(out->sgdb_title));out->sgdb_title[sizeof(out->sgdb_title)-1]=0;
    out->count=c->pick_count<NETWORK_PICK_MAX?c->pick_count:NETWORK_PICK_MAX;
    for(unsigned i=0;i<out->count;++i)out->items[i]=(NetworkPickItem){c->pick[i].kind,c->pick[i].state,c->pick[i].width,c->pick[i].height,c->pick[i].chosen};
    pthread_mutex_unlock(&c->lock);
}
int network_cover_pick_pixels(NetworkClient *c,unsigned index,uint32_t *pixels)
{
    if(!c||!pixels||index>=NETWORK_PICK_MAX){errno=EINVAL;return -1;}
    pthread_mutex_lock(&c->lock);
    int ok=index<c->pick_count&&c->pick[index].state==COVER_READY&&c->pick[index].pixels;
    if(ok)memcpy(pixels,c->pick[index].pixels,COVER_PIXELS*sizeof(uint32_t));
    pthread_mutex_unlock(&c->lock);
    if(!ok){errno=ENOENT;return -1;}
    return 0;
}
void network_cover_titles(NetworkClient *c,NetworkTitleFn fn,void *context)
{
#if PS5PCGL_BACKEND_NATIVE
    if(!c)return;pthread_mutex_lock(&c->lock);c->title_fn=fn;c->title_context=context;pthread_mutex_unlock(&c->lock);
#else
    (void)c;(void)fn;(void)context;
#endif
}
int network_cover_pick_query(NetworkClient *c,uint32_t appid,const char *query)
{
    if(!c||!appid||GAME_ID_IS_STEAM(appid)||!query){errno=EINVAL;return -1;}
    while(*query==' ')++query;size_t n=strlen(query);while(n&&query[n-1]==' ')--n;
    if(!n||n>=NETWORK_SGDB_QUERY){errno=EINVAL;return -1;}
    for(size_t i=0;i<n;++i)if((unsigned char)query[i]<0x20||query[i]==0x7f){errno=EINVAL;return -1;}
#if !PS5PCGL_BACKEND_NATIVE
    errno=ENOSYS;return -1;
#else
    pthread_mutex_lock(&c->lock);
    if(appid!=c->pick_appid){pthread_mutex_unlock(&c->lock);errno=ENOENT;return -1;}
    memset(c->sgdb_query,0,sizeof(c->sgdb_query));memcpy(c->sgdb_query,query,n);c->sgdb_query_appid=appid;
    /* The picker lists again (its listing/preview in flight is dropped, as when another game opens). */
    if(c->status.busy&&(c->status.mode==21||c->status.mode==23))atomic_store(&c->cancelled,1);
    pick_reset_locked(c);c->pick_state=NET_PICK_LISTING;c->pick_sgdb=NET_SGDB_LISTING;
    pthread_mutex_unlock(&c->lock);return 0;
#endif
}
int network_cover_apply(NetworkClient *c,const NetworkStatus *account,uint32_t appid,uint32_t index)
{
    if(!c||!account||!appid){errno=EINVAL;return -1;}
#if !PS5PCGL_BACKEND_NATIVE
    (void)index;errno=ENOSYS;return -1;
#else
    pthread_mutex_lock(&c->lock);const char *owner;cover_owner_locked(c,account,&owner);int rc=0;(void)owner;
    if(!cover_fetch_allowed_locked(c,appid)){errno=ENOTCONN;rc=-1;}
    else if(c->apply_requested||c->apply_state==NET_APPLY_RUNNING){errno=EBUSY;rc=-1;}
    else if(index!=NETWORK_COVER_RESTORE&&(appid!=c->pick_appid||index>=c->pick_count||c->pick[index].state!=COVER_READY)){errno=EINVAL;rc=-1;}
    else{
        c->apply_appid=appid;c->apply_index=index;c->apply_source=index==NETWORK_COVER_RESTORE?COVER_SOURCE_NONE:c->pick[index].source;
        memset(c->apply_ref,0,sizeof(c->apply_ref));if(index!=NETWORK_COVER_RESTORE)memcpy(c->apply_ref,c->pick[index].ref,sizeof(c->apply_ref));
        c->apply_requested=1;c->apply_state=NET_APPLY_RUNNING;
    }
    pthread_mutex_unlock(&c->lock);return rc;
#endif
}
int network_cover_apply_state(NetworkClient *c,uint32_t *appid,uint32_t *epoch,uint32_t *changed)
{
    if(!c)return NET_APPLY_NONE;
    pthread_mutex_lock(&c->lock);int state=c->apply_state;
    if(appid)*appid=c->apply_appid;if(epoch)*epoch=c->apply_epoch;if(changed)*changed=c->apply_changed;
    pthread_mutex_unlock(&c->lock);return state;
}
void network_cover_stats(NetworkClient *c,unsigned *entries,unsigned *bytes)
{
    *entries=*bytes=0;if(!c)return;pthread_mutex_lock(&c->lock);
    for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i)if(c->covers[i].appid){++*entries;if(c->covers[i].pixels)*bytes+=COVER_PIXELS*sizeof(uint32_t);}
    pthread_mutex_unlock(&c->lock);
}
void network_cover_view(NetworkClient *c,CoverView *view)
{
    if(!c||!view)return;pthread_mutex_lock(&c->lock);
    if(view->revision!=c->cover_revision){
        view->appid=c->cover_selected;view->revision=c->cover_revision;view->state=view->appid?COVER_LOADING:COVER_NONE;
        memset(view->pixels,0,sizeof(view->pixels));
        for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i)if(c->covers[i].appid==view->appid&&view->appid){
            view->state=c->covers[i].state;if(c->covers[i].pixels)memcpy(view->pixels,c->covers[i].pixels,sizeof(view->pixels));break;
        }
    }
    pthread_mutex_unlock(&c->lock);
}
#if PS5PCGL_BACKEND_NATIVE
static void cover_drop_locked(NetworkClient *c,uint32_t appid)
{
    for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i)if(c->covers[i].appid==appid){memory_free(c->covers[i].pixels);c->covers[i]=(CoverEntry){0};}
    if(c->large_selected==appid&&c->large_state!=COVER_LOADING){memory_free(c->large_pixels);c->large_pixels=NULL;c->large_state=COVER_NONE;}
    for(unsigned i=0;i<8;++i)if(c->large_failed[i].appid==appid)c->large_failed[i].until=0;
    ++c->cover_revision;
}
#endif
int network_cover_invalidate(NetworkClient *c,uint32_t appid)
{
    if(!c||!appid){errno=EINVAL;return -1;}
#if !PS5PCGL_BACKEND_NATIVE
    errno=ENOSYS;return -1;
#else
    pthread_mutex_lock(&c->lock);cover_drop_locked(c,appid);pthread_mutex_unlock(&c->lock);
    int rc=0;const int kinds[]={COVER_KIND_THUMB,COVER_KIND_DETAIL,COVER_KIND_HERO};
    for(unsigned k=0;k<3;++k)if(cover_cache_forget_kind(c->credential_directory,"",appid,kinds[k]))rc=-1;
    /* A fetch that finished meanwhile stored the old image: dropped again; the screens ask for the new one. */
    pthread_mutex_lock(&c->lock);cover_drop_locked(c,appid);++c->apply_epoch;c->apply_changed=appid;pthread_mutex_unlock(&c->lock);
    if(rc)errno=EIO;return rc;
#endif
}
void network_cover_sgdb_auto(NetworkClient *c,int on)
{
#if PS5PCGL_BACKEND_NATIVE
    if(!c)return;on=on!=0;if(atomic_load(&c->sgdb_auto)==on)return;
    pthread_mutex_lock(&c->lock);atomic_store(&c->sgdb_auto,on);
    /* GOG/Epic covers in RAM (and in flight) belong to the previous setting: fetched again through auto_cover. */
    for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i){unsigned p=GAME_ID_PROVIDER(c->covers[i].appid);if(c->covers[i].appid&&(p==PROVIDER_EPIC||p==PROVIDER_GOG))cover_drop_locked(c,c->covers[i].appid);}
    {unsigned p=GAME_ID_PROVIDER(c->large_selected);if(c->large_selected&&(p==PROVIDER_EPIC||p==PROVIDER_GOG)&&c->large_state!=COVER_LOADING){memory_free(c->large_pixels);c->large_pixels=NULL;c->large_state=COVER_NONE;}}
    for(unsigned i=0;i<8;++i){unsigned p=GAME_ID_PROVIDER(c->large_failed[i].appid);if(c->large_failed[i].appid&&(p==PROVIDER_EPIC||p==PROVIDER_GOG))c->large_failed[i].until=0;}
    for(unsigned i=0;i<c->fetchers_started;++i){unsigned p=GAME_ID_PROVIDER(c->fetchers[i].appid);if(c->fetchers[i].appid&&(p==PROVIDER_EPIC||p==PROVIDER_GOG))atomic_store(&c->fetchers[i].cancel,1);}
    if(c->status.busy&&(c->status.mode==19||c->status.mode==20)){++c->login_generation;atomic_store(&c->cancelled,1);}
    ++c->cover_revision;diag_emit(DIAG_STEAM_RESULT,55,on);
    pthread_mutex_unlock(&c->lock);
#else
    (void)c;(void)on;
#endif
}
void network_cover_capacity(NetworkClient *c,unsigned slots)
{
    if(!c)return;
    if(!slots||slots>NETWORK_COVER_SLOTS)slots=NETWORK_COVER_SLOTS;
    pthread_mutex_lock(&c->lock);
    if(slots<c->cover_limit){
        /* Keep the most recently used images in the remaining slots. */
        for(unsigned i=slots;i<NETWORK_COVER_SLOTS;++i){
            if(!c->covers[i].appid)continue;
            unsigned j=0;for(unsigned k=1;k<slots;++k)if(c->covers[k].used<c->covers[j].used)j=k;
            if(c->covers[i].used>c->covers[j].used){memory_free(c->covers[j].pixels);c->covers[j]=c->covers[i];c->covers[i]=(CoverEntry){0};}
            else{memory_free(c->covers[i].pixels);c->covers[i]=(CoverEntry){0};}
        }
        ++c->cover_revision;
    }
    c->cover_limit=slots;
    pthread_mutex_unlock(&c->lock);
}
int network_owns_app(NetworkClient *c,uint32_t appid)
{
    if(!c||!appid)return -1;
    int owned=-1;pthread_mutex_lock(&c->lock);
    /* Steam's account known (also 7 offline: the saved list), or another provider's game in the usable catalog (item 15). */
    if(catalog_ready_locked(c)&&c->owned_apps&&(GAME_ID_IS_STEAM(appid)?c->steam_committed:1)){
        owned=owned_find_locked(c,appid)!=NULL;
    }
    pthread_mutex_unlock(&c->lock);return owned;
}
int network_owns_app_live(NetworkClient *c,uint32_t appid)
{
    if(!c||!appid)return -1;
    int owned=-1;pthread_mutex_lock(&c->lock);
    /* Live list: 1 personal, 2 shared, 0 absent. Saved list (this session has not synced, or offline while reconnecting): -2 when listed, else -1. */
    if(c->steam_committed&&catalog_ready_locked(c)&&c->owned_apps){
        const ContractApp *app=owned_find_locked(c,appid);
        if(c->status.steam_from_disk||c->status.auth_state!=3)owned=app?-2:-1;
        else if(app&&app->entitlement==CONTRACT_FAMILY)owned=c->status.family_state?-2:2;
        else owned=app?1:0;
    }
    pthread_mutex_unlock(&c->lock);return owned;
}
int network_native_submit(NetworkClient *c,NetworkNativeCall *call)
{
    if(!c||!call||!call->run||memchr(call->owner,0,sizeof(call->owner))==NULL){errno=EINVAL;return -1;}
#if !PS5PCGL_BACKEND_NATIVE
    errno=ENOSYS;return -1;
#else
    pthread_mutex_lock(&c->lock);
    if(call->state==NETWORK_CALL_QUEUED||call->state==NETWORK_CALL_RUNNING||c->call_count>=NETWORK_CALL_QUEUE||atomic_load(&c->stopping)){
        pthread_mutex_unlock(&c->lock);errno=EBUSY;return -1;
    }
    call->state=NETWORK_CALL_QUEUED;call->result=0;call->next=NULL;
    NetworkNativeCall **tail=&c->calls;while(*tail)tail=&(*tail)->next;*tail=call;++c->call_count;
    pthread_cond_signal(&c->condition);pthread_mutex_unlock(&c->lock);return 0;
#endif
}
int network_native_poll(NetworkClient *c,NetworkNativeCall *call)
{
    if(!c||!call)return 1;
    pthread_mutex_lock(&c->lock);int done=call->state==NETWORK_CALL_DONE||call->state==NETWORK_CALL_IDLE;pthread_mutex_unlock(&c->lock);
    return done;
}
/* Unlinks a queued call; 1 when it was still queued. Caller holds the lock. */
static int call_unlink_locked(NetworkClient *c,NetworkNativeCall *call)
{
    for(NetworkNativeCall **p=&c->calls;*p;p=&(*p)->next)if(*p==call){*p=call->next;call->next=NULL;--c->call_count;return 1;}
    return 0;
}
static void call_deadline(struct timespec *at,unsigned ms)
{
    clock_gettime(CLOCK_REALTIME,at);at->tv_nsec+=(long)(ms%1000)*1000000L;at->tv_sec+=ms/1000;
    if(at->tv_nsec>=1000000000L){at->tv_nsec-=1000000000L;++at->tv_sec;}
}
int network_native_call(NetworkClient *c,NetworkNativeCall *call,atomic_int *cancel)
{
    if(network_native_submit(c,call))return -1;
    pthread_mutex_lock(&c->lock);
    while(call->state!=NETWORK_CALL_DONE){
        if(cancel&&atomic_load(cancel)){
            if(call->state==NETWORK_CALL_QUEUED&&call_unlink_locked(c,call)){
                call->result=STEAM_IO_CANCELLED_CALL;call->state=NETWORK_CALL_DONE;break;
            }
            if(call->state==NETWORK_CALL_RUNNING&&call->interruptible)atomic_store(&c->cancelled,1);
        }
        struct timespec at;call_deadline(&at,call->interruptible?20:100);pthread_cond_timedwait(&c->call_condition,&c->lock,&at);
    }
    int result=call->result;pthread_mutex_unlock(&c->lock);return result;
}
void network_native_withdraw(NetworkClient *c,NetworkNativeCall *call)
{
    if(!c||!call)return;
    pthread_mutex_lock(&c->lock);
    if(call->state==NETWORK_CALL_QUEUED&&call_unlink_locked(c,call)){call->result=STEAM_IO_CANCELLED_CALL;call->state=NETWORK_CALL_DONE;}
    if(call->state==NETWORK_CALL_RUNNING&&call->interruptible)atomic_store(&c->cancelled,1);
    while(call->state==NETWORK_CALL_RUNNING||call->state==NETWORK_CALL_QUEUED){struct timespec at;call_deadline(&at,100);pthread_cond_timedwait(&c->call_condition,&c->lock,&at);}
    pthread_mutex_unlock(&c->lock);
}
void network_destroy(NetworkClient *c)
{
    if(!c) return;
    atomic_store(&c->stopping,1);network_cancel(c);
    pthread_mutex_lock(&c->lock);pthread_cond_signal(&c->condition);
#if PS5PCGL_BACKEND_NATIVE
    for(unsigned i=0;i<c->fetchers_started;++i)atomic_store(&c->fetchers[i].cancel,1);
    pthread_cond_broadcast(&c->fetch_condition);
#endif
    pthread_mutex_unlock(&c->lock);
    pthread_join(c->thread,NULL);
#if PS5PCGL_BACKEND_NATIVE
    for(unsigned i=0;i<c->fetchers_started;++i)pthread_join(c->fetchers[i].thread,NULL);
    bulk_release_locked(c);pthread_cond_destroy(&c->fetch_condition);
    if(c->provider)c->provider_ops->destroy(c->provider);
#endif
    if(c->titles){memset(c->titles,0,(size_t)c->title_count*sizeof(*c->titles));memory_free(c->titles);c->titles=NULL;}
    cover_clear_locked(c);
#if PS5PCGL_BACKEND_NATIVE
    cover_choice_reset();sgdb_match_reset();
#endif
    pthread_cond_destroy(&c->call_condition);pthread_cond_destroy(&c->condition);pthread_mutex_destroy(&c->lock);clear_owned_locked(c);clear_incoming_locked(c);memset(c,0,sizeof(*c));memory_free(c);
}
/* ---- Parallel covers, "Pobierz wszystkie okładki", "Wyczyść cache" (docs/GAME_COVERS.md) ---- */
void network_cover_prefetch(NetworkClient *c,const NetworkStatus *account,const uint32_t *appids,unsigned count)
{
    if(!c||!account)return;
#if PS5PCGL_BACKEND_NATIVE
    pthread_mutex_lock(&c->lock);const char *owner;cover_owner_locked(c,account,&owner);(void)owner;
    unsigned limit=c->cover_limit&&c->cover_limit<NETWORK_PREFETCH_MAX?c->cover_limit:NETWORK_PREFETCH_MAX,n=0;
    for(unsigned i=0;appids&&i<count&&n<limit;++i)if(cover_allowed_locked(c,appids[i]))c->prefetch[n++]=appids[i];
    int changed=n!=c->prefetch_count;c->prefetch_count=n;
    if(n&&!fetchers_start_locked(c)&&(changed||n))pthread_cond_broadcast(&c->fetch_condition);
    pthread_mutex_unlock(&c->lock);
#else
    (void)appids;(void)count;
#endif
}
int network_cover_fetch_all(NetworkClient *c,NetworkClient *library,const NetworkStatus *account)
{
    if(!c||!library||!account){errno=EINVAL;return -1;}
#if !PS5PCGL_BACKEND_NATIVE
    errno=ENOSYS;return -1;
#else
    /* Games (app_type 0) of the usable aggregated library: every signed-in provider (Steam also 7 offline). */
    pthread_mutex_lock(&library->lock);
    uint32_t n=0,total=catalog_ready_locked(library)&&library->owned_apps?(uint32_t)library->owned_capacity:0;
    uint32_t *ids=total?memory_alloc((size_t)total*sizeof(uint32_t)):NULL;
    for(uint32_t i=0;ids&&i<total;++i){const ContractApp *a=&library->owned_apps[i];
        if(!a->app_type&&game_id_valid(a->appid)&&(!GAME_ID_IS_STEAM(a->appid)||library->steam_committed))ids[n++]=a->appid;}
    pthread_mutex_unlock(&library->lock);
    if(total&&!ids){errno=ENOMEM;return -1;}
    if(!n){memory_free(ids);errno=ENOENT;return -1;}
    /* One provider's thumbnails beyond its disk quota would only push out its own others (LRU): skipped, counted. */
    uint32_t kept=0,skipped=0,per[PROVIDER_COUNT]={0};
    for(uint32_t i=0;i<n;++i){unsigned p=GAME_ID_PROVIDER(ids[i]);if(per[p]>=COVER_DISK_SLOTS){++skipped;continue;}++per[p];ids[kept++]=ids[i];}
    pthread_mutex_lock(&c->lock);const char *owner;cover_owner_locked(c,account,&owner);(void)owner;
    if(c->bulk_state==NET_BULK_RUNNING){pthread_mutex_unlock(&c->lock);memory_free(ids);errno=EBUSY;return -1;}
    if(fetchers_start_locked(c)){pthread_mutex_unlock(&c->lock);memory_free(ids);errno=EAGAIN;return -1;}
    bulk_release_locked(c);c->bulk=ids;c->bulk_count=c->bulk_total=kept;c->bulk_next=0;c->bulk_done=c->bulk_failed=0;c->bulk_skipped=skipped;
    c->bulk_state=NET_BULK_RUNNING;++c->bulk_epoch;
    pthread_cond_broadcast(&c->fetch_condition);pthread_mutex_unlock(&c->lock);return 0;
#endif
}
void network_cover_fetch_cancel(NetworkClient *c)
{
    if(!c)return;
#if PS5PCGL_BACKEND_NATIVE
    pthread_mutex_lock(&c->lock);bulk_end_locked(c,NET_BULK_CANCELLED);pthread_mutex_unlock(&c->lock);
#endif
}
void network_cover_fetch_status(NetworkClient *c,NetworkCoverBulk *out)
{
    if(!out)return;memset(out,0,sizeof(*out));if(!c)return;
#if PS5PCGL_BACKEND_NATIVE
    pthread_mutex_lock(&c->lock);out->state=c->bulk_state;out->total=c->bulk_total;out->done=c->bulk_done;out->failed=c->bulk_failed;out->skipped=c->bulk_skipped;pthread_mutex_unlock(&c->lock);
#endif
}
int network_cache_clear(NetworkClient *c)
{
    if(!c){errno=EINVAL;return -1;}
#if !PS5PCGL_BACKEND_NATIVE
    errno=ENOSYS;return -1;
#else
    pthread_mutex_lock(&c->lock);int rc=0;
    if(c->clear_state==NET_CLEAR_RUNNING){errno=EBUSY;rc=-1;}
    else if(fetchers_start_locked(c)){errno=EAGAIN;rc=-1;}
    else{c->clear_state=NET_CLEAR_RUNNING;c->clear_error=0;c->clear_requested=1;pthread_cond_broadcast(&c->fetch_condition);}
    pthread_mutex_unlock(&c->lock);return rc;
#endif
}
int network_cache_clear_state(NetworkClient *c,int *error)
{
    if(error)*error=0;if(!c)return NET_CLEAR_NONE;
#if PS5PCGL_BACKEND_NATIVE
    pthread_mutex_lock(&c->lock);int state=c->clear_state;if(error)*error=c->clear_error;pthread_mutex_unlock(&c->lock);return state;
#else
    return NET_CLEAR_NONE;
#endif
}
/* ---- Titles of installed games (docs/LIBRARY_PROVIDERS.md "Tytuły zainstalowanych gier") ---- */
static const ContractApp *title_find_locked(const NetworkClient *c,uint32_t appid)
{
    uint32_t low=0,high=c->titles?c->title_count:0;
    while(low<high){uint32_t mid=low+(high-low)/2,at=c->titles[mid].appid;if(at==appid)return &c->titles[mid];if(at<appid)low=mid+1;else high=mid;}
    return NULL;
}
/* The catalog record of appid when the catalog may be used for it (Steam's part only while its account is known). */
static const ContractApp *catalog_record_locked(const NetworkClient *c,uint32_t appid)
{
    if(!catalog_ready_locked((NetworkClient *)c)||(GAME_ID_IS_STEAM(appid)&&!c->steam_committed))return NULL;
    return owned_find_locked(c,appid);
}
int network_titles_keep(NetworkClient *c,const uint32_t *appids,unsigned count)
{
    if(!c||(!appids&&count)||count>METADATA_TITLES_MAX){errno=EINVAL;return -1;}
    for(unsigned i=0;i<count;++i)if(!game_id_valid(appids[i])){errno=EINVAL;return -1;}
    pthread_mutex_lock(&c->lock);int loaded=c->titles_loaded;pthread_mutex_unlock(&c->lock);
    if(!loaded){
        ContractApp *disk=NULL;uint32_t n=0;int rc=metadata_titles_load(c->credential_directory,&disk,&n);
        if(rc<0){diag_emit(DIAG_STEAM_RESULT,44,errno?errno:EIO);n=0;}   /* damaged: rebuilt from the catalog */
        pthread_mutex_lock(&c->lock);
        if(!c->titles_loaded){c->titles=rc?NULL:disk;c->title_count=rc?0:n;c->titles_loaded=1;disk=NULL;}
        pthread_mutex_unlock(&c->lock);
        if(disk){memset(disk,0,(size_t)n*sizeof(*disk));memory_free(disk);}
    }
    uint32_t *ids=memory_alloc((size_t)(count?count:1)*sizeof(uint32_t));ContractApp *next=memory_calloc(count?count:1,sizeof(*next));
    if(!ids||!next){memory_free(ids);memory_free(next);errno=ENOMEM;return -1;}
    memcpy(ids,appids,(size_t)count*sizeof(uint32_t));qsort(ids,count,sizeof(uint32_t),id_order);
    pthread_mutex_lock(&c->lock);uint32_t n=0;
    for(unsigned i=0;i<count;++i){if(i&&ids[i]==ids[i-1])continue;
        const ContractApp *from=catalog_record_locked(c,ids[i]);
        if(!from||!from->name[0])from=title_find_locked(c,ids[i]);   /* the provider is signed out: the kept name */
        if(!from||!from->name[0])continue;                             /* no name known: nothing invented */
        ContractApp *t=&next[n++];t->appid=ids[i];t->app_type=from->app_type>=0&&from->app_type<=5?from->app_type:0;memcpy(t->name,from->name,sizeof(t->name));}
    int changed=n!=c->title_count;
    for(uint32_t i=0;!changed&&i<n;++i)changed=next[i].appid!=c->titles[i].appid||next[i].app_type!=c->titles[i].app_type||strcmp(next[i].name,c->titles[i].name);
    ContractApp *old=NULL;uint32_t old_count=0,save_count=n;ContractApp *copy=NULL;
    if(changed){old=c->titles;old_count=c->title_count;c->titles=next;c->title_count=n;next=NULL;
        copy=memory_alloc((size_t)(n?n:1)*sizeof(*copy));if(copy)memcpy(copy,c->titles,(size_t)n*sizeof(*copy));}
    pthread_mutex_unlock(&c->lock);
    memory_free(ids);if(next){memset(next,0,(size_t)(count?count:1)*sizeof(*next));memory_free(next);}
    if(old){memset(old,0,(size_t)old_count*sizeof(*old));memory_free(old);}
    if(!changed)return 0;
    if(!copy){errno=ENOMEM;return -1;}
    int rc=metadata_titles_save(c->credential_directory,copy,save_count),error=errno;
    memset(copy,0,(size_t)save_count*sizeof(*copy));memory_free(copy);
    if(rc){diag_emit(DIAG_STEAM_RESULT,45,error?error:EIO);errno=error;return -1;}
    return 0;
}
int network_title_lookup(NetworkClient *c,uint32_t appid,ContractApp *out)
{
    if(!c||!out){errno=EINVAL;return -1;}
    pthread_mutex_lock(&c->lock);int rc=1;const ContractApp *a=appid?catalog_record_locked(c,appid):NULL;
    if(a){*out=*a;rc=0;}
    else if(appid&&(a=title_find_locked(c,appid))){memset(out,0,sizeof(*out));out->appid=a->appid;out->app_type=a->app_type;memcpy(out->name,a->name,sizeof(out->name));rc=2;}
    pthread_mutex_unlock(&c->lock);return rc;
}
/* ---- B3: playtime after a Steam session (docs/PLAYTIME.md "Czas gry po sesji") ---- */
#ifndef PS5PCGL_PLAYTIME_FIRST_MS
#define PS5PCGL_PLAYTIME_FIRST_MS 10000u      /* first read ~10 s after the return (Steam stores the session late) */
#endif
#ifndef PS5PCGL_PLAYTIME_RETRY_MS
#define PS5PCGL_PLAYTIME_RETRY_MS 60000u      /* the second and last read when nothing changed */
#endif
#ifndef PS5PCGL_PLAYTIME_DEADLINE_MS
#define PS5PCGL_PLAYTIME_DEADLINE_MS 600000u  /* offline all the time: the request expires */
#endif
static _Atomic(NetworkPlaytimeReader) playtime_reader;
void network_set_playtime_reader(NetworkPlaytimeReader reader){atomic_store(&playtime_reader,reader);}
int network_playtime_after_session(NetworkClient *c,uint32_t appid,uint64_t started_at)
{
    if(!c||!appid||!GAME_ID_IS_STEAM(appid)){errno=EINVAL;return -1;}
#if !PS5PCGL_BACKEND_NATIVE
    (void)started_at;errno=ENOSYS;return -1;
#else
    /* min_last_played a little before the start: the session's own last-played stamp is after it (unknown start: the
     * last day, never the whole account). */
    if(!started_at){uint64_t now_s=(uint64_t)time(NULL);started_at=now_s>86400?now_s-86400:1;}
    uint64_t since=started_at>300?started_at-300:0;if(since>UINT32_MAX)since=UINT32_MAX;
    pthread_mutex_lock(&c->lock);uint64_t now=np_milliseconds();
    c->playtime.appid=appid;c->playtime.since=(uint32_t)since;c->playtime.attempt=0;c->playtime.due=now+PS5PCGL_PLAYTIME_FIRST_MS;c->playtime.deadline=now+PS5PCGL_PLAYTIME_DEADLINE_MS;
    pthread_mutex_unlock(&c->lock);return 0;
#endif
}
#if PS5PCGL_BACKEND_NATIVE
/* The next read of the pending request, or its end (steam.stage 15 = nothing changed, steam.result 47 = reads). Caller holds the lock. */
static void playtime_next_locked(NetworkClient *c,uint32_t appid,int changed)
{
    if(c->playtime.appid!=appid)return;   /* a newer session replaced it */
    if(!changed&&!c->playtime.attempt){c->playtime.attempt=1;c->playtime.due=np_milliseconds()+PS5PCGL_PLAYTIME_RETRY_MS;return;}
    if(!changed){diag_emit(DIAG_STEAM_STAGE,15,0);diag_emit(DIAG_STEAM_RESULT,47,(int)c->playtime.attempt+1);}
    c->playtime.appid=0;c->playtime.attempt=0;
}
static int playtime_compare(const void *a,const void *b){uint32_t x=((const ContractApp *)b)->appid,y=*(const uint32_t *)a;return y<x?-1:y>x;}
/* Worker (native call, signed in as call.owner): the light read, then only the returned entries of Steam's committed
 * part change (a copy: the index borrows the committed records), saved into metadata.bin and committed like a sync. */
static int playtime_run(void *context,struct SteamNative *native)
{
    NetworkClient *c=context;NetworkPlaytimeReader reader=atomic_load(&playtime_reader);
    pthread_mutex_lock(&c->lock);uint32_t appid=c->playtime.appid,since=c->playtime.since;unsigned generation=c->login_generation;
    char owner[21];memcpy(owner,c->playtime.call.owner,sizeof(owner));pthread_mutex_unlock(&c->lock);
    if(!appid)return 0;
    SteamPlaytime found[STEAM_PLAYTIME_MAX];size_t n=0;int rc=reader?reader(native,since,found,STEAM_PLAYTIME_MAX,&n):STEAM_IO_PROTOCOL;
    if(rc){diag_emit(DIAG_STEAM_FAILED,14,rc);pthread_mutex_lock(&c->lock);playtime_next_locked(c,appid,0);pthread_mutex_unlock(&c->lock);return rc;}
    /* Steam's part of the committed catalog, as it is now. */
    pthread_mutex_lock(&c->lock);
    int valid=c->login_generation==generation&&!strcmp(owner,c->status.auth_steam_id)&&c->steam_committed&&catalog_ready_locked(c)&&c->owned_apps;
    uint32_t first=0,k=valid?library_merge_range(c->owned_apps,(uint32_t)c->owned_capacity,PROVIDER_STEAM,&first):0;
    ContractApp *apps=k?memory_alloc((size_t)k*sizeof(*apps)):NULL;if(apps)memcpy(apps,c->owned_apps+first,(size_t)k*sizeof(*apps));
    NetworkStatus *s=&c->status;
    MetadataSnapshot data={.apps=apps,.count=k,.packages=s->licenses_packages,.show_playtime=s->show_playtime,.playtime_ready=s->playtime_ready,
        .synchronized_at=s->licenses_sync,.playtime_sync=s->playtime_sync,.updated_at=s->metadata_updated_at};
    pthread_mutex_unlock(&c->lock);
    unsigned changed=0;int target=0;
    for(size_t i=0;apps&&i<n;++i){ContractApp *a=bsearch(&found[i].appid,apps,k,sizeof(*apps),playtime_compare);
        if(!a||(a->has_playtime==1&&a->playtime_minutes==found[i].minutes))continue;
        a->has_playtime=1;a->playtime_minutes=found[i].minutes;++changed;target|=found[i].appid==appid;}
    if(!changed){if(apps){memset(apps,0,(size_t)k*sizeof(*apps));memory_free(apps);}
        pthread_mutex_lock(&c->lock);playtime_next_locked(c,appid,0);pthread_mutex_unlock(&c->lock);return 0;}
    for(uint32_t i=0;i<k;++i){const ContractApp *a=&apps[i];if(a->app_type>=0&&a->app_type<6)++data.counts[a->app_type];data.missing_names+=!a->name[0];
        if(a->has_playtime==1){++data.playtime_counts[0];if(!a->playtime_minutes)++data.playtime_counts[1];}else ++data.playtime_counts[2];}
    /* The worker also runs sign-outs, so the owner checked above is still the account here. */
    int error=metadata_cache_save(c->credential_directory,owner,native_cache_binding,&data)?(errno?errno:EIO):0;
    if(error)diag_emit(DIAG_METADATA_FAILED,2,error);
    CatalogBuild build;rc=catalog_build(c,PROVIDER_STEAM,apps,k,&build);
    pthread_mutex_lock(&c->lock);
    valid=!rc&&c->login_generation==generation&&!strcmp(owner,c->status.auth_steam_id)&&c->steam_committed&&catalog_ready_locked(c);
    if(valid){
        /* Same account state as the committed catalog: only the minutes change (view, refresh banner and disk flag kept). */
        int filter=s->catalog_filter,refresh=s->refresh_state,failure=s->licenses_failure,failure_code=s->licenses_error,disk=s->metadata_from_disk;
        unsigned providers=s->catalog_providers;uint32_t page=s->licenses_page;
        if(apply_metadata_locked(c,&data,PROVIDER_STEAM,&build,disk))valid=0;
        else{s->catalog_filter=filter;s->catalog_providers=providers&s->library_providers?providers:LIBRARY_PROVIDERS_ALL;s->licenses_page=page;
            s->refresh_state=refresh;s->licenses_failure=failure;s->licenses_error=failure_code;catalog_view_locked(c);++s->revision;
            diag_emit(DIAG_STEAM_STAGE,14,0);diag_emit(DIAG_STEAM_RESULT,46,(int)changed);}
    }
    playtime_next_locked(c,appid,valid&&target);pthread_mutex_unlock(&c->lock);
    if(!valid){if(!rc)catalog_build_release(&build);if(data.apps){memset(data.apps,0,(size_t)k*sizeof(*data.apps));memory_free(data.apps);}}
    return 0;
}
/* network_login_tick: submits the pending read when it is due and the account is signed in (3), not logging out. */
static void playtime_tick_locked(NetworkClient *c,uint64_t now)
{
    NetworkNativeCall *call=&c->playtime.call;
    if(call->state==NETWORK_CALL_QUEUED||call->state==NETWORK_CALL_RUNNING)return;
    if(call->state==NETWORK_CALL_DONE){call->state=NETWORK_CALL_IDLE;if(call->result==NETWORK_CALL_OFFLINE&&c->playtime.appid&&c->playtime.due<now+1000)c->playtime.due=now+1000;}
    if(!c->playtime.appid)return;
    if(now>=c->playtime.deadline){diag_emit(DIAG_STEAM_STAGE,15,0);diag_emit(DIAG_STEAM_RESULT,47,(int)c->playtime.attempt);c->playtime.appid=0;c->playtime.attempt=0;return;}
    if(now<c->playtime.due||c->status.auth_state!=3||c->status.logout_state!=LOGOUT_NONE||c->logout_requested||c->pending_start||!c->steam_committed||
       !catalog_ready_locked(c)||c->call_count>=NETWORK_CALL_QUEUE||atomic_load(&c->stopping))return;
    memset(call,0,sizeof(*call));call->run=playtime_run;call->context=c;memcpy(call->owner,c->status.auth_steam_id,sizeof(call->owner));call->owner[sizeof(call->owner)-1]=0;
    call->state=NETWORK_CALL_QUEUED;NetworkNativeCall **tail=&c->calls;while(*tail)tail=&(*tail)->next;*tail=call;++c->call_count;pthread_cond_signal(&c->condition);
}
#endif
#ifdef NETWORK_CLIENT_TEST
/* Host test hook (tests/test_network_catalog.py): apps != NULL commits them
 * (memory_alloc'd, AppID-ascending; ownership moves to the client) as the
 * catalog of a signed-in account, exactly like a metadata cache load; apps ==
 * NULL signs out (catalog dropped). 0, or -1 with errno. */
int network_test_commit_catalog(NetworkClient *c,ContractApp *apps,uint32_t count)
{
    if(!c){errno=EINVAL;return -1;}
    if(!apps){pthread_mutex_lock(&c->lock);cancel_locked(c,0,0);pthread_mutex_unlock(&c->lock);return 0;}
    CatalogBuild build;if(catalog_build(c,PROVIDER_STEAM,apps,count,&build))return -1;
    MetadataSnapshot data={.apps=apps,.count=count,.packages=1,.synchronized_at=1,.updated_at=1};
    for(uint32_t i=0;i<count;++i)if(apps[i].app_type>=0&&apps[i].app_type<=5)++data.counts[apps[i].app_type];
    pthread_mutex_lock(&c->lock);
    c->status.auth_state=3;c->status.auth_present=1;c->status.logout_state=LOGOUT_NONE;snprintf(c->status.auth_steam_id,sizeof(c->status.auth_steam_id),"76561190000000042");
    int rc=apply_metadata_locked(c,&data,PROVIDER_STEAM,&build,1);
    pthread_mutex_unlock(&c->lock);return rc;
}
/* Host test hooks (item 15): Steam's account state as the worker publishes it (an account that is no longer known drops
 * Steam's part, the other parts stay), and Steam's completed sign-out (mode 18). */
void network_test_set_auth(NetworkClient *c,int state,const char *owner)
{
    pthread_mutex_lock(&c->lock);c->status.auth_present=1;c->status.auth_state=state;snprintf(c->status.auth_steam_id,sizeof(c->status.auth_steam_id),"%s",owner?owner:"");
    if(c->steam_committed&&!network_steam_known(&c->status))steam_drop_locked(c);
    ++c->status.revision;pthread_mutex_unlock(&c->lock);
}
void network_test_logout(NetworkClient *c){pthread_mutex_lock(&c->lock);wipe_account_locked(c,LOGOUT_COMPLETE);pthread_mutex_unlock(&c->lock);}
/* Host test hook: Steam refresh state as left by a refresh in flight or a failed one (item 66 attach keeps it). */
void network_test_set_refresh(NetworkClient *c,int state,int failure,int code)
{pthread_mutex_lock(&c->lock);c->status.refresh_state=state;c->status.licenses_failure=failure;c->status.licenses_error=code;++c->status.revision;pthread_mutex_unlock(&c->lock);}
#endif
