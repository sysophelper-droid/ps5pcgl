/* SPDX-License-Identifier: GPL-3.0-or-later
 * Covers the player chose per game (docs/GAME_COVERS.md "Własna okładka"): a Steam library asset of
 * the app (shared.fastly.steamstatic.com/store_item_assets/steam/apps/<appid>/<path>) or a SteamGridDB
 * grid (https://cdn2.steamgriddb.com/grid/<hex>.<ext>). One process-wide table, read once from
 * <private root>/COVER_CHOICE_FILE (PrivateStore: 0600, atomic replace) and kept in RAM; the images
 * worker asks it before fetching a cover. The choices survive logout (the player's decision, 2026-10-25):
 * only the owner-bound image caches go, a chosen cover is fetched again from its reference. The
 * SteamGridDB key stays too. No AppID, path or URL is ever logged. */
#ifndef PS5PCGL_COVER_CHOICE_H
#define PS5PCGL_COVER_CHOICE_H
#include <stddef.h>
#include <stdint.h>
#define COVER_CHOICE_MAX 1024u
#define COVER_CHOICE_REF 128u              /* SGDB_URL_MAX; Steam asset paths are <= 128 bytes too */
#define COVER_CHOICE_FILE "cover-choices.bin"
#define COVER_CHOICE_LOCK "cover-choices.lock"
#define COVER_CHOICE_MAGIC "PS5CCH1\n"
enum { COVER_SOURCE_NONE = 0, COVER_SOURCE_STEAM = 1, COVER_SOURCE_SGDB = 2 };
typedef struct { uint32_t appid; uint8_t source; char ref[COVER_CHOICE_REF]; } CoverChoice;
/* Valid entry: appid != 0, STEAM with a steam_artwork_path_valid path, SGDB with a pinned grid URL. */
int cover_choice_valid(const CoverChoice *choice);
/* Text codec of the file (pure, tests): magic line, then "<appid> <source> <ref>\n" sorted by AppID.
 * decode drops nothing silently: any invalid line, duplicate or unsorted AppID -> -1 EINVAL. */
int cover_choice_encode(const CoverChoice *entries, unsigned count, char *out, size_t capacity, size_t *size);
int cover_choice_decode(const char *text, size_t size, CoverChoice *entries, unsigned capacity, unsigned *count);
/* Blocking (worker threads). The first call of get/put/remove for a directory reads the file. */
/* 0 found (*out), 1 none, -1 errno (file unreadable: treated as no choice by callers). */
int cover_choice_get(const char *directory, uint32_t appid, CoverChoice *out);
/* Replaces/adds the entry and writes the file. 0 or -1 errno (EINVAL, ENOSPC table full). */
int cover_choice_put(const char *directory, const CoverChoice *choice);
/* Removes appid's entry (0 also when there was none). */
int cover_choice_remove(const char *directory, uint32_t appid);
/* Removes the file and the table (tests, explicit reset; logout keeps the choices). 0 or -1 errno. */
int cover_choice_clear(const char *directory);
/* Drops the RAM table (tests, shutdown). */
void cover_choice_reset(void);
#endif
