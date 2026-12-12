/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PREFIX_RESET_H
#define PS5PCGL_PREFIX_RESET_H
#include <stdint.h>

/* "Reset Windows" of one game (night plan 2026-11-15 P3, docs/WINDOWS_RESET.md): a new Wine prefix that keeps the player's
 * data. Two steps, each safe to interrupt and to repeat:
 *   prefix_reset_begin (the player confirmed; the launch lock is held): <prefix> is renamed to <prefix>.reset-old.
 *     Nothing is copied or deleted; the game has no prefix now, so its next launch builds a new one from the runtime's
 *     template (runtime_prefix_prepare; the integration of M1 makes it a thin prefix, prefix_reset_pending tells it why).
 *   prefix_reset_finish (launch stage 7, right after runtime_prefix_prepare made the new prefix): from the old prefix
 *     - drive_c/users/<user>/{AppData,Documents,Saved Games} replace the new prefix's (the old one wins: saves, settings);
 *     - drive_c/Program Files, drive_c/Program Files (x86) and drive_c/ProgramData fill the new prefix (the new one wins
 *       for every path both have, e.g. Wine's own files; programs the game's installers put there come back);
 *     then the rest of the old prefix (registry *.reg, drive_c/windows, dosdevices, ...) is removed.
 * Never touched: the game folder (game data), our profiles and settings (<private>/...), the prospero-win .profile, Cloud
 * state - all live outside the prefix. Paths: the prefix must be an absolute path of at least two components; the old tree
 * is only ever "<prefix>.reset-old", a real directory (lstat, the opened descriptor compared), links inside are moved or
 * unlinked as links, never followed; every walk is bounded. Diagnostics (runtime.stage 881): codes and counts only. */

#define PREFIX_RESET_SUFFIX ".reset-old"
#define PREFIX_RESET_TRASH ".reset-trash"      /* inside the old tree: new-prefix paths the old ones replaced */
#define PREFIX_RESET_USERS_MAX 64u             /* user folders of drive_c/users carried over */
#ifndef PREFIX_RESET_REMOVE_MAX                /* (tests build with a small cap) */
#define PREFIX_RESET_REMOVE_MAX 2000000u       /* entries removed in one finish (more: E2BIG, the rest waits for the next launch) */
#endif
#define PREFIX_RESET_DEPTH_MAX 48u             /* directory levels inside a prefix */
#define PREFIX_RESET_FILL_DEPTH 16u            /* levels the fill merge descends into Program Files* / ProgramData */
#define PREFIX_RESET_PASSES 8u                 /* listings of one directory while it is being emptied */

typedef struct {
    uint32_t kept;        /* user data folders moved over (old wins) */
    uint32_t filled;      /* entries of Program Files* / ProgramData moved into the new prefix */
    uint32_t skipped;     /* old entries left out (the new prefix has them / not a real directory / limits) */
    uint64_t removed;     /* entries of the old tree removed */
    int error;            /* first errno, 0 none */
    uint8_t left_over;    /* everything kept moved, only removing the old tree failed (safe to play; the next launch
                             removes the rest) */
} PrefixResetReport;

/* <prefix> -> <prefix>.reset-old. An unfinished earlier reset (both exist) is finished first. 0 renamed, 1 nothing to
 * reset (no prefix; a reset already waits for the next launch), -1 errno (EINVAL bad path, ENOTDIR not a directory, ...). */
int prefix_reset_begin(const char *prefix_dir);
/* 1 the old prefix of a reset waits (the next launch makes a new prefix and finishes), 0 none, -1 errno. */
int prefix_reset_pending(const char *prefix_dir);
/* After the new prefix exists (drive_c/ in it): carry the kept folders over and remove the old tree. 0 done or nothing
 * pending (r->kept etc. say what happened), 1 the new prefix is missing (nothing done, still pending), -1 errno of the
 * first failure (what moved stays moved; the next launch repeats the rest). r may be NULL. */
int prefix_reset_finish(const char *prefix_dir,PrefixResetReport *r);
/* Removes a waiting <prefix>.reset-old (the game's data is purged). 0 removed or absent, -1 errno. */
int prefix_reset_discard(const char *prefix_dir);
#endif
