/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GAME_DATA_H
#define PS5PCGL_GAME_DATA_H
/* Per-game data on the console outside the game folder (docs/GAME_DATA_CLEANUP.md): the Wine prefix
 * <prospero>/prefixes/<stem> (saves, game settings), the prospero-win profile <prospero>/profiles/<stem>.profile, our
 * profile <private>/profiles/<stem>.bin and the Cloud state <private>/cloud/<appid> (Steam) or <private>/cloud/<stem>
 * (Epic, GOG: baseline, save backups). game_data_purge removes them after "Usuń grę i dane"; game_data_scan finds them
 * for games that are no longer installed ("Wyczyść dane odinstalowanych gier…").
 * Safety: paths come only from app_paths_build of a valid game id (stem "<provider>-<digits>"); a directory is removed
 * only directly below its root (prefixes, cloud), as a real directory (lstat, then the opened descriptor is compared),
 * links are removed themselves and never followed, every walk is bounded. Never touched: the runtime, templates,
 * logs, input presets, profiles.lst, covers, sessions, game folders. Diagnostics (game.data): codes and counts only. */
#include <stdatomic.h>
#include <stdint.h>

#define GAME_DATA_MAX 256u              /* candidate games of one scan (more: GameDataScan.more) */
#define GAME_DATA_FOUND_MAX 1024u       /* distinct game ids collected from the four roots */
#define GAME_DATA_DIR_ENTRIES 8192u     /* names read from one root directory */
#ifndef GAME_DATA_WALK_MAX              /* (tests build with a small cap) */
#define GAME_DATA_WALK_MAX 500000u      /* entries measured in one scan; beyond: sizes are a lower bound (at_least) */
#endif
#define GAME_DATA_REMOVE_MAX 2000000u   /* entries removed for one game (more: E2BIG, the rest stays) */
#define GAME_DATA_DEPTH_MAX 32u         /* directory levels inside a prefix / Cloud state */
#define GAME_DATA_PASSES 8u             /* listings of one directory while it is being emptied */
/* Parts of a game's data (GameDataItem.parts, game_data_purge). */
enum { GAME_DATA_PREFIX=1u, GAME_DATA_PW_PROFILE=2u, GAME_DATA_PROFILE=4u, GAME_DATA_CLOUD=8u };
/* Diagnostics codes of the game.data event (result; error_number = count, MiB or errno). */
enum { GAME_DATA_D_PURGED=1 /* MiB freed */, GAME_DATA_D_PURGE_FAILED=2 /* errno */, GAME_DATA_D_PURGE_SKIPPED=3 /* 1 installed again */,
       GAME_DATA_D_REFUSED=4 /* errno: path outside a root / not a stem / not a directory */,
       GAME_DATA_D_SCAN=10 /* candidates */, GAME_DATA_D_SCAN_MIB=11, GAME_DATA_D_SCAN_LIMIT=12 /* 1 walk cap, 2 candidate cap, 3 both */,
       GAME_DATA_D_SCAN_FAILED=13 /* errno (EAGAIN install table not ready, E2BIG table full, ECANCELED) */,
       GAME_DATA_D_SKIPPED=14 /* names that are not stems */, GAME_DATA_D_LOCAL_UNKNOWN=15 /* local registry unreadable: errno */,
       GAME_DATA_D_CLEAN=20 /* games to remove */, GAME_DATA_D_CLEANED=21 /* MiB freed */, GAME_DATA_D_CLEAN_FAILED=22 /* games */,
       GAME_DATA_D_CLEAN_KEPT=23 /* confirmed games kept (installed or queued meanwhile) */ };

typedef struct { uint32_t appid,parts; uint64_t bytes; } GameDataItem;
typedef struct {
    uint32_t count;                 /* items[] (sorted by id) */
    uint64_t bytes;                 /* sum of the items (a lower bound when at_least) */
    uint8_t at_least;               /* the walk cap was reached: "co najmniej" */
    uint8_t more;                   /* more games than GAME_DATA_MAX / GAME_DATA_FOUND_MAX: the rest waits for the next run */
    uint8_t reserved[2];
    uint32_t kept,skipped;          /* ids found but kept; names that are not stems (never touched) */
    GameDataItem items[GAME_DATA_MAX];
} GameDataScan;
typedef struct { uint32_t parts,failed; uint64_t bytes; int error; } GameDataResult;   /* parts removed / failed, bytes freed */

/* Data of games not in keep[] (installed games, queued jobs, local registry numbers): the four roots are listed (bounded),
 * names parsed strictly (game_id_parse_stem over the whole name + the root's suffix, Steam Cloud: decimal AppID), sizes
 * measured within GAME_DATA_WALK_MAX. keep_local 1: every local-<n> is kept (registry unknown). measure 0: no sizes.
 * 0, or -1 errno (EINVAL, ENOMEM, ECANCELED). Blocking; worker threads only. */
int game_data_scan(const uint32_t *keep,unsigned keep_count,int keep_local,int measure,GameDataScan *out,atomic_int *cancel);
/* Removes every part of appid's data (missing parts are fine). 0 all gone, -1 errno of the first failure (r->failed parts
 * left). r may be NULL. Blocking; the caller holds the launch lock (game_launch_purge). Emits game.data codes. */
int game_data_purge(uint32_t appid,GameDataResult *r);
/* The only directory remover: path must be exactly <prefixes root>/<stem> or <cloud root>/<stem | Steam AppID>, the root a real
 * directory; a link named so is unlinked itself. 0 removed or absent, -1 errno (EPERM outside the roots / bad name, ENOTDIR,
 * ELOOP replaced while opened, E2BIG, ...). *bytes += regular file sizes removed. */
int game_data_remove_dir(const char *path,uint64_t *bytes);
#endif
