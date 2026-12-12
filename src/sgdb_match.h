/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_SGDB_MATCH_H
#define PS5PCGL_SGDB_MATCH_H
/* SteamGridDB covers of games outside Steam (docs/GAME_COVERS.md "SteamGridDB dla gier spoza Steam", 2026-10-29): title
 * normalization and matching, the gate that keeps one SteamGridDB API request at a time (throttled, 429 back-off), and
 * the cache of automatic matches (SGDB_MATCH_FILE in the private root). Nothing here is logged: titles, queries, game
 * ids, SteamGridDB ids and URLs never reach diagnostics (callers emit fixed codes and counts only). */
#include "steamgriddb.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define SGDB_MATCH_MAX 2048u                 /* cached decisions (oldest check evicted when full) */
#define SGDB_MATCH_FILE "sgdb-matches.bin"
#define SGDB_MATCH_LOCK "sgdb-matches.lock"
#define SGDB_MATCH_RETRY_S (7u*24u*3600u)    /* a negative decision is searched again after 7 days */
#define SGDB_MATCH_RECORD 32u
#define SGDB_NORM_MAX 256u                   /* normalized title bytes (incl. NUL) */
#ifndef PS5PCGL_SGDB_GAP_MS
#define PS5PCGL_SGDB_GAP_MS 300              /* at least this long between two SteamGridDB API requests */
#endif
#define SGDB_RATE_DEFAULT_S 60u              /* 429 without a usable Retry-After */
/* ---- matching (pure) ---- */
/* Normalized title: ASCII letters lowercased, digits kept, '&' -> "and", other ASCII (spaces, punctuation) dropped,
 * the marks ™ ® ©, the no-break space and typographic quotes/dashes (‘ ’ “ ” – —) dropped, any other UTF-8 sequence
 * kept as is. Length (0: nothing left / bad arguments); out is
 * always NUL-terminated (cut on a character boundary when cap is too small). */
size_t sgdb_normalize(const char *title,char *out,size_t cap);
enum {SGDB_FIND_EXACT=0 /* normalized names equal */,SGDB_FIND_FIRST=1 /* manual: no exact name, the first result */,
      SGDB_FIND_NONE=2 /* no result */,SGDB_FIND_AMBIGUOUS=3 /* strict: several exact names */,SGDB_FIND_INEXACT=4 /* strict: results, none exact */};
/* Index of the game to use, or -1; *outcome SGDB_FIND_*. strict (automatic covers): exactly one result whose normalized
 * name equals the normalized title. Otherwise (picker): the first exact one, else the first result. */
int sgdb_match_pick(const char *title,const SgdbGame *games,unsigned count,int strict,int *outcome);
/* Top-rated grid: the highest score, the earliest (server order) on a tie. 0 when count is 0. */
unsigned sgdb_top_grid(const SgdbGrid *grids,unsigned count);
/* ---- the request gate (process-wide, any thread) ---- */
/* Waits for the turn (one SteamGridDB API request at a time, PS5PCGL_SGDB_GAP_MS after the previous one ended, the
 * 429 back-off) for at most wait_ms. 0 entered (call sgdb_gate_leave), SGDB_E_RATE (back-off longer than wait_ms, or the
 * turn did not come), STEAM_IO_CANCELLED (*cancel set; may be NULL). */
int sgdb_gate_enter(atomic_int *cancel,unsigned wait_ms);
/* rc of the request; SGDB_E_RATE starts the back-off: retry_after seconds (0: SGDB_RATE_DEFAULT_S, at most 3600). */
void sgdb_gate_leave(int rc,unsigned retry_after);
void sgdb_gate_reset(void);                  /* tests */
/* Gated title search, then the grids of the chosen game (two requests through the gate). 0: *outcome SGDB_FIND_*;
 * EXACT/FIRST fill *game and grids (*count may be 0, the game has no matching grid). Errors: sgdb_search / sgdb_grids_game
 * codes, SGDB_E_RATE also from the gate, STEAM_IO_CANCELLED. title: the query (trimmed by sgdb_search). */
int sgdb_find(const char *key,const char *title,int strict,unsigned wait_ms,SgdbGame *game,SgdbGrid *grids,unsigned capacity,
              unsigned *count,int *outcome,atomic_int *cancel);
/* ---- automatic matches (SGDB_MATCH_FILE) ---- */
enum {SGDB_MATCH_FOUND=1,SGDB_MATCH_MISSING=2};
enum {SGDB_APPLIED_THUMB=1,SGDB_APPLIED_MASTER=2};   /* the disk cache of that kind holds this grid now */
/* id: game id (GOG/Epic); game: SteamGridDB game id (FOUND); checked: Unix seconds of the decision; ext 0 .jpg 1 .png
 * 2 .jpeg and hash: the grid https://cdn2.steamgriddb.com/grid/<hash hex>.<ext> (FOUND only). */
typedef struct {uint32_t id,game,checked;uint8_t state,applied,ext;uint8_t hash[16];} SgdbMatch;
int sgdb_match_set_url(SgdbMatch *m,const char *url);           /* 0, -1 not a pinned grid URL (sgdb_url_valid) */
int sgdb_match_url(const SgdbMatch *m,char url[SGDB_URL_MAX]);  /* 0 (FOUND), -1 */
/* 1: the decision holds at now (FOUND; MISSING younger than SGDB_MATCH_RETRY_S - a clock that went back counts as fresh). */
int sgdb_match_fresh(const SgdbMatch *m,uint32_t now);
/* File codec (pure, tests): "SGDM", version 1, 3 zero bytes, count (u32 LE), count records of SGDB_MATCH_RECORD bytes
 * (id, game, checked u32 LE; state, applied, ext, 0; hash), CRC-32 (LE) of everything before. Records ascending by id;
 * FOUND: game != 0, ext <= 2, applied <= 3; MISSING: game, applied, ext and hash zero. decode: -1 EINVAL on anything else
 * (the caller starts empty and the next write replaces the file). */
int sgdb_match_encode(const SgdbMatch *entries,unsigned count,unsigned char *out,size_t capacity,size_t *size);
int sgdb_match_decode(const unsigned char *data,size_t size,SgdbMatch *entries,unsigned capacity,unsigned *count);
/* Store (worker threads; one process-wide table read once per directory, PrivateStore 0600, atomic replace).
 * get: 0 found, 1 none, -1 errno (unreadable: callers treat it as none). put: adds/replaces and writes the file; a full
 * table drops the entry checked longest ago. clear: file and table ("Wyczyść cache"). reset: RAM only (tests, destroy). */
int sgdb_match_get(const char *dir,uint32_t id,SgdbMatch *out);
int sgdb_match_put(const char *dir,const SgdbMatch *m);
int sgdb_match_clear(const char *dir);
void sgdb_match_reset(void);
#endif
