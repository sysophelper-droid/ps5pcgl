/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PROVIDER_H
#define PS5PCGL_PROVIDER_H
/* Game providers (item 65, docs/research/DESIGN_H.md section 1, docs/PROVIDERS.md). One ProviderOps table per
 * platform (Steam, Epic, ...); the network worker drives the account and the library through it exactly as it
 * drove SteamNative before (synchronous calls on the worker thread that owns the instance). Game ids carry the
 * provider in their top 4 bits (game_id.h). Return codes: 0, or the shared transport codes STEAM_IO_*
 * (steam_transport.h, negative); providers map their own errors onto them. Nothing here is logged: QR payloads,
 * user codes, owners and tokens are secrets; diagnostics carry only fixed stage/result codes. */
#include "game_id.h"
#include "metadata_cache.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
/* Account states = contract auth_states (contract/enums.json), shared by every provider. */
enum {PROVIDER_AUTH_SIGNED_OUT=0,PROVIDER_AUTH_WAITING=1,PROVIDER_AUTH_CONNECTING=2,PROVIDER_AUTH_SIGNED_IN=3,PROVIDER_AUTH_DENIED=4,
      PROVIDER_AUTH_CANCELLED=5,PROVIDER_AUTH_EXPIRED=6,PROVIDER_AUTH_RECONNECTING=7,PROVIDER_AUTH_INVALID=8,PROVIDER_AUTH_FAILED=9};
/* Where the session lives (same values as STEAM_STORE_*). */
enum {PROVIDER_STORE_RAM=0,PROVIDER_STORE_EMPTY=1,PROVIDER_STORE_SAVED=2,PROVIDER_STORE_PENDING=3,PROVIDER_STORE_ERROR=4};
#define PROVIDER_QR_MAX 520          /* QR payload: Steam challenge URL (< 256), Epic verification URL (<= 512) */
#define PROVIDER_USER_CODE_MAX 33    /* code shown beside the QR ("" when the QR carries everything) */
#define PROVIDER_OWNER_MAX 65        /* account key: Steam SteamID64 digits, Epic account id (32 hex) */
#define PROVIDER_REF_MAX 129         /* artwork reference (Steam library asset path) */
#define PROVIDER_ARTWORK_REFS 4      /* candidates per large artwork kind */
typedef struct {
    int state;                        /* PROVIDER_AUTH_* */
    int result;                       /* provider result code of the last step (Steam EResult), not secret */
    int storage;                      /* PROVIDER_STORE_* */
    unsigned poll_ms;                 /* WAITING: poll interval */
    uint64_t expires_at;              /* WAITING: Unix seconds when the QR/device code expires */
    char qr[PROVIDER_QR_MAX];         /* WAITING: QR payload (secret) */
    char user_code[PROVIDER_USER_CODE_MAX];
    char owner[PROVIDER_OWNER_MAX];   /* SIGNED_IN/RECONNECTING: account key (secret), else "" */
    char display_name[129];           /* SIGNED_IN/RECONNECTING: account display name (Steam persona), shown, never logged; "" unknown */
} ProviderStatus;
/* Opaque per-provider instance, owned by one worker thread. */
typedef struct Provider Provider;
/* Later steps (DESIGN_H 1.4 steps 5-7, with Epic): installer (download_manager), cloud (cloud_sync) and launch
 * (game_launch) tables. Until then Steam runs through download_manager/steam_cloud/game_launch directly and
 * those modules refuse game ids of other providers (ENOTSUP / GAME_LAUNCH_E_UNAVAILABLE). */
typedef struct ProviderInstaller ProviderInstaller;
typedef struct ProviderCloud ProviderCloud;
typedef struct ProviderLaunch ProviderLaunch;
typedef struct ProviderOps {
    int id;                           /* PROVIDER_* (game_id.h) */
    const char *key;                  /* game_id_provider_key(id): paths, files, session store */
    const char *label;                /* UI name ("Steam", "Epic Games") */
    /* ---- account (worker thread) ---- */
    /* store_dir: private root for the session store (NULL = RAM only). NULL when out of memory. */
    Provider *(*create)(atomic_int *cancelled,const char *store_dir);
    void (*destroy)(Provider *);
    int (*login_begin)(Provider *);                      /* QR: WAITING with qr/expires_at, or an error */
    /* Advances the account: QR polling (WAITING -> SIGNED_IN/DENIED/EXPIRED...), reconnect retries
     * (RECONNECTING), session keep-alive (SIGNED_IN). Cheap when nothing is due. */
    int (*login_poll)(Provider *);
    void (*login_cancel)(Provider *);                    /* CANCELLED, QR wiped */
    int (*restore)(Provider *);                          /* saved session -> RAM: 1 durable pending logout, 0, or error */
    /* Optional (O1): restore without the network - 2: a saved session was read now and is RECONNECTING with its owner, so
     * the cached library is shown before reconnect() runs; 1, 0 and errors as restore(). NULL = restore() does both. */
    int (*restore_saved)(Provider *);
    int (*reconnect)(Provider *);                        /* signed-in session after a network loss */
    void (*interrupt)(Provider *);                       /* drop the connection (never reuse a broken stream) */
    int (*logout)(Provider *);                           /* durable fence + credentials removed (SIGNED_OUT) */
    int (*finish_logout)(Provider *);                    /* after caches were cleared: fence removed */
    void (*status)(const Provider *,ProviderStatus *);
    /* ---- library ---- */
    /* Owned games of the signed-in account, ids tagged with this provider, at most CONTRACT_MAX_LIBRARY_GAMES.
     * *out (apps managed, caller frees) only on 0; on error *out is untouched. */
    int (*library)(Provider *,MetadataSnapshot *out);
    /* Optional (NULL: no progress): progress of the next library() calls on this instance (Steam: STEAM_SYNC_* steps,
     * Konto Steam, docs/STEAM_LIBRARY_SYNC.md); NULL progress turns it off. Called on the worker thread, counts only. */
    void (*library_progress)(Provider *,void (*progress)(void *context,unsigned step,uint32_t done,uint32_t total),void *context);
    /* Optional (NULL: no connectivity probe). */
    int (*probe)(atomic_int *cancelled);
    /* ---- artwork: instance-free, used by the images client (no session) ---- */
    /* 1 when id is a game of owner's synchronized library (artwork may be fetched/cached for it). */
    int (*artwork_known)(const char *owner,uint32_t id);
    /* Default library thumbnail image (compressed, managed buffer). */
    int (*cover)(const char *owner,uint32_t id,atomic_int *cancelled,unsigned char **body,size_t *size);
    /* Ordered candidates of a large artwork kind (COVER_KIND_DETAIL / COVER_KIND_HERO) for asset(); count. */
    unsigned (*artwork_refs)(const char *owner,uint32_t id,int kind,char refs[][PROVIDER_REF_MAX],unsigned capacity);
    /* One named public asset of id, at most limit bytes: 0, STEAM_IO_NOT_FOUND (try the next candidate), error. */
    int (*asset)(uint32_t id,const char *ref,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size);
    /* Optional (other providers than Steam, whose account is not the NetworkClient's): writes the account key of the
     * library whose artwork is known right now ("" none) - the owner of that provider's cover caches. Instance-free. */
    void (*artwork_owner)(char *out,size_t capacity);
    /* ---- public store data (optional, instance-free, docs/GAME_DESCRIPTIONS.md) ---- */
    /* Steam AppID of the game's public Steam store page (Steam: the id itself; local games: steam_appid.txt or the match of
     * docs/LOCAL_GAMES.md section 11), 0 none. Non-blocking. NULL: never (Epic, GOG). Lets the cover picker list
     * SteamGridDB grids of a non-Steam game. */
    uint32_t (*steam_appid)(uint32_t id);
    /* Descriptions of the game in plain UTF-8 (docs/GAME_DESCRIPTIONS.md): out the short one (one line, HTML stripped,
     * <= capacity-1 bytes, cut on a character boundary), full the whole one (html_text_convert with HTML_TEXT_MULTILINE,
     * <= full_capacity-1 bytes; "" when the platform has only the short one). Blocking (game_meta.c worker; network allowed,
     * no account). 0 at least one found, STEAM_IO_NOT_FOUND the provider has none (cached as "Brak opisu"), other STEAM_IO_*
     * transient (retried later). NULL: game_meta.c uses the public Steam store page of steam_appid() when that hook exists
     * (Steam, local games), else "Brak opisu". Epic: its catalog cache (no network); GOG: api.gog.com/products/<id>. */
    int (*description)(uint32_t id,atomic_int *cancelled,char *out,size_t capacity,char *full,size_t full_capacity);
    /* ---- later steps ---- */
    const ProviderInstaller *installer;
    const ProviderCloud *cloud;
    const ProviderLaunch *launch;
} ProviderOps;

/* Registry (start-up, any thread; lock-free). 0 registered (again: same table), -1 errno: EINVAL (id/key mismatch,
 * missing account/library/artwork operations), EEXIST (another table already holds the id). */
int provider_register(const ProviderOps *ops);
const ProviderOps *provider_ops(unsigned provider);
/* Table of the provider a game id belongs to; NULL when that provider is not registered. */
const ProviderOps *provider_for_game(uint32_t id);
#ifdef PROVIDER_TEST
void provider_registry_reset_for_test(void);
#endif

/* Local games (provider_local.c, docs/LOCAL_GAMES.md): no account, the library of local_library.c. */
const ProviderOps *provider_local_ops(void);
/* Steam (provider_steam.c): SteamNative behind ProviderOps. */
const ProviderOps *provider_steam_ops(void);
struct SteamNative;
/* The CM session of a Steam instance, for the Steam-typed native calls (download manager, Steam Cloud). */
struct SteamNative *provider_steam_native(Provider *);
#endif
