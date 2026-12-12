/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAMGRIDDB_H
#define PS5PCGL_STEAMGRIDDB_H
/* SteamGridDB (API v2) client for custom portrait covers. Hosts are pinned: www.steamgriddb.com (API, with the
 * user's key) and cdn2.steamgriddb.com (images, no credentials). The key, URLs and appids are never logged. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define SGDB_KEY_MIN 16
#define SGDB_KEY_MAX 64            /* key chars [A-Za-z0-9], 16..64 (real keys are 32 hex) */
#define SGDB_GRIDS_MAX 24          /* entries kept from one listing */
#define SGDB_URL_MAX 128
#define SGDB_JSON_MAX (512u*1024u) /* listing body limit */
#define SGDB_IMAGE_MAX (4u*1024u*1024u) /* image body limit (full grid) */
#define SGDB_THUMB_MAX (1024u*1024u)
#define SGDB_KEY_FILE "steamgriddb-key.bin"
#define SGDB_KEY_LOCK "steamgriddb-key.lock"
#define SGDB_QUERY_MAX 100         /* title search: bytes of the (trimmed) query, UTF-8 */
#define SGDB_NAME_MAX 128          /* game name kept from a search result (bytes incl. NUL, cut on a character boundary) */
#define SGDB_GAMES_MAX 16          /* search results kept */
#define SGDB_SEARCH_MAX (256u*1024u) /* search body limit */
enum {SGDB_E_KEY=-20 /* 401/403: key missing/invalid */, SGDB_E_RESPONSE=-21 /* bad JSON / success:false */,
      SGDB_E_RATE=-22 /* 429 (title search and game grids only): back off, *retry_after seconds (0 unknown) */};
/* score: the grid's rating (upvotes - downvotes as the API reports it; absent 0), used to pick the top-rated grid. */
typedef struct {uint32_t id;int32_t score;uint16_t width,height;uint8_t png;char url[SGDB_URL_MAX],thumb[SGDB_URL_MAX];} SgdbGrid;
typedef struct {uint32_t id;char name[SGDB_NAME_MAX];} SgdbGame;   /* SteamGridDB game (search result); the name is shown, never logged */
int sgdb_key_valid(const char *key);                  /* 1/0 */
/* 1 when url is a pinned grid (thumb=0: https://cdn2.steamgriddb.com/grid/<32 lowercase hex>.png|.jpg|.jpeg)
 * or thumb (thumb=1: https://cdn2.steamgriddb.com/thumb/<32 lowercase hex>.png|.jpg) URL, shorter than SGDB_URL_MAX. */
int sgdb_url_valid(const char *url,int thumb);
/* Pure parser (tests): keeps only static, non-nsfw, non-humor, non-epilepsy entries (nsfw/humor/epilepsy must be
 * present and false; "animated", if present, false) with png/jpeg mime matching the url extension, valid pinned
 * url+thumb, integer id >= 1, width/height in 100..4000 and a portrait ratio (h >= w); "score" a number,
 * truncated and clamped to -1000000..1000000 (absent or not a number: 0); duplicate ids dropped; in
 * server order, at most min(capacity,SGDB_GRIDS_MAX). 0 ok (count may be 0), SGDB_E_RESPONSE on malformed JSON
 * (trailing data included), size 0 or > SGDB_JSON_MAX, success != true or data not an array. */
int sgdb_parse_grids(const char *json,size_t size,SgdbGrid *out,unsigned capacity,unsigned *count);
/* Blocking (worker threads): GET the listing with the key. 0 ok (404 = game unknown to SteamGridDB → 0 with count 0),
 * SGDB_E_KEY on 401/403 or a key failing sgdb_key_valid (no IO), STEAM_IO_PROTOCOL on bad arguments (appid 0),
 * STEAM_IO_* (steam_transport.h) on transport errors (STEAM_IO_LIMIT: body > SGDB_JSON_MAX), SGDB_E_RESPONSE otherwise.
 * cancel may be NULL (not cancellable); 15 s overall deadline. */
int sgdb_grids(const char *key,uint32_t appid,SgdbGrid *out,unsigned capacity,unsigned *count,atomic_int *cancel);
/* Title search (docs/GAME_COVERS.md "SteamGridDB dla gier spoza Steam"). Pure parser of
 * /api/v2/search/autocomplete: entries with an integer id >= 1 and a non-empty string name (control characters become
 * spaces, cut to SGDB_NAME_MAX-1 bytes on a UTF-8 boundary), duplicate ids dropped, server order, at most
 * min(capacity,SGDB_GAMES_MAX). 0 ok (count may be 0), SGDB_E_RESPONSE as sgdb_parse_grids (size > SGDB_SEARCH_MAX). */
int sgdb_parse_search(const char *json,size_t size,SgdbGame *out,unsigned capacity,unsigned *count);
/* Blocking: GET /api/v2/search/autocomplete/<query, percent-encoded> with the key. query: leading/trailing spaces
 * trimmed, then 1..SGDB_QUERY_MAX bytes without control characters (else STEAM_IO_PROTOCOL, no IO). 0 ok (404 -> 0 with
 * count 0), SGDB_E_KEY (401/403 or an invalid key, no IO), SGDB_E_RATE (429; *retry_after, may be NULL), STEAM_IO_*
 * (STEAM_IO_LIMIT: body > SGDB_SEARCH_MAX), SGDB_E_RESPONSE otherwise. 15 s deadline; cancel may be NULL. */
int sgdb_search(const char *key,const char *query,SgdbGame *out,unsigned capacity,unsigned *count,unsigned *retry_after,atomic_int *cancel);
/* Blocking: the grids of a SteamGridDB game id (/api/v2/grids/game/<id>, same filters and parser as sgdb_grids). Codes as
 * sgdb_search; game 0 -> STEAM_IO_PROTOCOL; 404 -> 0 with count 0. */
int sgdb_grids_game(const char *key,uint32_t game,SgdbGrid *out,unsigned capacity,unsigned *count,unsigned *retry_after,atomic_int *cancel);
/* Blocking: GET a pinned cdn2 URL (sgdb_url_valid, grid or thumb), no credentials sent, body <= limit (1..SGDB_IMAGE_MAX),
 * body must start with the JPEG (FF D8 FF) or PNG (89 50 4E 47 0D 0A 1A 0A) signature; an animated PNG (acTL before
 * IDAT) or a PNG truncated before IDAT is refused. 0 (*body from memory_alloc, NUL-terminated past *size, caller
 * memory_free), STEAM_IO_NOT_FOUND (404/410), STEAM_IO_LIMIT (too big), STEAM_IO_PROTOCOL (bad URL/limit, not
 * JPEG/PNG, unexpected status), STEAM_IO_ERROR (429/5xx), other STEAM_IO_*. cancel may be NULL. */
int sgdb_fetch(const char *url,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size);
/* Private key storage in the private root directory (app_paths_private_root() or a test dir, mode 0700): file
 * SGDB_KEY_FILE (0600, atomic PrivateStore write, lock SGDB_KEY_LOCK), fixed 76-byte record: "SGDK", version 1,
 * key length, 2 zero bytes, key zero-padded to SGDB_KEY_MAX, CRC-32 (LE) of the preceding 72 bytes.
 * load: 0 loaded, 1 absent, -1 errno (EINVAL: corrupt record; key[] is zeroed on every non-0 result).
 * save: -1/EINVAL when !sgdb_key_valid. remove: 0 also when absent. Every stack copy of the key is wiped. */
int sgdb_key_load(const char *directory,char key[SGDB_KEY_MAX+1]);
int sgdb_key_save(const char *directory,const char *key);
int sgdb_key_remove(const char *directory);
#endif
