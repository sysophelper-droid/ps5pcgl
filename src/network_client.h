/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_NETWORK_CLIENT_H
#define PS5PCGL_NETWORK_CLIENT_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "qr_code.h"
#include "library_search.h"
#include "library_sort.h"
#include "cover_image.h"
#include "contract_limits.h"
#include "contract.h"
#include "metadata_cache.h"
#include "library_merge.h"
enum { NET_IDLE,NET_DNS,NET_CONNECT,NET_TLS,NET_HTTP,NET_READY,NET_CERT_REJECTED,
       NET_TIMEOUT,NET_BAD_RESPONSE,NET_ERROR,NET_CANCELLED };
enum { PAIR_NONE,PAIR_PENDING,PAIR_GRANTED,PAIR_DENIED,PAIR_REVOKED,PAIR_STORAGE_ERROR };
enum { LOGOUT_NONE, LOGOUT_PENDING, LOGOUT_COMPLETE, LOGOUT_ERROR };
/* Local, fixed error classes; never display arbitrary server text. */
enum { LIBERR_NONE, LIBERR_SERVICE, LIBERR_TIMEOUT, LIBERR_CERTIFICATE,
       LIBERR_RESPONSE, LIBERR_STEAM, LIBERR_RATE, LIBERR_INCOMPLETE,
       LIBERR_SESSION, LIBERR_PAIRING, LIBERR_STORAGE, LIBERR_VERSION, LIBERR_INTERNAL, LIBERR_MEMORY };
#define LIBRARY_MAX_RETRIES 3
enum { REFRESH_IDLE, REFRESH_LOADING, REFRESH_FAILED, REFRESH_CANCELLED };
enum { NET_FAMILY_IDLE, NET_FAMILY_CHECKING, NET_FAMILY_UNCONFIRMED };
/* Step of a Steam library sync while refresh_state is REFRESH_LOADING (sync_step; Konto Steam "Synchronizuj bibliotekę",
 * docs/STEAM_LIBRARY_SYNC.md). Native: STEAM_SYNC_* of steam_native.h with sync_fetched/sync_total = licences or apps done
 * of all (0/0 = no count), then NET_SYNC_SAVE; the legacy service: pages of NET_SYNC_APPS. Counts only, never ids. */
enum { NET_SYNC_NONE, NET_SYNC_CONNECT, NET_SYNC_LICENSES, NET_SYNC_APPS, NET_SYNC_PLAYTIME, NET_SYNC_OWNED, NET_SYNC_SAVE, NET_SYNC_COUNT };
typedef struct {
    int logout_state;
    int native_backend,session_memory_only,session_store_error;
    int phase,busy,mode,dns_ok,dns_code,result;
    uint32_t verify_flags,elapsed_ms,revision;
    uint32_t contract_ok,contract_items,contract_zero_minutes,contract_unknown_minutes;
    int pairing;
    char pairing_code[7];
    int auth_present,auth_state,auth_cancel_pending,auth_retries,auth_error;
    uint32_t auth_poll_ms;
    uint64_t auth_expires_at,auth_cooldown_until;
    char auth_attempt[33],auth_steam_id[21];
    char auth_display_name[129];     /* B1: Steam persona name while auth_state 3/7 (RAM only, shown, never logged); "" unknown */
    int licenses_state,licenses_error,licenses_failure;
    int refresh_state,metadata_from_disk,metadata_error;
    uint32_t sync_fetched,sync_total,sync_step;   /* NET_SYNC_* while REFRESH_LOADING */
    uint64_t metadata_updated_at;
    /* Steam's part of the committed catalog: synchronized_at of its snapshot (0 none) and 1 when it came from the disk
     * (metadata.bin) instead of a sync of this run; other providers' parts never change them. */
    uint64_t steam_synced_at;
    int steam_from_disk;
    uint32_t licenses_retries,licenses_retry_seconds;
    uint32_t licenses_total,licenses_fetched,licenses_packages,licenses_page,licenses_pages,licenses_count;
    uint32_t licenses_ids[CONTRACT_MAX_PAGE_GAMES];
    uint64_t licenses_sync;
    char catalog_query[SEARCH_MAX_BYTES+1];
    int catalog,catalog_filter,catalog_sort;
    uint32_t catalog_counts[6],catalog_missing_names,catalog_matches;
    /* Aggregated library (item 66): providers with entries (bit = PROVIDER_*), games (app_type 0) per provider,
     * entries dropped over the provider/total limits, and the provider selection of the catalog view
     * (LIBRARY_PROVIDERS_ALL, or one platform tab). */
    unsigned library_providers,catalog_providers;
    unsigned library_parts;          /* bit p: a part of provider p (Epic, GOG, local) is attached (network_catalog_attach) */
    int steam_catalog;               /* Steam's part (also an empty one) is in the committed catalog (item 15) */
    uint32_t provider_games[PROVIDER_COUNT],library_dropped,family_games,family_state;
    int show_playtime,playtime_ready;
    uint32_t playtime_counts[3];
    uint64_t playtime_sync;
    uint32_t catalog_revision;       /* B3: grows on every catalog commit (sync, attached part, playtime after a session) */
    ContractApp catalog_apps[8];
    SteamQRCode qr;
} NetworkStatus;
/* Item 15 (no provider is required, docs/LIBRARY_PROVIDERS.md "Bez konta Steam"): the Steam account is known - signed
 * in, or reconnecting with its saved session (7, owner kept: offline play from the cached library) - and not logging
 * out. Viewing and launching may use it; operations that need the network still require auth_state 3. */
static inline int network_steam_known(const NetworkStatus *s){return s->logout_state==LOGOUT_NONE&&(s->auth_state==3||(s->auth_state==7&&s->auth_steam_id[0]));}
/* The committed library may be shown and used: Steam's account known, or a library of other providers only (Epic
 * without a Steam account: Steam's part leaves the catalog whenever its account is not known, the other parts stay). */
static inline int network_library_usable(const NetworkStatus *s){
    return s->catalog&&s->licenses_state==2&&s->logout_state!=LOGOUT_PENDING&&s->logout_state!=LOGOUT_ERROR&&
           (network_steam_known(s)||!(s->library_providers&(1u<<PROVIDER_STEAM)));}
/* Key of the shown library (favourites file, UI cover slots): the SteamID while Steam is known, NETWORK_LIBRARY_OTHERS
 * for a library of other providers only, "" when there is none. Never logged. */
#define NETWORK_LIBRARY_OTHERS "providers"
static inline const char *network_library_owner(const NetworkStatus *s){
    return network_steam_known(s)?s->auth_steam_id:network_library_usable(s)?NETWORK_LIBRARY_OTHERS:"";}
typedef struct NetworkClient NetworkClient;
NetworkClient *network_create(void);
NetworkClient *network_create_with_store(const char *directory);
int network_start(NetworkClient *client,int mode);
int network_logout(NetworkClient *client);
void network_cancel(NetworkClient *client);
void network_login_hide(NetworkClient *client);
/* Nonblocking scheduler; call from the UI loop even outside the login view. */
void network_login_tick(NetworkClient *client);
void network_licenses_page(NetworkClient *client,int delta);
int network_catalog_query(NetworkClient *client,const char *query);
/* Returns the preserved game's row on its new page, or -1 when unavailable. */
int network_catalog_sort(NetworkClient *client,int mode,uint32_t selected_appid);
void network_catalog_default_sort(NetworkClient *client,int mode);
void network_catalog_filter(NetworkClient *client);
/* Applies to future catalog loads; does not mutate the current page. */
void network_catalog_default_filter(NetworkClient *client,int filter);
/* UI 2.0 catalog access (docs/UI_2.md section 5): one lock per call, no page
 * cursor. All need the committed catalog of the signed-in account. */
#define NETWORK_FILTER_NOT_GAMES (-2)   /* every app_type except games ("DLC i inne") */
/* Type filter -1 all, 0..5 one app_type, NETWORK_FILTER_NOT_GAMES. Resets the
 * page cursor when it changes. 0 ok (unchanged too), -1 not ready/EINVAL. */
int network_catalog_set_filter(NetworkClient *client,int filter);
/* Provider selection of the catalog view (item 66 platform tabs): mask of PROVIDER_* bits, LIBRARY_PROVIDERS_ALL for
 * every platform. Resets the page when it changes. 0, or -1 (EINVAL: no known bit; catalog not ready). */
int network_catalog_set_providers(NetworkClient *client,unsigned providers);
/* Also accepts LIBRARY_HIDE_FAMILY in the provider mask. O14: both of the above under one lock with one selection pass (the UI tab change): same values, same page reset;
 * 0 (unchanged too), or -1 (EINVAL: filter or mask invalid, nothing changed; catalog not ready). */
int network_catalog_set_view(NetworkClient *client,int filter,unsigned providers);
/* Commits the library part of another provider (Epic, GOG, local; Steam's part comes from the account worker) into
 * the committed catalog of the signed-in account: apps (managed, ascending, ids tagged with provider; ownership moves to
 * the client on 0 and on failure) replace that provider's previous part; apps == NULL / count 0 removes it. The
 * index is built outside the lock. 0, or -1 with errno: EINVAL (provider/ids), EAGAIN (no committed catalog), ENOMEM. */
int network_catalog_attach(NetworkClient *client,unsigned provider,ContractApp *apps,uint32_t count);
/* Playtime of non-Steam parts (docs/PLAYTIME.md): when set, every part attached for provider Epic first goes through
 * hook (epic_playtime_apply: has_playtime/playtime_minutes from the Epic playtime table). Process-wide, atomic. */
typedef unsigned (*NetworkPlaytimeHook)(ContractApp *apps,uint32_t count);
void network_set_playtime_hook(NetworkPlaytimeHook hook);
/* The attached Epic part again through the hook (after a session changed one game's playtime). 0, 1 no part, -1 errno. */
int network_catalog_playtime_refresh(NetworkClient *client);
/* B3 (docs/PLAYTIME.md "Czas gry po sesji"): after a Steam game session (appid, started_at Unix s) the playtime of that
 * game is read again with a light Player.ClientGetLastPlayedTimes (min_last_played = started_at - 300) on the network
 * worker: first ~10 s later, again ~60 s after that when the minutes did not change; only while signed in (3) as the
 * same account, the request expires 10 min later (offline all the time: nothing). Changed entries are committed (only
 * their has_playtime/playtime_minutes) and saved into metadata.bin. A newer session replaces a pending request.
 * 0, or -1 errno: EINVAL (not a Steam game id), ENOSYS (legacy backend). */
int network_playtime_after_session(NetworkClient *client,uint32_t appid,uint64_t started_at);
/* The read itself (steam_native_playtime_since in the app; a fake in tests), process-wide, atomic; NULL: requests expire
 * without a read. Runs on the network worker with the client's SteamNative. */
struct SteamNative;struct SteamPlaytime;
typedef int (*NetworkPlaytimeReader)(struct SteamNative *native,uint32_t since,struct SteamPlaytime *out,size_t capacity,size_t *count);
void network_set_playtime_reader(NetworkPlaytimeReader reader);
/* Rows [first, first+count) of the current selection (query, filter, sort)
 * into out[count]: rows copied (0 past the end), *total = matches. O(count).
 * -1 when no catalog is committed. */
int network_catalog_window(NetworkClient *client,uint32_t first,uint32_t count,ContractApp *out,uint32_t *total);
/* Position of appid in the current selection; -1 absent or not ready. */
int network_catalog_find(NetworkClient *client,uint32_t appid);
/* Owned record by AppID, any filter or query (binary search of the
 * AppID-sorted records). 0 found, 1 absent, -1 not ready. */
int network_catalog_lookup(NetworkClient *client,uint32_t appid,ContractApp *out);
/* One owned game from the provider, independent of the current UI filter. 0 when unknown. */
uint32_t network_provider_sample(NetworkClient *client,unsigned provider);
void network_licenses_hide(NetworkClient *client);
void network_status(NetworkClient *client,NetworkStatus *status);
/* Use a separate NetworkClient for artwork: API/QR work has its own worker.
 * The main session controls the cache owner and invalidates in-flight images. */
void network_cover_update(NetworkClient *images,const NetworkStatus *account,uint32_t appid);
void network_cover_stats(NetworkClient *images,unsigned *entries,unsigned *bytes);
void network_cover_view(NetworkClient *images,CoverView *view);
/* Download manager support (docs/DOWNLOADS.md). RAM cover slots in use
 * (1..64; 0 = all 64, the default): when shrinking, the most recently used
 * images move into the remaining slots and the rest are freed at once. */
void network_cover_capacity(NetworkClient *images,unsigned slots);
/* Native backend, worker threads (blocking disk IO): the artwork source of appid changed (a local game matched, unmatched
 * or renamed its match, docs/LOCAL_GAMES.md section 11): its RAM covers and disk caches (thumbnail, master, hero) are
 * dropped and the UI drops its slots (the apply epoch moves, as after a custom cover). The player's custom cover choice
 * stays. 0, -1 errno (ENOSYS legacy service, EIO a cache file could not be removed). */
int network_cover_invalidate(NetworkClient *images,uint32_t appid);
/* Full-quality covers (docs/GAME_COVERS.md "Okładki w pełnej jakości"): one selected (appid, kind)
 * of COVER_KIND_DETAIL/CAROUSEL/HERO, debounced like network_cover_update (an owner change clears
 * it and invalidates in-flight work), run as its own job on the images worker when it is idle
 * (one job slot shared with the thumbnails): disk cache of the 420x630 master (or the 960x310
 * hero), else Steam's public assets library_600x900_2x.jpg, library_600x900.jpg, the PICS
 * capsule path (its _2x sibling first) / library_hero.jpg. A failed (appid, kind) is not fetched
 * again for 30 s. appid 0 = nothing selected. Legacy service backend: always unavailable. */
void network_large_update(NetworkClient *images,const NetworkStatus *account,uint32_t appid,int kind);
/* State of the selected (appid, kind): COVER_NONE (not the selection, or its READY result was
 * already handed over: nothing is fetched again until the selection changes), COVER_LOADING,
 * COVER_READY (*pixels ownership moves to the caller - memory_free; *width, *height =
 * cover_kind_size; handed over exactly once) or COVER_UNAVAILABLE (returned while the failure
 * lasts; the caller keeps showing the thumbnail). */
int network_large_take(NetworkClient *images,uint32_t appid,int kind,uint32_t **pixels,unsigned *width,unsigned *height);
/* Custom covers (docs/GAME_COVERS.md "Własna okładka"). Picker: network_cover_pick(appid) lists the
 * candidates of one game on the images worker - Steam's public library assets of the app (2x and 1x
 * capsule, the PICS capsule, header, wide capsule, hero) and, when the player saved a SteamGridDB key,
 * its static portrait grids - then fetches one 180x270 preview per candidate (several short jobs, apply
 * and listing first, grid thumbnails after them). appid 0 closes the picker (in-flight work dropped).
 * network_cover_apply(appid, index) downloads candidate index once (Steam asset <= 2 MiB, SteamGridDB
 * <= 4 MiB, JPEG/PNG), decodes the 420x630 master and the 180x270 thumbnail, stores both in the
 * owner-bound disk caches, saves the choice (cover_choice) and replaces the RAM thumbnail;
 * NETWORK_COVER_RESTORE drops the choice and stores Steam's default cover again. While a choice exists
 * the thumbnail and details/carousel jobs fetch the chosen image instead of Steam's default (the hero
 * background stays Steam's). Legacy service backend: unavailable. */
#define NETWORK_PICK_MAX 18u
#define NETWORK_COVER_RESTORE 0xffffffffu
enum {NET_PICK_NONE,NET_PICK_LISTING,NET_PICK_READY,NET_PICK_FAILED};
/* NO_MATCH: the title search found no game (or the game has no title); RATE: SteamGridDB asked to slow down (429). */
enum {NET_SGDB_NO_KEY,NET_SGDB_OK,NET_SGDB_KEY_REFUSED,NET_SGDB_ERROR,NET_SGDB_EMPTY,NET_SGDB_LISTING,NET_SGDB_NO_MATCH,NET_SGDB_RATE};
#define NETWORK_SGDB_TITLE 128u   /* SGDB_NAME_MAX: name of the SteamGridDB game a title search matched */
#define NETWORK_SGDB_QUERY 101u   /* SGDB_QUERY_MAX + 1: "Szukaj inną nazwą…" */
enum {NET_PICK_STEAM_2X,NET_PICK_STEAM_1X,NET_PICK_STEAM_PICS,NET_PICK_STEAM_HEADER,NET_PICK_STEAM_CAPSULE,NET_PICK_STEAM_HERO,
      NET_PICK_SGDB};   /* candidate kinds (labels in the UI) */
typedef struct {uint8_t kind,state;uint16_t width,height;uint8_t chosen;} NetworkPickItem; /* state COVER_* */
typedef struct {
    uint32_t appid,revision;
    int state,sgdb;                     /* NET_PICK_*, NET_SGDB_* */
    unsigned count;
    uint8_t custom;                     /* the game has a chosen cover now */
    uint8_t sgdb_search;                /* the SteamGridDB part came from a title search (non-Steam game) */
    NetworkPickItem items[NETWORK_PICK_MAX];
    char sgdb_title[NETWORK_SGDB_TITLE];/* that search's matched SteamGridDB game (shown, never logged), "" none */
} NetworkPickStatus;
enum {NET_APPLY_NONE,NET_APPLY_RUNNING,NET_APPLY_DONE,NET_APPLY_FAILED};
void network_cover_pick(NetworkClient *images,const NetworkStatus *account,uint32_t appid);
void network_cover_pick_status(NetworkClient *images,NetworkPickStatus *out);
/* SteamGridDB for games outside Steam (docs/GAME_COVERS.md "SteamGridDB dla gier spoza Steam", 2026-10-29). The picker of
 * an Epic, GOG or local game without a Steam AppID (with a saved key) searches SteamGridDB by the game's title
 * (/api/v2/search/autocomplete, the normalized exact name first, else the first result) and lists that game's grids after
 * the provider's own images; a local game with a Steam AppID keeps the AppID listing.
 * network_cover_titles: where titles come from (fn on worker threads, non-blocking, 0 = out holds the title; the UI glue
 * passes network_title_lookup of the account client). network_cover_pick_query ("Szukaj inną nazwą…"): the open
 * picker of a non-Steam appid lists again with query instead of the title; kept in RAM for that game only (the next game's
 * query replaces it). 0, -1 errno EINVAL (Steam game, empty/too long query), ENOENT (not the open picker), ENOSYS legacy.
 * network_cover_sgdb_auto ("Okładki SteamGridDB dla GOG i Epic"): on - a GOG/Epic game without a chosen cover gets the
 * top-rated grid of an unambiguous title match (exactly one search result with the same normalized name) as its cover,
 * decided once per game (sgdb_match.h: cached on the disk, negative decisions searched again after 7 days; one request at
 * a time, throttled, 429 back-off); off - such games return to the provider's cover. A change drops the RAM covers of
 * GOG/Epic games (the UI drops its own slots). The player's choice always wins and is never touched. */
typedef int (*NetworkTitleFn)(void *context,uint32_t appid,char *out,size_t capacity);
void network_cover_titles(NetworkClient *images,NetworkTitleFn fn,void *context);
int network_cover_pick_query(NetworkClient *images,uint32_t appid,const char *query);
void network_cover_sgdb_auto(NetworkClient *images,int on);
/* Copies the 180x270 preview of a READY candidate (COVER_PIXELS). 0 or -1. */
int network_cover_pick_pixels(NetworkClient *images,unsigned index,uint32_t *pixels);
/* 0 queued, -1 errno (EINVAL index/appid, EBUSY another apply, ENOSYS legacy). */
int network_cover_apply(NetworkClient *images,const NetworkStatus *account,uint32_t appid,uint32_t index);
/* NET_APPLY_* of the last apply (*appid its game) and the change counter: it grows every time a game's
 * cover changed (apply/restore done), *changed = that game. */
int network_cover_apply_state(NetworkClient *images,uint32_t *appid,uint32_t *epoch,uint32_t *changed);
/* Covers on the disk for good (docs/GAME_COVERS.md "Okładki na dysku", 2026-10-28): thumbnails, masters and heroes are
 * public images kept across sign-outs; any valid game id may be asked for (network_cover_update / network_large_update)
 * and is answered from the disk cache - also for a provider that is signed out - while the network is used only for a
 * provider whose account is known.
 * Parallel thumbnails ("Równoległe pobieranie"): NETWORK_COVER_FETCHERS fetcher threads on the images client. The UI
 * hands over, every frame or whenever it changes, the covers it still lacks in priority order (visible rows first, then
 * the prefetched pages; at most NETWORK_PREFETCH_MAX and the RAM slots of network_cover_capacity are used): the fetchers
 * load them from the disk or download them (and store them on the disk) several at a time into the RAM slots, so the
 * following network_cover_update/network_cover_view of each finds it at once. count 0 empties the list. Nothing is fetched
 * twice: an id in flight on a fetcher is not started by the cover job and vice versa; a failure counts as the next
 * visit's attempt (no immediate retry). Legacy service backend: no-op. */
#define NETWORK_COVER_FETCHERS 4u
#define NETWORK_PREFETCH_MAX 64u
void network_cover_prefetch(NetworkClient *images,const NetworkStatus *account,const uint32_t *appids,unsigned count);
/* "Pobierz wszystkie okładki": every game (app_type 0) of library's usable aggregated catalog (all signed-in providers,
 * Steam also offline 7) gets its 180x270 thumbnail in the disk cache, on the fetchers in the background, after the
 * prefetch list. Covers already on the disk count as done at once; per provider at most COVER_DISK_SLOTS games are
 * taken (the disk quota; the rest is counted in skipped). Thumbnails only (details/hero caches stay small LRUs).
 * Interrupted by network_cover_fetch_cancel, an owner change (sign-in/out) or network_cache_clear.
 * 0 started; -1 errno EINVAL, ENOENT (no games), EBUSY (already running), ENOMEM, EAGAIN (no thread), ENOSYS (legacy). */
enum {NET_BULK_IDLE,NET_BULK_RUNNING,NET_BULK_DONE,NET_BULK_CANCELLED};
typedef struct {int state;uint32_t total,done,failed,skipped;} NetworkCoverBulk;   /* progress: (done+failed)/total */
int network_cover_fetch_all(NetworkClient *images,NetworkClient *library,const NetworkStatus *account);
void network_cover_fetch_cancel(NetworkClient *images);
void network_cover_fetch_status(NetworkClient *images,NetworkCoverBulk *out);
/* "Wyczyść cache" (on a fetcher thread): drops the RAM covers and a running bulk download, then removes the cover caches
 * of every provider (thumbnails, masters, heroes) and every provider's metadata file. Kept: account sessions, cover
 * choices, titles.bin, installed games and their records. The Epic extras (catalog answers, epic-art.bin) go with
 * epic_account_command(EPIC_CMD_CLEAR_CACHE). Libraries in RAM stay until the next sync/start (a start without the
 * cache syncs again); the UI drops its own cover slots when the state turns DONE. 0 queued; -1 errno EBUSY (running),
 * EAGAIN, EINVAL, ENOSYS (legacy). State: NET_CLEAR_*; *error errno of a FAILED clear (the rest was still removed). */
enum {NET_CLEAR_NONE,NET_CLEAR_RUNNING,NET_CLEAR_DONE,NET_CLEAR_FAILED};
int network_cache_clear(NetworkClient *images);
int network_cache_clear_state(NetworkClient *images,int *error);
/* Titles of installed games (docs/LIBRARY_PROVIDERS.md "Tytuły zainstalowanych gier"): appids = the installed games of
 * every provider (from the install scan). Their names are taken from the usable catalog, else kept from titles.bin (the
 * provider signed out); a game without a known name is left out (never a made-up name); ids no longer listed are
 * dropped. Persisted only when something changed. Call it on the account client from a worker thread (disk IO) after
 * every install scan and whenever the catalog revision changed. 0, or -1 errno (EINVAL, ENOMEM, IO). */
int network_titles_keep(NetworkClient *library,const uint32_t *appids,unsigned count);
/* Display record of appid: 0 the catalog's (as network_catalog_lookup), 2 only the kept title (provider signed out:
 * appid, app_type, name; not owned as far as launch gates go), 1 unknown, -1 EINVAL. Non-blocking (RAM only). */
int network_title_lookup(NetworkClient *library,uint32_t appid,ContractApp *out);
/* Launch gate of an installed game whose platform account is not known: -1 ready (Steam: network_steam_known; another
 * provider: its bit in known_mask, e.g. 1u<<PROVIDER_EPIC from epic_account_known), else the PROVIDER_* the player has
 * to sign in to ("Zaloguj się do Steam/Epic Games" - nothing is started). */
static inline int network_launch_sign_in(const NetworkStatus *s,unsigned known_mask,uint32_t appid){
    unsigned p=GAME_ID_PROVIDER(appid);if(p>=PROVIDER_COUNT)return -1;
    return (p==PROVIDER_STEAM?network_steam_known(s):(int)((known_mask>>p)&1u))?-1:(int)p;}
/* Ownership from the loaded catalog (sorted owned apps, DLC included):
 * 1 owned, 0 not owned, -1 unknown (no catalog for the signed-in account). */
int network_owns_app(NetworkClient *client,uint32_t appid);
/* Licence gates (launch, SteamStub unwrap, DLC unlock): 1 personal, 2 shared (revalidate the copy), 0 absent, -1 unknown.
 * As network_owns_app
 * but only from a library synchronized with Steam in this session; -2 when
 * the catalog is the on-disk snapshot of an earlier session (a refund or an
 * expired licence would still be listed there), or a retained Family row. */
int network_owns_app_live(NetworkClient *client,uint32_t appid);
/* Calls run on the network worker, which alone owns the CM session
 * (SteamNative). Other threads queue a call and wait or poll for it; the
 * worker runs it between jobs, only while signed in (auth_state 3, no
 * logout) as the expected owner (SteamID text, "" = any account). The call
 * struct is owned by the caller and must stay valid until it is done or
 * withdrawn. result: run()'s return value, NETWORK_CALL_OFFLINE when the
 * account was not ready, STEAM_IO_CANCELLED when the client stopped. */
struct SteamNative;
typedef int (*NetworkNativeFn)(void *context,struct SteamNative *native);
#define NETWORK_CALL_QUEUE 8
#define NETWORK_CALL_OFFLINE 1
enum {NETWORK_CALL_IDLE,NETWORK_CALL_QUEUED,NETWORK_CALL_RUNNING,NETWORK_CALL_DONE};
typedef struct NetworkNativeCall {
    NetworkNativeFn run; void *context;
    char owner[21];
    int state,result;                 /* written by the client under its lock */
    int interruptible;               /* forward cancel to an active CM read */
    struct NetworkNativeCall *next;   /* internal queue link */
} NetworkNativeCall;
/* 0 queued, -1 errno: EINVAL, EBUSY (call already queued/running or queue
 * full), ENOSYS (legacy service backend). */
int network_native_submit(NetworkClient *client,NetworkNativeCall *call);
/* 1 done (call->result valid, state DONE), 0 still queued/running. */
int network_native_poll(NetworkClient *client,NetworkNativeCall *call);
/* Blocking submit+wait for worker threads (never the UI thread). While the
 * call is queued, *cancel (may be NULL) withdraws it (STEAM_IO_CANCELLED);
 * a running call is awaited after signalling cancellation if interruptible.
 * Returns call->result, or -1 when submit failed. */
int network_native_call(NetworkClient *client,NetworkNativeCall *call,atomic_int *cancel);
/* Removes a queued call, or waits until a running one finishes. */
void network_native_withdraw(NetworkClient *client,NetworkNativeCall *call);
void network_destroy(NetworkClient *client);
#endif
