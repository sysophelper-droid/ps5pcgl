/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_LIBRARY_H
#define PS5PCGL_GOG_LIBRARY_H
/* GOG library (docs/research/GOG_DESIGN.md §2): embed.gog.com account/getFilteredProducts (pages of 100, games only),
 * api.gog.com products?ids= (batches of 50: game_type, Windows support, images, DLC links), classification
 * (Windows / DLC / unsupported, packs dropped) and the stable product id <-> game id registry gog-ids.bin
 * (GOG ids reach ~2.1e9, above the 28 bits of GAME_ID_LOCAL). Access token, product ids and titles are secrets for
 * diagnostics: this module never logs; callers report only return codes and counts. Blocking calls are for worker
 * threads only. Stage 2 (account, docs/GOG.md): user/data/games (owned DLC), the catalog cache gog-catalog.bin and
 * gog_library_sync; the ContractApp mapping lives in provider_gog.c. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define GOG_LIBRARY_ITEMS_MAX 10000u           /* = GOG_LIBRARY_PAGES_MAX x 100 */
#define GOG_LIBRARY_PAGES_MAX 100u
#define GOG_PRODUCTS_BATCH 50u                 /* ids per products?ids= request */
#define GOG_PRODUCTS_ANSWER_MAX (2u*GOG_PRODUCTS_BATCH) /* objects in one products answer (more -> GOG_E_RESPONSE) */
#define GOG_DLCS_MAX 2000u                     /* expanded_dlcs / dlcs.products entries of one product (more -> GOG_E_RESPONSE) */
#define GOG_REGISTRY_MAX 20000u
#define GOG_REGISTRY_KEY_MAX 63u               /* registry key bytes (GOG_DESIGN §2.3: text key <= 63 B) */
#define GOG_REGISTRY_DEP_PREFIX "gog-dep:"     /* key of a dependency package: prefix + id [A-Za-z0-9_.-] (§3.8) */
#define GOG_JSON_MAX (4u*1024u*1024u)          /* one library page / products answer */
#define GOG_PRODUCT_ID_MAX ((UINT64_C(1)<<53)-1) /* exact in a JSON number */
#define GOG_TITLE_MAX 128                      /* UTF-8, cut on a code point boundary */
#define GOG_IMAGE_URL_MAX 256                  /* https://{images[-1..4].gog-statics.com|images[-1..4].gog.com}/[A-Za-z0-9_./-] */
#define GOG_LIBRARY_TOKEN_MAX 2048u            /* = GOG_TOKEN_MAX */
#define GOG_RETRIES 3u                         /* attempts for 429/5xx/transport errors, backoff 1 s, 2 s */
#define GOG_REGISTRY_FILE "gog-ids.bin"
#define GOG_REGISTRY_LOCK "gog-ids.lock"
#define GOG_OWNED_MAX 20000u                   /* ids of user/data/games (games + DLC + movies) */
#define GOG_CATALOG_FILE "gog-catalog.bin"     /* last synchronized library of the account (private, bound by a hash) */
#define GOG_CATALOG_LOCK "gog-catalog.lock"
#define GOG_CATALOG_MAX_AGE_S (30u*86400u)    /* cached products?ids= answers reused this long */
#define GOG_CATALOG_FRESH_S 86400u             /* same checksum.games and a younger cache: no sync requests at all */
#define GOG_LIBRARY_HOST "embed.gog.com"
#define GOG_API_HOST "api.gog.com"
/* Return codes: 0 ok, GOG_LIBRARY_TRUNCATED (>0, data kept up to the limit), STEAM_IO_* (transport; STEAM_IO_LIMIT also
 * for a body over the limit), or: */
enum {GOG_LIBRARY_TRUNCATED=1,
      GOG_E_ARGUMENT=-50 /* bad token/arguments, no IO */,GOG_E_AUTH=-51 /* 401/403 */,GOG_E_RESPONSE=-52 /* malformed / unexpected */,
      GOG_E_THROTTLED=-53 /* 429 after retries */,GOG_E_SERVER=-54 /* 5xx after retries */,GOG_E_PAGING=-55 /* page loop */};
/* GogGame.flags (same values as the planned gog_games.h facts, GOG_DESIGN §7.2). Missing data is not false: WINDOWS is
 * set when any source says Windows; UNSUPPORTED only when a source answered and none did. */
enum {GOG_GAME_DLC=1u<<0,GOG_GAME_WINDOWS=1u<<1,GOG_GAME_UNSUPPORTED=1u<<2 /* no Windows version */,GOG_GAME_COVER_WIDE=1u<<3,
      GOG_GAME_METADATA=1u<<4 /* products?ids= answered */,GOG_GAME_LISTED=1u<<7 /* came from getFilteredProducts */,
      GOG_GAME_OWNED=1u<<8 /* known only from user/data/games: kept when products says "dlc" */};
typedef struct {
 uint32_t id;                 /* GAME_ID(PROVIDER_GOG, registry number) after gog_library_assign_ids, 0 before */
 uint32_t flags;
 uint64_t product;            /* GOG product id, 1..GOG_PRODUCT_ID_MAX */
 uint64_t main_product;       /* DLC: base game product id (0 unknown) */
 char title[GOG_TITLE_MAX];
 char image[GOG_IMAGE_URL_MAX];      /* getFilteredProducts "image" (https, no extension: caller adds a suffix) */
 char logo[GOG_IMAGE_URL_MAX];       /* products images.logo2x (or logo): landscape -> GOG_GAME_COVER_WIDE */
 char background[GOG_IMAGE_URL_MAX]; /* products images.background */
} GogGame;
typedef struct {GogGame *games;unsigned count,capacity,truncated;} GogLibrary;
/* token: access token (printable ASCII, no spaces, 1..GOG_LIBRARY_TOKEN_MAX). cancel may be NULL. */
typedef struct {const char *token;atomic_int *cancel;} GogLibraryRequest;
/* Transport hook (same contract as steam_http_get_headers with accept "application/json"; extra_headers carries the
 * Authorization and User-Agent lines and is wiped by the caller). NULL restores steam_http_get_headers. */
typedef int (*GogLibraryHttp)(const char *host,const char *path,const char *extra_headers,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status);
void gog_library_set_http(GogLibraryHttp);
int gog_library_init(GogLibrary *,unsigned capacity);   /* 1..GOG_LIBRARY_ITEMS_MAX; 0 or -1 */
void gog_library_free(GogLibrary *);                      /* wipes the records */
GogGame *gog_library_find(GogLibrary *,uint64_t product);
/* "//images-N.gog.com/<path>" or https:// form -> pinned https URL; 0 ok, -1 refused. ext: required suffix check off. */
int gog_image_url(const char *in,char out[GOG_IMAGE_URL_MAX]);
/* ---- pure parsers (a document with trailing garbage, NUL or another shape is GOG_E_RESPONSE) ----
 * getFilteredProducts page {"totalPages":n,"products":[{id,title,image,worksOn{Windows},isGame,isMovie},...]}: appends
 * games (movies / isGame false / invalid or duplicate ids are skipped and counted). *total_pages = totalPages (0..). */
int gog_parse_filtered_page(const char *json,size_t size,GogLibrary *,unsigned *total_pages,unsigned *skipped);
/* products?ids= array [{id,title,game_type,content_system_compatibility{windows},images{logo2x,logo,background},
 * downloads{installers[{os}]},expanded_dlcs[{id}],dlcs{products[{id}]}},...]: applies to known records; game_type
 * "pack" removes the record, "dlc" sets GOG_GAME_DLC; DLC links set main_product of known DLC records. Linear time (hash
 * index); > GOG_PRODUCTS_ANSWER_MAX objects or > GOG_DLCS_MAX DLC entries of one product -> GOG_E_RESPONSE, no change. */
int gog_parse_products(const char *json,size_t size,GogLibrary *,unsigned *matched);
/* Sets GOG_GAME_UNSUPPORTED from the collected Windows data. */
void gog_library_classify(GogLibrary *);
/* ---- public descriptions (2026-10-30, docs/GAME_DESCRIPTIONS.md; no token, nothing logged) ----
 * api.gog.com/products/<id>?expand=description&locale=pl-PL (then en-US when it has neither text): lead -> one line
 * (html_text_convert without HTML_TEXT_MULTILINE, <= lead_capacity-1), full -> multi-line plain text (<= full_capacity-1).
 * Parser: {"id":<id>,"description":{"lead":html,"full":html}} of exactly that product; 0 when either text is non-empty,
 * STEAM_IO_NOT_FOUND none (or no description object), STEAM_IO_PROTOCOL malformed / another id, STEAM_IO_LIMIT budget.
 * Request: + 404/410 STEAM_IO_NOT_FOUND, 429/5xx STEAM_IO_ERROR, another status STEAM_IO_PROTOCOL, transport codes. One
 * attempt per language (the caller, game_meta.c, retries later). Body <= GOG_DESCRIPTION_JSON_MAX. */
#define GOG_DESCRIPTION_JSON_MAX (1024u*1024u)
int gog_parse_description(const char *json,size_t size,uint64_t product,char *lead,size_t lead_capacity,char *full,size_t full_capacity);
/* lang (I18N_LANG_*, 2026-11-02): Polish asks pl-PL then en-US; any other app language en-US only. */
int gog_product_description(uint64_t product,int lang,atomic_int *cancel,char *lead,size_t lead_capacity,char *full,size_t full_capacity);
/* ---- blocking network calls (429/5xx/transport errors retried GOG_RETRIES times) ----
 * pages: every getFilteredProducts page (stops at totalPages, an empty page, or GOG_LIBRARY_PAGES_MAX -> TRUNCATED).
 * products: every record without METADATA, batches of GOG_PRODUCTS_BATCH; ids absent from the answer stay without
 * metadata (not an error). refresh = pages + products + classify into an emptied lib (a failing products step after
 * successful pages is returned, the pages stay). */
int gog_library_pages(const GogLibraryRequest *,GogLibrary *);
int gog_library_products(const GogLibraryRequest *,GogLibrary *);
int gog_library_refresh(const GogLibraryRequest *,GogLibrary *);
/* ---- registry: text key <-> GAME_ID(PROVIDER_GOG,n), n = 1.. in order of first sight, never reused ----
 * Keys (1..GOG_REGISTRY_KEY_MAX B): a game/DLC is its canonical decimal product id ("1207658930"), a dependency package
 * GOG_REGISTRY_DEP_PREFIX + dependency id ("gog-dep:MSVC2017"); both share one numbering (GOG_DESIGN §2.3, §3.8).
 * File GOG_REGISTRY_FILE (PrivateStore, 0600, atomic): "GGID", version 1, 3 zero bytes, count (u32 LE), count x
 * (u8 length + key bytes), CRC-32 (LE) of everything before. A corrupt file fails (errno EINVAL) instead of renumbering. */
typedef struct GogRegistry GogRegistry;
int gog_registry_load(const char *directory,GogRegistry **out);   /* 0 (absent -> empty) / -1 errno */
int gog_registry_save(GogRegistry *,const char *directory);       /* 0 / -1 errno; no-op when unchanged */
void gog_registry_free(GogRegistry *);
unsigned gog_registry_count(const GogRegistry *);
uint32_t gog_registry_lookup(const GogRegistry *,uint64_t product);   /* game id or 0 */
uint64_t gog_registry_product(const GogRegistry *,uint32_t id);       /* 0 when unknown / not GOG */
int gog_registry_assign(GogRegistry *,uint64_t product,uint32_t *id); /* 0 existing, 1 new, -1 invalid/full */
uint32_t gog_registry_lookup_key(const GogRegistry *,const char *key);   /* game id or 0 */
const char *gog_registry_key(const GogRegistry *,uint32_t id);           /* key or NULL; valid until the registry is freed */
int gog_registry_assign_key(GogRegistry *,const char *key,uint32_t *id); /* 0 existing, 1 new, -1 invalid key/full */
/* Sets GogGame.id for every record; number of new ids, or -1 when the registry is full (others keep 0). */
int gog_library_assign_ids(GogLibrary *,GogRegistry *);
/* ---- stage 2: owned DLC, catalog cache, sync ----
 * {"owned":[id,...]}: up to capacity ids (canonical, duplicates dropped); more than capacity -> GOG_E_RESPONSE. */
int gog_parse_owned(const char *json,size_t size,uint64_t *ids,unsigned capacity,unsigned *count);
/* GET embed.gog.com/user/data/games; ids missing from l are appended as GOG_GAME_OWNED records (no title yet). 0,
 * GOG_LIBRARY_TRUNCATED (capacity), or an error (l unchanged). */
int gog_library_owned(const GogLibraryRequest *,GogLibrary *);
/* Full sync into an emptied l: pages, owned, the metadata of cache records (when cache_age_s <= GOG_CATALOG_MAX_AGE_S)
 * for records still without it, products for the rest, OWNED records that are not DLC dropped, classify. cache may be
 * NULL. Return as gog_library_refresh (an owned/products failure after successful pages is returned, the pages stay). */
int gog_library_sync(const GogLibraryRequest *,GogLibrary *,const GogLibrary *cache,int64_t cache_age_s);
/* Progress of the running sync (any thread): step 1 pages (done = pages), 2 owned, 3 products (done/total batches). */
void gog_library_progress(unsigned *step,unsigned *done,unsigned *total);
/* Version 2 (2026-10-29): version 1 caches were written while images-N.gog-statics.com was refused (no image URLs), so
 * they are dropped and the next sync fetches the library again. */
#define GOG_CATALOG_VERSION 2u
/* gog-catalog.bin (PrivateStore, 0600, atomic): "GGCT", version GOG_CATALOG_VERSION, count, saved_at, SHA-256 of "gog-catalog:" + owner,
 * checksum.games, records {flags, product, main_product, title, image, logo, background} with u8/u16 lengths, CRC-32.
 * owner: user id (gog_user_id_valid). save 0 / -1 errno. load: 0 (l initialized with capacity = record count,
 * caller frees), 1 absent / another account / damaged (l empty, uninitialized), -1 errno (ENOMEM, EIO). */
int gog_catalog_save(const char *directory,const char *owner,const char *checksum,int64_t saved_at,const GogLibrary *);
int gog_catalog_load(const char *directory,const char *owner,GogLibrary *out,char checksum[65],int64_t *saved_at);
int gog_catalog_clear(const char *directory);   /* 0 (also when absent) / -1 */
#ifdef GOG_LIBRARY_TEST
void gog_library_test_backoff(unsigned unit_ms);
#endif
#endif
