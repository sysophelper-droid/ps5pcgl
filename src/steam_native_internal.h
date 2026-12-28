/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_NATIVE_INTERNAL_H
#define PS5PCGL_STEAM_NATIVE_INTERNAL_H
#include "steam_native.h"
#include "memory_budget.h"
#define STEAM_TOKEN_MAX 8192
#define STEAM_LICENSE_MAX 20000
#define STEAM_APP_CACHE_MS 60000u
typedef struct {uint32_t id;uint64_t token;} SteamLicense;
#define STEAM_FAMILY_MEMBERS 6u
#define STEAM_FAMILY_LICENSES ((STEAM_FAMILY_MEMBERS-1)*STEAM_LICENSE_MAX)
#define STEAM_FAMILY_APPS 20000u
#define STEAM_FAMILY_PACKAGE_APPS 524288u
#define STEAM_FAMILY_DEPOTS 262144u
typedef struct {uint32_t id,owner;uint64_t token;} FamilyLicense;
typedef struct {uint32_t id;unsigned char owners,dlc,licensed;} FamilyGrant;
typedef struct {
 FamilyGrant *apps,*depots;size_t count,depot_count;
 uint32_t owners[STEAM_FAMILY_MEMBERS];unsigned generation;uint64_t player;int ready;
} SteamFamily;
static inline void steam_family_clear(SteamFamily *f){
 memory_free(f->apps);memory_free(f->depots);*f=(SteamFamily){0};
}
/* Installed only by the app's account worker. A notification never performs CM I/O. */
enum { NATIVE_QR, NATIVE_RESTORE, NATIVE_CONNECT, NATIVE_CONNECTED, NATIVE_DISCONNECT, NATIVE_CLEAR, NATIVE_LOGOUT };
typedef struct {
 void (*session)(SteamNative *,unsigned,SteamSlice);
 void (*friends)(SteamNative *,unsigned,SteamSlice);
 int (*flush)(SteamNative *); /* transport failure only */
} SteamNativeHooks;
struct SteamNative {
 const SteamNativeHooks *hooks;
 void *online;
 atomic_int *cancelled;SteamCM *cm;SteamNativeStatus status;
 char token[STEAM_TOKEN_MAX+1];uint64_t steamid,client_id;unsigned char request_id[128];size_t request_size;
 uint64_t qr_deadline,next_poll,last_heartbeat,last_renewal;unsigned heartbeat,retries;uint64_t next_retry,retry_deadline;
 int logged_on,license_ready;unsigned license_generation;SteamLicense *licenses;size_t license_count;
 FamilyLicense *foreign;size_t foreign_count;int foreign_limit;
 SteamFamily family; /* CM grants, never serialized */
 uint32_t playing_owner,presence_player,presence_app,presence_owner;
 int presence_blocked;
 char store_directory[1024];int store_enabled,store_state,restore_checked;
 unsigned char saved_digest[32];uint64_t store_retry;
 /* Task 41: CDN cell from CMsgClientLogonResponse.cell_id (0 = unknown) and
  * the owned-depot set derived from package depotids, valid for one
  * license_generation of one CM connection (freed on disconnect). */
 uint32_t cell_id;uint32_t *owned_depots;size_t owned_depot_count;unsigned owned_depot_generation;int owned_depot_ready;
 /* Apps of the same packages (DLC ownership without a library sync), same lifetime. */
 uint32_t *owned_pkg_apps;size_t owned_pkg_app_count;
 /* Plan 2026-10-27 item 8: the game reported as played (ClientGamesPlayedWithDataBlob, 0 none; sent again after a
  * reconnect) and Steam's ClientPlayingSessionState (another device plays: playtime is not counted here). */
 uint32_t playing_app;int playing_blocked;
 /* Diagnostic aggregate of the last license list (catalog.breakdown 30-33, docs/research/STEAM_GAME_COUNT.md section 6):
  * [0] own Expired skipped, [1] other owner seen (Steam Family), [2] kept with a problem flag, [3] kept with any flag. */
 uint32_t license_stats[4];
 /* Variant B (docs/research/STEAM_GAME_COUNT.md section 7): the last successful Player.GetOwnedGames#1 list of this sign-in
  * (sorted AppIDs, managed), bound to owned_games_owner = steamid; freed by steam_native_cancel. Never logged. */
 uint32_t *owned_games;size_t owned_game_count;uint64_t owned_games_owner;
 /* O2 (docs/research/PEERS_2026-12-12.md): the last appinfo text (one app, managed copy) of this sign-in, reused for
  * STEAM_APP_CACHE_MS so one "Graj" (install facts, languages, DLC) asks the CM once; bound to app_cache_owner = steamid,
  * freed by steam_native_cancel. Public product data only, never logged. */
 uint32_t app_cache_id;unsigned char *app_cache_text;size_t app_cache_size;uint64_t app_cache_change,app_cache_at,app_cache_owner;
 /* Catalog progress for Konto Steam (steam_native_set_progress; NULL none). */
 SteamCatalogPreview preview;void *preview_context;
 SteamSyncProgress progress;void *progress_context;
};
static inline void steam_native_progress(SteamNative *s,unsigned step,size_t done,size_t total){
 if(s->progress)s->progress(s->progress_context,step,(uint32_t)(done>UINT32_MAX?UINT32_MAX:done),(uint32_t)(total>UINT32_MAX?UINT32_MAX:total));}
int steam_native_notify(void *,unsigned,SteamSlice,SteamSlice);
/* catalog.breakdown (docs/research/STEAM_GAME_COUNT.md section 6): counts only, never AppIDs, PackageIDs or names.
 * Origin bits per app: package 0 (free sub), another package, a free-billing package (NoCost, GuestPass, FreeOnDemand,
 * FreeCommercialLicense) other than 0, a paid or unknown-billing package other than 0. */
enum {STEAM_ORIGIN_SUB0=1,STEAM_ORIGIN_OTHER=2,STEAM_ORIGIN_FREE=4,STEAM_ORIGIN_PAID=8};
/* Package billing classes ([0] free, [1] paid, [2] no billingtype); license_stats as in SteamNative. */
typedef struct {uint32_t types[6],sub0_only[3],free_games,free_only_games,packages[3],licenses[4],os[3],variant_a;} SteamCatalogBreakdown;
int steam_billing_free(int64_t billing);
/* Pure: apps[i] with origin[i] and windows[i] (1/0/-1 as steam_vdf_app_os). */
void steam_catalog_breakdown(const ContractApp *apps,const unsigned char *origin,const signed char *windows,size_t count,const uint32_t packages[3],const uint32_t licenses[4],SteamCatalogBreakdown *out);
/* One catalog.breakdown event per field: result = fixed field code, error = count. */
void steam_catalog_breakdown_emit(const SteamCatalogBreakdown *b);
/* Variant B classification (section 7). source: STEAM_CLASSIFY_LIST (fresh GetOwnedGames list), _MEMORY (the last list of
 * this sign-in), _FALLBACK (variant A: no list). A game/demo (app_type 0/3) on the list becomes a game (0); a game off
 * the list becomes "other" (4, tab "DLC i inne", source_type stays "game"); a demo off the list stays 3. Without a list
 * (variant A) game/demo is a game unless it comes only from package 0 (then 4/3). list: sorted, unique. Pure. */
enum {STEAM_CLASSIFY_LIST,STEAM_CLASSIFY_MEMORY,STEAM_CLASSIFY_FALLBACK};
/* query: 0 ok, 1 EResult not OK, 2 transport, 3 malformed or over a limit, 4 not attempted (stream already broken). */
typedef struct {int source,query;uint32_t list_size,list_reported,matched,moved,list_only,games,licensed;} SteamCatalogClassification;
#define STEAM_OWNED_MAX 20000u                     /* GetOwnedGames entries */
#define STEAM_OWNED_REPLY_LIMIT (4u*1024u*1024u)   /* response bytes (no appinfo: ~10 bytes per entry) */
void steam_catalog_classify(ContractApp *apps,const unsigned char *origin,size_t count,const uint32_t *list,size_t list_count,int source,SteamCatalogClassification *out);
void steam_catalog_classification_emit(const SteamCatalogClassification *c);
/* Shared by the library and install/launch after a restart or reconnect. */
int steam_sorted_has(const uint32_t *list,size_t count,uint32_t id);
static inline const FamilyGrant *steam_family_find(const FamilyGrant *v,size_t n,uint32_t id){
 size_t lo=0,hi=n;while(lo<hi){size_t m=lo+(hi-lo)/2;if(v[m].id<id)lo=m+1;else hi=m;}
 return lo<n&&v[lo].id==id?v+lo:NULL;
}
static inline uint32_t steam_family_owner(const SteamNative *s,uint32_t app){
 const SteamFamily *f=&s->family;
 if(!app||!f->ready||f->generation!=s->license_generation||f->player!=s->steamid)return 0;
 const FamilyGrant *a=steam_family_find(f->apps,f->count,app);
 if(a&&!a->dlc)for(unsigned i=0;i<STEAM_FAMILY_MEMBERS;++i)if(a->owners&(1u<<i))return f->owners[i];
 return 0;
}
void steam_native_disconnect(SteamNative *);
int steam_native_token_identity(const char *token,uint64_t *id);
void steam_secure_zero(void *data,size_t size);
/* Shared by catalog and depot requests (steam_catalog.c). All run on the
 * session's worker thread. */
#define STEAM_PICS_BATCH 64u
#define STEAM_PICS_BUFFER_LIMIT (4u*1024u*1024u)
/* Sends ClientHeartBeat (703) when due. 0 or STEAM_IO_*. */
int steam_native_keepalive(SteamNative *s);
/* Cancel flag, authenticated state 3 and logged-on CM: 0, else STEAM_IO_CANCELLED/PROTOCOL. */
int steam_native_ready(SteamNative *s);
/* Waits (pumping the CM) up to timeout_ms for the license list (EMsg 780). */
int steam_native_wait_licenses(SteamNative *s,unsigned timeout_ms);
/* EMsg 8905: app access tokens for count (<= STEAM_PICS_BATCH) apps. Every
 * requested app must be answered exactly once; denied[i]=1 for refusals. */
int steam_pics_access_tokens(SteamNative *s,const uint32_t *apps,size_t count,uint64_t *tokens,unsigned char *denied);
/* EMsg 8903 for count (<= STEAM_PICS_BATCH) packages or apps (tokens may be
 * NULL). The visitor sees every requested id exactly once: state 0 = buffer,
 * 1 = missing token (buffer may be empty), 2 = unknown id. A visitor result
 * < 0 aborts the request with that code. */
enum {STEAM_PICS_FOUND,STEAM_PICS_MISSING_TOKEN,STEAM_PICS_UNKNOWN};
typedef int (*SteamPicsVisitor)(void *context,uint32_t id,int state,uint64_t change_number,SteamSlice buffer);
int steam_pics_family(SteamNative *,const uint32_t *,const uint64_t *,size_t,SteamPicsVisitor,void *,unsigned);
int steam_pics_product(SteamNative *s,int packages,const uint32_t *ids,const uint64_t *tokens,size_t count,SteamPicsVisitor visitor,void *context);
/* steam_cm.c: 1 when a send/receive failed (possibly mid-frame) or there is
 * no transport, so the CM stream must not be reused; 0 when only a complete
 * frame was rejected. (Belongs in steam_cm.h; declared here because that
 * header is outside WP-B ownership.) */
int steam_cm_broken(const SteamCM *c);
#endif
