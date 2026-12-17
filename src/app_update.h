/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_APP_UPDATE_H
#define PS5PCGL_APP_UPDATE_H
/* App self-update from GitHub releases (docs/NIGHT_PLAN_2026-12-13.md row 1b) with rollback.
 *
 * Check: GET api.github.com/repos/<owner>/<repo>/releases?per_page=10 (never "latest"; unauthenticated, 60 requests/h per
 * IP, so one request per start at most, cached; a forced check from Settings reuses a result younger than
 * APP_UPDATE_RECHECK_SECONDS, a rate-limit answer blocks requests for APP_UPDATE_RATE_BLOCK_SECONDS; a network failure is
 * not cached, so a check without network yet at start-up asks again). Drafts are skipped,
 * prereleases only on the test channel; the tag must be exactly vX.Y.Z (docs/VERSIONING.md limits) and above the
 * installed version; the asset must be PPSA99587-X.Y.Z.zip (a prerelease: PPSA99587-X.Y.Z-test.zip preferred, the plain
 * name still taken; a stable release never takes -test) with a "sha256:<hex>" digest (no digest: refused).
 *
 * Install: download into <work>/download (never into the app folder), unzip into <work>/staging/PPSA99587, validate
 * (regular files and folders only, sce_sys/param.json titleId PPSA99587, contentVersion == the tag and above the installed
 * version, eboot.bin present), then a journaled swap of the app folder (<homebrew>/PPSA99587, the real folder /app0 shows):
 *   state 1 BACKUP  - full copy of the app folder into <work>/prev.tmp, list of files the swap adds (prev.added.tmp),
 *                     list of files the swap removes (remove.lst). For matching size, hash and mode the staged file
 *                     itself becomes the backup and the installed file stays in place. Interrupted: discarded, app untouched.
 *   state 2 SWAP    - prev.tmp -> prev (the old backup is dropped only now), then every staged file is renamed over its
 *                     place in the app folder (same file system: one atomic rename each, so every path is always either
 *                     the old or the new file; the running eboot.bin keeps its old inode), then remove.lst is deleted.
 *                     Interrupted: completed at the next start (the staged files are already validated); if completing
 *                     fails, state 4 is written first and the app folder is restored from prev.
 *   state 4 RESTORE - the app folder is restored from prev (idempotent: repeated at the next start if interrupted), then
 *                     the journal is removed and fsynced before the staged files are cleaned: never rolled forward again.
 * Every folder a rename or copy touched is fsynced before the next journal write. An unreadable journal (only outside
 * damage: writes are atomic) is treated as state 2 when prev and staging exist without prev.tmp, otherwise discarded.
 *   state 3 CLEANUP - staging, zip and lists removed, journal removed last.
 * <work> = <private /data root>/update (/data/ps5pcgamelauncher/update): same file system as /data/homebrew, owned by
 * this title, and not a folder ShadowMount or a homebrew loader scans (they look for <dir>/sce_sys/param.json directly
 * under /data/homebrew or a USB root; the backup sits three levels deeper under a name that is not a title id).
 * Files of the old version that the new package no longer has stay in the app folder (harmless; the next rollback does not
 * need them). Rollback = the same swap with a staged copy of prev as the source and prev.added as the removal list, so a
 * rollback can itself be rolled back (prev then holds the version left).
 *
 * Files in <work>: journal; download/<asset> (+ .part while downloading); staging/PPSA99587/ and staging.lst (SHA-256,
 * size and name of every staged file, written after validation, before state 1); prev/ with prev.lst (SHA-256 list of the
 * backup, taken while copying) and prev.added (names the swap added: deleted by a rollback); prev.tmp/, prev.lst.tmp,
 * prev.added.tmp, remove.lst during a swap; check.next (next allowed API request after 403/429, at most 24 h ahead).
 * Robustness: staged and kept files are verified against staging.lst before activation (and again on recovery: a mismatch
 * restores, never rolls forward); a rollback copies prev only when every file matches prev.lst; restore() checks each
 * backup file against prev.lst before renaming it in. No path component under the work root or the app folder may be a
 * link (lstat on every level, files opened O_NOFOLLOW|O_NONBLOCK, temporaries O_EXCL); remove.lst / prev.added entries
 * are applied only when they belong to this transaction's file sets; staged files and folders are fsynced (errors
 * returned) before journal state 2. Space: zip + uncompressed total from the zip's central directory (or the 1 GiB cap)
 * + the backup. Release JSON: draft/prerelease must be booleans, asset state exactly "uploaded", a repeated key among
 * tag_name/draft/prerelease/assets/name/digest/size/state rejects the release; bidi controls are removed from the notes.
 * Known limits (by decision): no signed release manifest (the API digest over TLS is the only trust anchor); no security
 * floor for rollback (any backup version can be restored); files retired by a new package stay in the folder; no case
 * folding of names (PS5 /data is case-sensitive UFS); another homebrew with the same privileges can change any of these
 * files directly, which no check here can prevent.
 *
 * All functions are blocking (worker thread), never log names or paths; results are APP_UPDATE_* codes and
 * app_update_last_status() for diagnostics (stage + errno + release_fetch code + HTTP status). */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "release_fetch.h"

#define APP_UPDATE_API_PATH "/repos/" RELEASE_FETCH_OWNER "/" RELEASE_FETCH_REPO "/releases?per_page=10"
#define APP_UPDATE_LIST_MAX (2u*1024u*1024u)          /* API answer (10 releases with notes) */
#define APP_UPDATE_NOTES_MAX 2048u                    /* plain-text release notes incl. NUL */
#define APP_UPDATE_ZIP_MAX (512ull*1024u*1024u)       /* asset size accepted */
#define APP_UPDATE_UNPACKED_MAX (1024ull*1024u*1024u) /* unzipped total */
#define APP_UPDATE_FILES_MAX 1024u                    /* files in a package / in the app folder */
#define APP_UPDATE_DEPTH_MAX 8u
#define APP_UPDATE_REL_MAX 256u                       /* relative path inside the app folder incl. NUL */
#define APP_UPDATE_RECHECK_SECONDS 60
#define APP_UPDATE_RATE_BLOCK_SECONDS 900
#define APP_UPDATE_WORK_NAME "update"                 /* <private root>/update */
#define APP_UPDATE_RATE_FILE "check.next"             /* <work>/check.next: next allowed API request */
#define APP_UPDATE_RESTART_PATH "/app0/eboot.bin"
#define APP_UPDATE_RESTART_WORD "updated=1"           /* ignored by the argument parsers; marks the restart */

enum {APP_UPDATE_CHANNEL_STABLE=0,APP_UPDATE_CHANNEL_TEST=1};

/* Results: 0 success / update available, 1 up to date (check) or nothing to do, negative errors. Stable numbers. */
enum {
    APP_UPDATE_OK=0,
    APP_UPDATE_NONE=1,
    APP_UPDATE_E_ARG=-1,
    APP_UPDATE_E_NET=-2,        /* connect / TLS / read */
    APP_UPDATE_E_HTTP=-3,       /* unexpected status (last_status.http) */
    APP_UPDATE_E_RATE=-4,       /* 403/429 from the API: rate limit, requests blocked for a while */
    APP_UPDATE_E_JSON=-5,       /* not a release list */
    APP_UPDATE_E_SIZE=-6,       /* answer or asset over its limit */
    APP_UPDATE_E_DIGEST=-7,     /* newer release without a valid sha256 digest, or download mismatch */
    APP_UPDATE_E_ASSET=-8,      /* newer release without its PPSA99587-X.Y.Z[-test].zip or with a bad size */
    APP_UPDATE_E_DOWNLOAD=-9,   /* other release_fetch failure (last_status.fetch) */
    APP_UPDATE_E_ZIP=-10,       /* unzip failed (malformed, path escape, limits) */
    APP_UPDATE_E_PACKAGE=-11,   /* staged tree invalid: no PPSA99587/, eboot.bin, param.json, a link, too deep/many */
    APP_UPDATE_E_TITLE=-12,     /* param.json titleId is not PPSA99587 */
    APP_UPDATE_E_VERSION=-13,   /* contentVersion not above the installed one or not the tag's version */
    APP_UPDATE_E_SPACE=-14,     /* not enough free space on /data (APP_PATHS_CONSOLE_RESERVE kept) */
    APP_UPDATE_E_IO=-15,        /* file operation (last_status.error = errno) */
    APP_UPDATE_E_XDEV=-16,      /* work folder and app folder on different file systems: nothing changed */
    APP_UPDATE_E_ROOT=-17,      /* no /data private root (no grant): updates unavailable */
    APP_UPDATE_E_BUSY=-18,      /* another update operation runs */
    APP_UPDATE_E_CANCELLED=-19,
    APP_UPDATE_E_NO_PREV=-20,   /* no valid backup for a rollback */
    APP_UPDATE_E_JOURNAL=-21,   /* an unfinished swap: app_update_resume_on_start first / journal unreadable */
    APP_UPDATE_E_MEMORY=-22,
    APP_UPDATE_E_LIMIT=-23      /* app folder over APP_UPDATE_FILES_MAX / depth / name limits */
};
/* Stages (progress, last_status.stage). */
enum {
    APP_UPDATE_STAGE_IDLE=0,APP_UPDATE_STAGE_CHECK=1,APP_UPDATE_STAGE_DOWNLOAD=2,APP_UPDATE_STAGE_UNPACK=3,
    APP_UPDATE_STAGE_VERIFY=4,APP_UPDATE_STAGE_BACKUP=5,APP_UPDATE_STAGE_SWAP=6,APP_UPDATE_STAGE_CLEANUP=7,
    APP_UPDATE_STAGE_DONE=8,APP_UPDATE_STAGE_RESUME=9,APP_UPDATE_STAGE_ROLLBACK=10
};
/* app_update_resume_on_start results (>= 0). */
enum {
    APP_UPDATE_RESUME_NOTHING=0,     /* no journal (leftover staging cleaned) */
    APP_UPDATE_RESUME_COMPLETED=1,   /* an interrupted swap was finished: the folder holds the new version */
    APP_UPDATE_RESUME_ABORTED=2,     /* interrupted before any app file changed: backup discarded */
    APP_UPDATE_RESUME_ROLLED_BACK=3, /* finishing failed: the folder was restored from the backup */
    APP_UPDATE_RESUME_CLEANUP=4      /* the app folder is complete (or untouched); only leftovers could not be removed (retried) */
};
enum {APP_UPDATE_OP_INSTALL=1,APP_UPDATE_OP_ROLLBACK=2};

typedef struct {
    char version[16];          /* "1.3.1" */
    char tag[24];              /* "v1.3.1" */
    char asset[48];            /* "PPSA99587-1.4.0.zip", prerelease "PPSA99587-1.4.1-test.zip" */
    char path[192];            /* /<owner>/<repo>/releases/download/<tag>/<asset> on github.com (built, not taken from JSON) */
    uint64_t size;             /* asset bytes (API "size") */
    char sha256[65];           /* lower-case hex from "digest" */
    int prerelease;
    int notes_truncated;
    char current[16];          /* installed version compared against ("0.0.0" when unknown) */
    char notes[APP_UPDATE_NOTES_MAX]; /* plain UTF-8, '\n' line breaks, tags and control characters removed */
} AppUpdateInfo;

typedef struct {int stage,result,error,fetch,http;} AppUpdateStatus;
typedef void (*AppUpdateProgress)(void *ctx,int stage,uint64_t done,uint64_t total);

/* Versions: "X.Y.Z" (no leading zeros, MAJOR <= 99, MINOR/PATCH <= 999) -> packed MAJOR*1000000+MINOR*1000+PATCH;
 * contentVersion "MM.mmm.ppp" likewise. 0 or -1. */
int app_update_parse_version(const char *text,uint32_t *packed);
int app_update_parse_content_version(const char *text,uint32_t *packed);
void app_update_format_version(uint32_t packed,char out[16]);
/* Version the next start runs: max(build version, contentVersion of <app folder>/sce_sys/param.json); 0 when unknown. */
uint32_t app_update_installed_version(void);
/* contentVersion of <app folder>/sce_sys/param.json alone (the version on the disk, also when older than this build): 0 and
 * *version (0.0.0 is a valid version), -1 unknown. app_update_folder_version: the same, 0 when unknown. */
int app_update_folder_read(uint32_t *version);
uint32_t app_update_folder_version(void);
/* An exit detached a running check (system_update_stop): from now on it persists nothing (check.next). Any thread. */
void app_update_detached(void);

/* Pure: select from an API answer (no network). baseline = packed installed version. 0 found, 1 none, negative error. */
int app_update_select(const char *json,size_t length,int channel,uint32_t baseline,AppUpdateInfo *info);
/* Check (cached for this start, see above). force: the Settings button. 0 update in *info, 1 up to date, negative error. */
int app_update_check(int channel,int force,AppUpdateInfo *info);

/* Download, validate and swap (blocking). cancel is honoured until the swap starts. 0 installed: call app_update_restart. */
int app_update_install(const AppUpdateInfo *info,atomic_int *cancel,AppUpdateProgress progress,void *ctx);
/* Swap the backup back in (journaled like the install). 0 done: call app_update_restart. */
int app_update_rollback(atomic_int *cancel,AppUpdateProgress progress,void *ctx);
/* Version a rollback leads to, into out[16]. 0, 1 no backup, -1 unreadable backup. */
int app_update_prev_version(char out[16]);
/* At start, after app_paths_init (single-threaded, before workers): finish or undo an interrupted swap, clean leftovers.
 * APP_UPDATE_RESUME_* or a negative error (journal kept: retried next start). Without a /data root: NOTHING. */
int app_update_resume_on_start(void);
/* Consecutive starts whose resume failed with the same result (kept in <work>/resume.failed; 0 after a start without a
 * failure, -1 when the count could not be stored: the caller must not block on it). Valid after app_update_resume_on_start. */
int app_update_resume_failures(void);
/* Restart into the (new) app: sceSystemServiceLoadExec(APP_UPDATE_RESTART_PATH, {APP_UPDATE_RESTART_WORD}).
 * Returns only on failure (host build: -1, ENOSYS). */
int app_update_restart(void);
void app_update_last_status(AppUpdateStatus *out);

/* Tests: app folder and work folder instead of <homebrew>/PPSA99587 and <private root>/update (NULL: default);
 * also drops the check cache. */
void app_update_set_dirs_for_test(const char *app_dir,const char *work_dir);
#ifdef APP_UPDATE_TEST
/* _exit(77) at the n-th swap checkpoint (1-based; 0 off): a power cut at that point. */
void app_update_crash_at_for_test(unsigned n);
void app_update_set_clock_for_test(int64_t seconds);  /* 0: real clock */
#endif
#endif
