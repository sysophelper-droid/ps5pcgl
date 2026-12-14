/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GAME_META_H
#define PS5PCGL_GAME_META_H
/* "Dane gier" worker (docs/GAME_DESCRIPTIONS.md, docs/LOCAL_GAMES.md section 11): one thread for the public store data of
 * games, one network request at a time, at least GAME_META_GAP_MS apart:
 *  - descriptions of the game on the details screen (ProviderOps.description of its provider), cached on the disk
 *    (descriptions.bin: found and "none" answers, refreshed after 30 / 7 days; transient failures are retried in RAM);
 *  - "Wyszukaj dane gry…" (store search of the player's query, up to 10 results) and the player's pick / "Usuń dopasowanie" /
 *    "Zmień nazwę" of local games (local_library.c writes local-meta.bin);
 *  - the automatic metadata of local games: steam_appid.txt names and the unique exact search by folder name.
 * UI-thread calls never block (state copies under a mutex). Nothing is logged except fixed codes and counts. */
#include "html_text.h"
#include "local_library.h"
#include "steam_store.h"
#include <stdint.h>
#define GAME_META_GAP_MS 2000u              /* between two store requests */
#define GAME_META_CACHE_MAX 256u            /* descriptions kept on the disk (LRU) */
#define GAME_META_CACHE_FILE "descriptions.bin"
#define GAME_META_CACHE_LOCK "descriptions.lock"
#define GAME_META_FOUND_TTL_S (30u*86400u)
#define GAME_META_NONE_TTL_S (7u*86400u)
#define GAME_META_RETRY_MS 60000u           /* a transient failure of one game, in RAM */
#define GAME_META_QUERY_MAX STEAM_STORE_TERM_MAX
/* Full descriptions (2026-10-30, the details tab "Opis"; docs/GAME_DESCRIPTIONS.md section 4): fetched together with the short
 * one, kept apart in RAM and in descriptions-full.bin. At most GAME_META_FULL_ENTRIES games and memory_share(BASE, 1, 256, CAP)
 * text bytes (256 KiB with the 64 MiB budget, 2 MiB from 512 MiB), least recently shown dropped first. */
#define GAME_META_FULL_MAX HTML_TEXT_FULL_MAX   /* one full description incl. NUL (16 KiB, cut with "…") */
#define GAME_META_FULL_ENTRIES 64u
#define GAME_META_FULL_BYTES_BASE (256u*1024u)
#define GAME_META_FULL_BYTES_CAP (2u*1024u*1024u)
#define GAME_META_FULL_FILE "descriptions-full.bin"
typedef struct GameMeta GameMeta;
typedef struct {
    LocalLibrary *local;                    /* NULL: no local games (no automatic lookups, no search/pick) */
    const char *cache_dir;                  /* private root (descriptions.bin); NULL = RAM only */
    void (*covers_changed)(void *ctx,uint32_t id);   /* worker: the artwork source of a game changed (network_cover_invalidate) */
    void *ctx;
    unsigned gap_ms;                        /* 0 = GAME_META_GAP_MS (tests use less) */
    int automatic;                          /* 1: automatic lookups of local games */
} GameMetaConfig;
GameMeta *game_meta_create(const GameMetaConfig *config);
void game_meta_destroy(GameMeta *m);
/* Description of id for the screen (UI thread): asks for it once (the latest call wins), returns the state; out gets the
 * text when READY ("" otherwise). */
/* ERROR (2026-10-30): the last request of the game failed (network); asked again after GAME_META_RETRY_MS or game_meta_retry. */
enum {GAME_META_DESC_NONE=0,GAME_META_DESC_LOADING=1,GAME_META_DESC_READY=2,GAME_META_DESC_MISSING=3,GAME_META_DESC_ERROR=4};
int game_meta_description(GameMeta *m,uint32_t id,char *out,size_t capacity);
/* The full description of id (UI thread, never blocks; asks for the game like game_meta_description). *revision: in, the text
 * the caller holds (0 none); out, the text of READY (0 otherwise). out is written only when READY and the revision changed
 * (16 KiB are not copied every frame). A game whose platform gives only a short text shows that text here. */
int game_meta_full_description(GameMeta *m,uint32_t id,char *out,size_t capacity,uint32_t *revision);
/* "Spróbuj ponownie" of a failed game: asked again at the next free request slot. 0, -1 EINVAL. */
int game_meta_retry(GameMeta *m,uint32_t id);
/* "Wyszukaj dane gry…" of a local game: 0 queued, -1 errno (EINVAL empty/long query, ENOSYS no local games). */
enum {GAME_META_SEARCH_NONE=0,GAME_META_SEARCH_RUNNING=1,GAME_META_SEARCH_READY=2,GAME_META_SEARCH_FAILED=3};
typedef struct {int state;uint32_t id,revision;unsigned count;SteamStoreResult results[STEAM_STORE_RESULTS_MAX];char query[GAME_META_QUERY_MAX+1];} GameMetaSearch;
int game_meta_search(GameMeta *m,uint32_t id,const char *query);
void game_meta_search_status(GameMeta *m,GameMetaSearch *out);
void game_meta_search_clear(GameMeta *m);
/* Changes of a local game (worker; one at a time): pick = result index of the last READY search of id (the result is taken
 * when asked: game_meta_search_clear right after it does not cancel it); unmatch = "Usuń
 * dopasowanie"; rename = "Zmień nazwę" ("" restores). 0 queued, -1 errno (EBUSY another change runs, EINVAL, ENOSYS). */
int game_meta_pick(GameMeta *m,uint32_t id,unsigned index);
int game_meta_unmatch(GameMeta *m,uint32_t id);
int game_meta_rename(GameMeta *m,uint32_t id,const char *name);
/* The last change: state, its game and a counter that moves when one finishes. */
enum {GAME_META_JOB_NONE=0,GAME_META_JOB_RUNNING=1,GAME_META_JOB_DONE=2,GAME_META_JOB_FAILED=3};
int game_meta_job_state(GameMeta *m,uint32_t *id,uint32_t *epoch);
/* Aggregates (diagnostics/tests): automatic lookups done, matched, store requests sent. */
typedef struct {uint32_t lookups,matched,requests,cache_hits,cache_entries,full_entries,full_bytes,full_limit;} GameMetaStats;
void game_meta_stats(GameMeta *m,GameMetaStats *out);
#endif
