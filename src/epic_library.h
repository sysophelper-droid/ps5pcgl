/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_EPIC_LIBRARY_H
#define PS5PCGL_EPIC_LIBRARY_H
/* Epic Games library (docs/research/DESIGN_H.md section 3, EPIC_RESEARCH.md section 2): library-service items
 * (cursor paging), launcher assets for platform Windows (label Live), catalog bulk lookup per namespace, owned
 * entitlements, and the stable appName <-> game id registry (provider EPIC in the top 4 bits, DESIGN_H 1.2).
 * Access tokens, accountId, appName, namespaces, catalog ids and titles are secrets for diagnostics: this module
 * never logs; callers report only the return codes below. Blocking calls are for worker threads only. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define EPIC_PROVIDER 1u                      /* PROVIDER_EPIC (DESIGN_H 1.2) */
#define EPIC_GAME_ID(local) ((EPIC_PROVIDER<<28)|((uint32_t)(local)&0x0fffffffu))
#define EPIC_LIBRARY_ITEMS_MAX 5000u          /* games kept from the library (more -> EPIC_LIBRARY_TRUNCATED) */
#define EPIC_ENTITLEMENTS_MAX 20000u
#define EPIC_REGISTRY_MAX 20000u              /* appNames ever registered (numbers are never reused) */
#define EPIC_NAME_MAX 64                      /* appName / namespace / catalogItemId: 1..63 of [A-Za-z0-9._-] */
#define EPIC_TITLE_MAX 128                    /* UTF-8, truncated on a code point boundary */
#define EPIC_IMAGE_URL_MAX 256                      /* https://{cdn1.epicgames.com|cdn2.unrealengine.com|cdn1.unrealengine.com}/... */
#define EPIC_BUILD_MAX 128                    /* assets buildVersion, printable ASCII */
#define EPIC_CURSOR_MAX 256                   /* nextCursor, printable ASCII (URL-encoded on the wire) */
#define EPIC_LIBRARY_TOKEN_MAX 8192u  /* bearer token (eg1 JWT: 4355 B seen live 2026-10-26) = EPIC_TOKEN_MAX; fits steam_transport EXTRA_HEADERS_MAX */
#define EPIC_LIBRARY_PAGES_MAX 200u
#define EPIC_ENTITLEMENT_PAGE 1000u
#define EPIC_JSON_MAX (4u*1024u*1024u)        /* items / catalog / entitlements page body */
#define EPIC_ASSETS_JSON_MAX (8u*1024u*1024u) /* the assets list covers the whole account */
#define EPIC_CATALOG_PATH_MAX 700u            /* ids of one namespace are batched while the path fits */
#define EPIC_RETRIES 3u                       /* attempts for 429/5xx/transport errors, backoff 1 s, 2 s */
#define EPIC_REGISTRY_FILE "epic-ids.bin"
#define EPIC_REGISTRY_LOCK "epic-ids.lock"
#define EPIC_LIBRARY_HOST "library-service.live.use1a.on.epicgames.com"
#define EPIC_LAUNCHER_HOST "launcher-public-service-prod06.ol.epicgames.com"
#define EPIC_CATALOG_HOST "catalog-public-service-prod06.ol.epicgames.com"
#define EPIC_ENTITLEMENT_HOST "entitlement-public-service-prod08.ol.epicgames.com"
/* Return codes: 0 ok, EPIC_LIBRARY_TRUNCATED (>0, data kept up to the limit), STEAM_IO_* from steam_transport.h
 * (transport; STEAM_IO_LIMIT also for a body over the limit), or: */
enum {EPIC_LIBRARY_TRUNCATED=1,
      EPIC_E_ARGUMENT=-40 /* bad token/account/locale/arguments, no IO */, EPIC_E_AUTH=-41 /* HTTP 401/403 */,
      EPIC_E_RESPONSE=-42 /* malformed JSON / unexpected shape or status */, EPIC_E_THROTTLED=-43 /* 429 after retries */,
      EPIC_E_SERVER=-44 /* 5xx after retries */, EPIC_E_PAGING=-45 /* cursor loop or more than EPIC_LIBRARY_PAGES_MAX pages */};
/* EpicGame.flags. Missing data is not false: OFFLINE_KNOWN says whether CAN_RUN_OFFLINE carries information,
 * METADATA whether the catalog answered for this item at all (no title/images/attributes otherwise). */
enum {EPIC_GAME_DLC=1u<<0 /* catalog mainGameItem present */, EPIC_GAME_THIRD_PARTY=1u<<1 /* needs a publisher launcher: unsupported */,
      EPIC_GAME_CAN_RUN_OFFLINE=1u<<2, EPIC_GAME_OFFLINE_KNOWN=1u<<3, EPIC_GAME_OWNERSHIP_TOKEN=1u<<4 /* RequiresOwnershipToken */,
      EPIC_GAME_CLOUD_SAVES=1u<<5 /* CloudSaveFolder set */, EPIC_GAME_WINDOWS_ASSET=1u<<6 /* Windows/Live build exists (installable) */,
      EPIC_GAME_METADATA=1u<<7, EPIC_GAME_COVER_WIDE=1u<<8 /* cover_url is a landscape fallback (crop in UI) */};
enum {EPIC_THIRD_PARTY_NONE=0,EPIC_THIRD_PARTY_UBISOFT=1,EPIC_THIRD_PARTY_EA=2,EPIC_THIRD_PARTY_OTHER=3};
typedef struct {
 uint32_t id;          /* EPIC_GAME_ID(registry number) after epic_library_assign_ids, 0 before */
 uint32_t flags;uint8_t third_party;
 char app_name[EPIC_NAME_MAX],namespace_id[EPIC_NAME_MAX],catalog_item_id[EPIC_NAME_MAX];
 char main_catalog_item_id[EPIC_NAME_MAX]; /* DLC: mainGameItem.id ("" when unknown) */
 char title[EPIC_TITLE_MAX],cover_url[EPIC_IMAGE_URL_MAX],hero_url[EPIC_IMAGE_URL_MAX],build_version[EPIC_BUILD_MAX];
 uint32_t extra;       /* catalog texts for install/launch/cloud (epic_game_extra), 0 none: offset + 1 into EpicLibrary.extra */
 uint64_t catalog_at;  /* Unix seconds of the catalog answer (cache: kept from the sync that fetched it), 0 none */
 uint32_t desc;        /* catalog description / longDescription as plain text (epic_game_description), 0 none: offset + 1 into EpicLibrary.desc */
} EpicGame;
/* games: memory_alloc'd; extra: arena of the catalog texts that few games have (CloudSaveFolder, CloudIncludeList,
 * CloudExcludeList, AdditionalCommandLine: EPIC_EXTRA_COUNT NUL-terminated strings per game that has any). */
typedef struct {EpicGame *games;unsigned count,capacity,truncated;char *extra;size_t extra_used,extra_capacity;char *desc;size_t desc_used,desc_capacity;} EpicLibrary;
enum {EPIC_EXTRA_CLOUD_FOLDER=0,EPIC_EXTRA_CLOUD_INCLUDE=1,EPIC_EXTRA_CLOUD_EXCLUDE=2,EPIC_EXTRA_LAUNCH_ARGS=3,EPIC_EXTRA_COUNT};
#define EPIC_EXTRA_MAX 256u                   /* bytes of one text incl. NUL; longer or non-printable values are dropped */
#define EPIC_EXTRA_ARENA_MAX (2u*1024u*1024u)
/* One catalog text of g ("" when absent). */
const char *epic_game_extra(const EpicLibrary *,const EpicGame *,int which);
/* Descriptions (2026-10-30, docs/GAME_DESCRIPTIONS.md): the catalog's description (one line, <= EPIC_DESC_SHORT_MAX-1 B; dropped
 * when it only repeats the title) and longDescription (multi-line plain text, <= EPIC_DESC_LONG_MAX-1 B; dropped when equal to
 * the short one), html_text_convert'ed, in one arena of at most EPIC_DESC_ARENA_MAX bytes (games past it keep only the short
 * text, then none). UNVERIFIED on live data: which items carry longDescription (absent: the short text is shown). */
#define EPIC_DESC_SHORT_MAX 1024u
#define EPIC_DESC_LONG_MAX (16u*1024u)
#define EPIC_DESC_ARENA_MAX (4u*1024u*1024u)
const char *epic_game_description(const EpicLibrary *,const EpicGame *,int full);   /* "" when absent */
typedef struct {char namespace_id[EPIC_NAME_MAX],catalog_item_id[EPIC_NAME_MAX];} EpicEntitlement;
typedef struct {EpicEntitlement *items;unsigned count,capacity,truncated;} EpicEntitlements;
/* Request context. token: OAuth access token (launcher client), printable ASCII without spaces, 1..EPIC_LIBRARY_TOKEN_MAX.
 * country: 2 uppercase letters, locale: "ll" or "ll-CC"; NULL -> "US" / "en-US". account_id (entitlements only):
 * 32 lowercase hex. cancel may be NULL. */
/* catalog_dir (optional): private directory of the catalog cache (EPIC_CATALOG_FILE): known items reuse it and only new
 * (or older than EPIC_CATALOG_MAX_AGE_S) items are fetched; the cache is rewritten after a successful refresh. */
typedef struct {const char *token,*country,*locale,*account_id;atomic_int *cancel;const char *catalog_dir;} EpicLibraryRequest;
#define EPIC_CATALOG_FILE "epic-catalog.bin"
#define EPIC_CATALOG_LOCK "epic-catalog.lock"
#define EPIC_CATALOG_MAX_AGE_S (30u*86400u)
#define EPIC_CATALOG_FILE_MAX (12u*1024u*1024u)   /* 8 MiB before the descriptions (format 2) */
/* Catalog cache: 0 / -1 errno. apply sets *applied (records reused); clear removes the file (logout).
 * Format 3 (2026-11-02) records the locale of the answers: apply reuses them only for the same locale (a language switch
 * fetches the catalog again), a format 2 file counts as "pl-PL" (it was always fetched so). locale NULL = "en-US". */
int epic_catalog_cache_apply(EpicLibrary *,const char *directory,uint64_t now,unsigned *applied,const char *locale);
int epic_catalog_cache_save(const EpicLibrary *,const char *directory,const char *locale);
int epic_catalog_cache_clear(const char *directory);
/* Locale of the cache (out >= 8 bytes): 0, 1 no cache / an older format, -1 errno. */
int epic_catalog_cache_locale(const char *directory,char *out,size_t capacity);
/* The descriptions of one item of the cache (instance-free: the Epic description hook; capacities >= EPIC_DESC_SHORT_MAX /
 * EPIC_DESC_LONG_MAX, else EINVAL). 0 found (either text may be ""), 1 no cache / an older format (wait for a sync),
 * 2 no such record (the item has no catalog data), 3 the cache is in another locale (wait for the sync in this one),
 * -1 errno (EBADMSG damaged, ENOMEM). */
int epic_catalog_cache_description(const char *directory,const char *namespace_id,const char *catalog_item_id,const char *locale,
                                   char *out,size_t capacity,char *full,size_t full_capacity);
/* Transport hook (integration may route through epic_http): same contract as steam_http_get_headers with
 * accept "application/json"; extra_headers carries the Authorization line and is wiped by the caller. NULL restores
 * the default (steam_http_get_persistent). */
typedef int (*EpicLibraryHttp)(const char *host,const char *path,const char *extra_headers,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status);
void epic_library_set_http(EpicLibraryHttp);       /* process-wide; set before worker threads start */
/* ---- containers (managed memory) ---- */
int epic_library_init(EpicLibrary *,unsigned capacity);   /* capacity 1..EPIC_LIBRARY_ITEMS_MAX; 0 or -1 (no memory/args) */
void epic_library_free(EpicLibrary *);                     /* wipes the records (titles/appNames) before freeing */
int epic_entitlements_init(EpicEntitlements *,unsigned capacity); /* 1..EPIC_ENTITLEMENTS_MAX */
void epic_entitlements_free(EpicEntitlements *);
EpicGame *epic_library_find(EpicLibrary *,const char *app_name);
int epic_name_valid(const char *);                         /* 1/0: 1..63 of [A-Za-z0-9._-] */
int epic_image_url_valid(const char *);                    /* 1/0: pinned image hosts, see EPIC_IMAGE_URL_MAX */
/* ---- pure parsers (tests; a document with trailing garbage, NUL, or not of the expected shape is EPIC_E_RESPONSE) ----
 * Library page {"records":[...],"responseMetadata":{"nextCursor":...}}: appends records with valid appName,
 * namespace, catalogItemId; skips namespace "ue", sandboxType "PRIVATE", appName "1", invalid names and duplicates
 * (counted in *skipped, may be NULL). cursor receives nextCursor (absent, null or "" = last page, as in Legendary); a cursor that is not a
 * printable string <= EPIC_CURSOR_MAX-1 is EPIC_E_RESPONSE. Returns 0 or EPIC_LIBRARY_TRUNCATED once capacity is reached. */
int epic_parse_library_page(const char *json,size_t size,EpicLibrary *,char cursor[EPIC_CURSOR_MAX],unsigned *skipped);
/* Assets array [{appName,namespace,catalogItemId,labelName,buildVersion},...]: for each record with the same
 * appName+namespace sets EPIC_GAME_WINDOWS_ASSET and build_version (only labelName "Live" or absent). *matched may be NULL. */
int epic_parse_assets(const char *json,size_t size,EpicLibrary *,unsigned *matched);
/* Catalog bulk object {"<catalogItemId>":{title,keyImages,customAttributes,mainGameItem,categories},...}: applies to
 * records of namespace_id with that catalogItemId. Items in category "mods" are removed from the library.
 * cover: DieselGameBoxTall > OfferImageTall > DieselStoreFrontTall > DieselGameBox > OfferImageWide (wide -> COVER_WIDE);
 * hero: DieselGameBox > OfferImageWide > DieselStoreFrontWide. Third party: ThirdPartyManagedApp /
 * ThirdPartyManagedProvider (any value; ubisoft/uplay, origin/ea -> kinds) or partnerLinkType "ubisoft". */
int epic_parse_catalog(const char *json,size_t size,const char *namespace_id,EpicLibrary *,unsigned *matched);
/* Entitlements array page: appends ACTIVE entries (active != false, status absent or "ACTIVE") with valid names,
 * not de-duplicated (one item may carry several entitlements); *page_count = elements in the page (paging stops below EPIC_ENTITLEMENT_PAGE). */
int epic_parse_entitlements(const char *json,size_t size,EpicEntitlements *,unsigned *page_count);
/* ---- blocking network calls ----
 * Items: all pages (records appended to lib). Assets: Windows/Live builds. Catalog: every record still without
 * EPIC_GAME_METADATA, ids batched per namespace (comma list) with a per-id retry when a batch is refused or misses
 * ids; 404 or an id absent from the answer leaves the record without metadata (not an error). Refresh = items +
 * assets + catalog into an empty lib; a failing assets or catalog step after successful items is returned but the
 * items stay in lib. 429/5xx/transport errors (ERROR/TIMEOUT/DNS) are retried EPIC_RETRIES times (backoff 1 s, 2 s;
 * Retry-After is not visible through steam_http_get_headers), cancellation is checked between attempts. */
int epic_library_items(const EpicLibraryRequest *,EpicLibrary *);
int epic_library_assets(const EpicLibraryRequest *,EpicLibrary *);
int epic_library_catalog(const EpicLibraryRequest *,EpicLibrary *);
int epic_library_refresh(const EpicLibraryRequest *,EpicLibrary *);
/* Playtime hook (docs/PLAYTIME.md; epic_playtime_library_hook in the app, none by default): FETCH at the end of a
 * refresh whose items step succeeded (request and the fresh records, before ids), IDS at the end of
 * epic_library_assign_ids (request NULL, records with their ids). Never fails the refresh; process-wide, atomic. */
enum {EPIC_LIBRARY_PLAYTIME_FETCH=1,EPIC_LIBRARY_PLAYTIME_IDS=2};
typedef void (*EpicLibraryPlaytime)(int phase,const EpicLibraryRequest *,const EpicLibrary *);
void epic_library_set_playtime(EpicLibraryPlaytime);
int epic_library_entitlements(const EpicLibraryRequest *,EpicEntitlements *);
/* ---- id registry: appName <-> EPIC_GAME_ID(n), n = 1.. in order of first sight, never reused ----
 * File EPIC_REGISTRY_FILE (PrivateStore, 0600, atomic): "EPID", version 1, 3 zero bytes, count (u32 LE), count x
 * (u8 length, name), CRC-32 (LE) of everything before. Loading a corrupt file fails (errno EINVAL) instead of
 * renumbering. */
typedef struct EpicRegistry EpicRegistry;
int epic_registry_load(const char *directory,EpicRegistry **out); /* 0 loaded (absent -> empty), -1 errno */
int epic_registry_save(EpicRegistry *,const char *directory);     /* 0 / -1 errno; no-op when unchanged */
void epic_registry_free(EpicRegistry *);
unsigned epic_registry_count(const EpicRegistry *);
uint32_t epic_registry_lookup(const EpicRegistry *,const char *app_name);  /* game id or 0 */
const char *epic_registry_name(const EpicRegistry *,uint32_t id);          /* NULL when unknown / not EPIC */
/* 0 existing, 1 newly assigned, -1 invalid name or registry full. */
int epic_registry_assign(EpicRegistry *,const char *app_name,uint32_t *id);
/* Sets EpicGame.id for every record; returns the number of new ids (>= 0) or -1 when the registry is full: records
 * already registered still get their ids, the others get 0. Not thread-safe (one registry owner). */
int epic_library_assign_ids(EpicLibrary *,EpicRegistry *);
#ifdef EPIC_LIBRARY_TEST
void epic_library_test_backoff(unsigned unit_ms);  /* backoff unit (default 1000 ms) */
#endif
/* Progress of the running refresh (any thread): step EPIC_PROGRESS_* and done/total of that step (total 0 = unknown). */
enum {EPIC_PROGRESS_NONE=0,EPIC_PROGRESS_ITEMS=1,EPIC_PROGRESS_ASSETS=2,EPIC_PROGRESS_CATALOG=3};
void epic_library_progress(unsigned *step,unsigned *done,unsigned *total);
/* Parallel catalog connections (default 4; 1 in test builds). */
void epic_library_test_workers(unsigned n);
#endif
