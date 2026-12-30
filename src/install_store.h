/* SPDX-License-Identifier: GPL-3.0-or-later
 * Install store: per-game directory "<games>/<stem>/" (game_id_stem: steam-<appid>, epic-<n>) with metadata in
 * ".ps5steam/" (record, chunk journal, stored manifests, staging files).
 * Plans fresh installs/updates/repairs from manifests, writes chunks into
 * staging files with an interruption-safe journal, verifies (SHA-1 per chunk)
 * before anything is marked installed, removes and moves games between
 * storage targets and scans/recovers existing installs. No network.
 * Works on exFAT (no modes/owners/links needed) and POSIX file systems.
 * Single writer per game directory: callers (download manager) serialize
 * operations on one game; different games may run on different threads.
 * install_recover/install_remove/install_move are writers too: run recovery
 * only while no session, removal or move is active (e.g. at start-up and
 * on hot-plug before resuming downloads).
 * Return codes: 0 ok, 1 "absent/incomplete/damage found" where documented,
 * -1 with errno otherwise. All buffers use memory_budget. */
#ifndef PS5PCGL_INSTALL_STORE_H
#define PS5PCGL_INSTALL_STORE_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "steam_appinfo.h"
#include "steam_manifest.h"
#include "storage_targets.h"
#define INSTALL_RECORD_VERSION 1u
#define INSTALL_MAX_DEPOTS 64u
#define INSTALL_SPACE_RESERVE (64ull*1024ull*1024ull) /* kept free on the target */
#define INSTALL_FLUSH_DEFAULT 1024u                   /* flush_every 0: journal write every N chunks, */
#define INSTALL_FLUSH_BYTES (32u*1024u*1024u)         /* ... every 32 MiB stored, */
#define INSTALL_FLUSH_MS 2000u                        /* ... or 2 s after the last flush (whichever first) */
#define INSTALL_CHECKPOINT_BYTES (256u*1024u*1024u)   /* verification progress saved every 256 MiB hashed */
#define INSTALL_CHECKPOINT_MAX_AGE (24u*3600u)        /* "Sprawdź pliki" checkpoint older than this: start over */
#define INSTALL_CHUNK_MAX (16u*1024u*1024u)           /* largest accepted chunk */
#define INSTALL_SCAN_MAX_ENTRIES 100000u              /* directory entries read per games dir */
#define INSTALL_TREE_MAX_DEPTH 64u                    /* removal/move recursion bound */
#define INSTALL_META ".ps5steam"
typedef enum {
    INSTALL_NONE=0,INSTALL_STAGING=1,INSTALL_DOWNLOADING=2,INSTALL_VERIFYING=3,INSTALL_INSTALLED=4,
    INSTALL_UPDATING=5,INSTALL_BROKEN=6,INSTALL_REMOVING=7,INSTALL_STATE_COUNT=8
} InstallState;
enum {INSTALL_FLAG_MOVING=1u,INSTALL_FLAG_MOVED=2u,
      INSTALL_FLAG_FRESH=4u /* first install, not completely installed yet (cleared once complete) */};
typedef struct {
    uint32_t depot_id,reserved;
    uint64_t manifest_gid;   /* installed manifest, 0 = nothing installed yet */
    uint64_t target_gid;     /* manifest being installed; 0 = depot is being removed */
    uint64_t size;           /* bytes of the installed manifest's files */
} InstallDepot;
typedef struct {
    uint32_t appid,state,target_id,flags; /* target_id: STORAGE_ID_* at last write */
    uint32_t moved_from;                  /* source target id of the last move, 0 none */
    uint32_t build_id,last_error,depot_count;
    uint64_t created_utc,updated_utc,size_on_disk;
    InstallDepot depots[INSTALL_MAX_DEPOTS];
} InstallRecord;

/* "<games_root>/<stem>" (steam-<appid>); 0 or -1 (EINVAL invalid game id, ENAMETOOLONG). */
int install_game_dir(const char *games_root,uint32_t appid,char *out,size_t capacity);
/* Record "<game>/.ps5steam/install.rec" (CRC-protected, atomic replace with
 * a backup). load: 0 ok, 1 absent, -1 (EBADMSG corrupt, ENOTSUP newer version). */
int install_record_load(const char *game_dir,InstallRecord *out);
int install_record_save(const char *game_dir,const InstallRecord *record);
/* 1 when every depot has manifest_gid==target_gid!=0 and no depot is pending removal. */
int install_record_complete(const InstallRecord *record);
/* Creates/loads the game directory for an install or update and sets the
 * target manifests (depots not listed stay with target_gid 0 = remove them
 * with a plan against an empty manifest). State: STAGING for a new game,
 * UPDATING for an installed/broken one. EBUSY while REMOVING. */
int install_begin(const char *games_root,uint32_t appid,uint32_t target_id,const InstallDepot *depots,uint32_t count,InstallRecord *out);
int install_set_state(const char *game_dir,uint32_t state,uint32_t error);
/* State text: catalogue key (any thread) and its text in the active language (UI thread only). */
unsigned install_state_key(uint32_t state);
const char *install_state_text(uint32_t state);

/* Stored manifest model "<game>/.ps5steam/manifest-<depot>.bin" (names
 * already decrypted; no keys stored). load: 0 ok, 1 absent, -1. Manifests
 * from install_manifest_load must be released with install_manifest_release
 * (frees files, chunks and strings blocks; compatible with any manifest
 * whose three arrays were allocated with memory_alloc). */
int install_manifest_save(const char *game_dir,const SteamManifest *manifest);
int install_manifest_load(const char *game_dir,uint32_t depot_id,SteamManifest *out);
void install_manifest_release(SteamManifest *manifest);

/* Verification ("Sprawdź pliki"): re-hashes every chunk of every file with
 * SHA-1, checks sizes and that bytes outside chunks are zero. Damaged or
 * missing files/chunks are marked in the bitmaps (managed memory).
 * 0 all good, 1 damage found, -1 error (ECANCELED when cancelled). */
typedef struct {
    uint32_t files_checked,files_missing,files_bad,chunks_bad;
    uint64_t bytes_checked,bytes_bad;
    uint32_t file_count,chunk_count;
    unsigned char *bad_files,*bad_chunks; /* bit i set = damaged */
} InstallVerifyReport;
int install_verify(const char *game_dir,const SteamManifest *manifest,atomic_int *cancelled,InstallVerifyReport *out);
/* install_verify for one depot of a multi-depot install: files that a later
 * depot (later[]) writes too are skipped (they hold the later depot's data). */
int install_verify_layered(const char *game_dir,const SteamManifest *manifest,const SteamManifest *const *later,unsigned later_count,
                           atomic_int *cancelled,InstallVerifyReport *out);
void install_verify_free(InstallVerifyReport *report);
/* Progress of long local phases (called on the caller's thread, at most once
 * per chunk or 1 MiB block): phase INSTALL_PROGRESS_*, bytes done/total of
 * that phase (total may grow while it runs; total 0 = nothing to do). */
enum {INSTALL_PROGRESS_REUSE=1,INSTALL_PROGRESS_VERIFY=2,INSTALL_PROGRESS_COMMIT=3,INSTALL_PROGRESS_CHECK=4,INSTALL_PROGRESS_MOVE=5};
typedef void (*InstallProgressFn)(void *ctx,int phase,uint64_t done,uint64_t total);
typedef struct {
    atomic_int *cancelled;     /* may be NULL; checked at least every 1 MiB read */
    InstallProgressFn progress; void *ctx;   /* may be NULL (INSTALL_PROGRESS_CHECK) */
    int checkpoint;            /* 1: resumable - progress (next file, counters, damage bitmaps) is kept in
                                * ".ps5steam/check-<depot>.bin" every INSTALL_CHECKPOINT_BYTES and on
                                * cancel/error; a matching checkpoint younger than INSTALL_CHECKPOINT_MAX_AGE
                                * is continued, a finished check removes it */
} InstallVerifyOptions;
/* install_verify_layered with options (a full SHA-1 check of every chunk, also when resumed:
 * files checked before the interruption are not read again). */
int install_verify_ex(const char *game_dir,const SteamManifest *manifest,const SteamManifest *const *later,unsigned later_count,
                      const InstallVerifyOptions *options,InstallVerifyReport *out);
/* Removes every verification checkpoint of the game (check-*.bin). 0 or -1. */
int install_verify_discard(const char *game_dir);

/* Install/update/repair plan for one depot. */
enum {INSTALL_FILE_KEEP=0,INSTALL_FILE_WRITE=1,INSTALL_FILE_DIRECTORY=2,INSTALL_FILE_LINK_COPY=3,INSTALL_FILE_LINK_SKIP=4,
      INSTALL_FILE_SHADOWED=5 /* a later depot of the same install writes this path (last depot wins) */};
enum {
    INSTALL_PLAN_OK=0,INSTALL_PLAN_NAME,INSTALL_PLAN_COLLISION,INSTALL_PLAN_PATH_TOO_LONG,INSTALL_PLAN_RESERVED,
    INSTALL_PLAN_MANIFEST,INSTALL_PLAN_MEMORY,INSTALL_PLAN_DEPOT,INSTALL_PLAN_ERROR_COUNT
};
#define INSTALL_CHUNK_DOWNLOAD UINT32_MAX
typedef struct {
    const SteamManifest *target,*previous; /* borrowed: must outlive the plan and its sessions */
    uint32_t depot_id; uint64_t target_gid;
    uint8_t *file_action;      /* target->file_count entries (INSTALL_FILE_*) */
    uint32_t *chunk_source;    /* target->chunk_count: previous chunk index to copy or INSTALL_CHUNK_DOWNLOAD */
    uint32_t *link_target;     /* target->file_count: file index copied for LINK_COPY (else UINT32_MAX) */
    uint32_t *previous_by_chunk; uint32_t previous_by_chunk_count; /* internal: previous files with chunks, by chunk_first */
    uint32_t *removed; uint32_t removed_count; /* previous file indices to delete */
    uint32_t files_keep,files_write,files_new,directories,links_copy,links_skipped,files_shadowed;
    uint32_t chunks_download,chunks_reuse;
    uint64_t download_bytes;   /* compressed bytes to fetch */
    uint64_t write_bytes;      /* bytes of files written (staged) */
    uint64_t reuse_bytes;      /* bytes copied from the previous install */
    uint64_t required_bytes;   /* extra disk space needed at peak (staging + metadata) */
    int error; uint32_t error_file; int name_error; /* INSTALL_PLAN_*, target file index, STORAGE_NAME_* */
} InstallPlan;
/* previous: installed manifest of the same depot (NULL = fresh install).
 * damage: verification report over previous (NULL = trust disk; with
 * previous==target this builds a repair plan). block_size: allocation unit
 * for space estimates (0 = 4096). 0 ok; -1 with plan->error set (EINVAL
 * names/collisions/manifest, ENAMETOOLONG, ENOMEM). */
int install_plan_build(const SteamManifest *target,const SteamManifest *previous,const InstallVerifyReport *damage,
                       const char *game_dir,uint32_t block_size,InstallPlan *out);
void install_plan_free(InstallPlan *plan);
/* Cross-depot checks for one install dir, plans in depot order: a path
 * (compared case-insensitively) that a later depot writes too is taken from
 * the later depot (DepotDownloader "last depot wins": the earlier entry
 * becomes INSTALL_FILE_SHADOWED); a file in one depot named like a
 * directory of another is an error (-1 EEXIST, plan error COLLISION);
 * removals of paths that another plan writes are dropped. */
int install_plans_check(InstallPlan *const *plans,unsigned count);
/* The same rule against a later depot that has no plan of its own (installed
 * and unchanged): its manifest's entries shadow plan's. 0 or -1 (EEXIST). */
int install_plan_shadow(InstallPlan *plan,const SteamManifest *later);
unsigned install_plan_error_key(int error);   /* catalogue key (any thread); the text: UI thread only */
const char *install_plan_error_text(int error);

/* Download/write session for one plan. */
typedef struct InstallSession InstallSession;
typedef struct {
    uint32_t chunks_total,chunks_done,chunks_download_left,chunks_reuse_left;
    uint64_t bytes_total,bytes_done,download_bytes_left;
    uint32_t chunks_verified;   /* done chunks finish will not read again */
    uint64_t verify_bytes_left; /* bytes finish still hashes (done chunks not verified yet) */
} InstallProgress;
/* Loads/creates the journal (journal-<depot>.bin), checks space (remaining
 * chunk bytes + allocation-unit rounding, sparse gaps and chunkless sizes of
 * unfinished WRITE files + link copies + INSTALL_SPACE_RESERVE, else ENOSPC)
 * and sets the record state to DOWNLOADING or UPDATING.
 * flush_every 0 = INSTALL_FLUSH_DEFAULT. */
int install_session_open(const char *game_dir,const InstallPlan *plan,uint32_t flush_every,InstallSession **out);
/* Bytes of the plan's WRITE chunks already staged by an interrupted session (its journal matches
 * the plan's target; 0 without one). Resuming needs space only for the rest. */
int install_plan_written(const char *game_dir,const InstallPlan *plan,uint64_t *bytes);
#define INSTALL_STAGING_FDS 32u  /* cached write descriptors per Steam depot session */
/* Next chunk (index into target->chunks) that must be downloaded, starting
 * at *cursor; 1 found (*chunk set, *cursor advanced), 0 none left. */
int install_session_next(InstallSession *session,uint32_t *cursor,uint32_t *chunk);
/* Stores one decompressed chunk (size must equal size_original, Adler-32 must
 * match; EBADMSG otherwise). The data is re-hashed (SHA-1) before commit.
 * Journal is flushed every flush_every chunks (0: INSTALL_FLUSH_DEFAULT chunks,
 * INSTALL_FLUSH_BYTES or INSTALL_FLUSH_MS, whichever comes first). */
int install_session_write_chunk(InstallSession *session,uint32_t chunk,const unsigned char *data,size_t size);
/* As install_session_write_chunk for data whose SHA-1 the caller has just
 * checked against the manifest (steam_chunk_process): the chunk is marked
 * verified once its write is fsynced and journalled (sidecar
 * "verified-<depot>.bin"), and install_session_finish does not read it again.
 * Rule and crash-consistency argument: docs/INSTALL_STORE.md. */
int install_session_write_verified(InstallSession *session,uint32_t chunk,const unsigned char *data,size_t size);
/* Progress hook for reuse/verify/commit (NULL disables). */
void install_session_set_progress(InstallSession *session,InstallProgressFn fn,void *ctx);
/* Copies reusable chunks from the previous install, verifying each source by
 * SHA-1; failed sources are converted to downloads. 0 or -1. */
int install_session_reuse(InstallSession *session,atomic_int *cancelled);
/* fsync staged data, write the journal atomically, re-check free space
 * (ENOSPC when the remaining data no longer fits with the reserve). */
int install_session_flush(InstallSession *session);
void install_session_progress(const InstallSession *session,InstallProgress *out);
/* Verifies the staged files (VERIFYING: SHA-1 of every chunk not marked
 * verified, sizes, zero bytes outside chunks), commits (rename into place,
 * directories, link copies, removals), stores the manifest, updates the
 * record (INSTALLED when all depots complete). 0 committed; 1 incomplete
 * (chunks missing or failed verification - they are downloadable again);
 * -1 error (record BROKEN when the directory may be inconsistent; calling
 * finish again resumes). Idempotent after interruption. cancelled stops
 * within one chunk (verification) or one file (commit): -1 ECANCELED, the
 * verification progress is kept (sidecar) and the next finish continues. */
int install_session_finish(InstallSession *session,atomic_int *cancelled);
/* Flushes (best effort) and frees. */
void install_session_close(InstallSession *session);

/* Interrupted commit: install_session_finish leaves ".ps5steam/commit-<depot>"
 * while it changes the game files (removals, renames) and removes it once
 * the record names the new manifest. While one exists the stored manifests
 * no longer describe the folder (verify before trusting them). pending: 1
 * a marker exists, 0 none, -1 error. clear: removes every marker (after a
 * verification found the game intact). */
int install_commit_pending(const char *game_dir);
int install_commit_clear(const char *game_dir);

/* Depots Steam refused to license for this game (depot key AccessDenied for a DLC, language,
 * optional or other-app depot): ".ps5steam/skipped.bin" with the app build they were refused for,
 * so update checks and later installs of that build do not ask again. Older builds ignore the file
 * (install.rec is unchanged). load: 0 (count 0 when absent or unreadable), -1 IO error; save with
 * count 0 removes the file. At most INSTALL_MAX_DEPOTS entries. */
int install_skipped_load(const char *game_dir,uint32_t *build,uint32_t *depots,unsigned capacity,unsigned *count);
int install_skipped_save(const char *game_dir,uint32_t build,const uint32_t *depots,unsigned count);

/* Beta installs keep their branch and the source of each shared manifest.
 * A missing file (1) is normal for public or older installs. */
typedef struct {uint32_t depot_id,owner;uint8_t public_manifest;} InstallDepotSource;
typedef struct {
    char name[STEAM_BRANCH_BYTES];
    InstallDepotSource shared[INSTALL_MAX_DEPOTS];
} InstallBranch;
int install_branch_load(const char *game_dir,InstallBranch *out);
int install_branch_save(const char *game_dir,const InstallBranch *branch);

/* Per-install Steam options (night 2026-11-15 L2, docs/STEAM_INSTALL_L2.md): ".ps5steam/options.bin" (CRC-protected, atomic
 * replace; moves copy it). steam_path: INSTALL_STEAM_PATH_* - the game starts from
 * C:\Program Files (x86)\Steam\steamapps\common\<installdir> (a link in the prefix) instead of Z:\<folder>; fresh Steam
 * installs write ON, installs older than the file have UNSET (= off). dlc_off: DLC (AppIDs) the player turned off - their
 * depots are left out of the selection (an update removes their files). load: 0 (zeroed options when absent or unreadable:
 * a damaged file only forgets the choices), -1 IO error. save with everything unset/empty removes the file. */
#define INSTALL_DLC_OFF_MAX 64u
enum {INSTALL_STEAM_PATH_UNSET=0,INSTALL_STEAM_PATH_ON=1,INSTALL_STEAM_PATH_OFF=2};
typedef struct {uint32_t steam_path,dlc_off_count;uint32_t dlc_off[INSTALL_DLC_OFF_MAX];} InstallOptions;
int install_options_load(const char *game_dir,InstallOptions *out);
int install_options_save(const char *game_dir,const InstallOptions *options);
/* Pure: 1 when dlc is in options->dlc_off. */
int install_options_dlc_off(const InstallOptions *options,uint32_t dlc);
/* Pure: turns dlc on (removed from the list) or off (added, unique). 0 changed or already so, -1 EINVAL / ENOSPC (list full). */
int install_options_set_dlc(InstallOptions *options,uint32_t dlc,int enabled);

/* One spelling per folder (Playden #544): rewrites, in place, every folder component of manifest's paths (and a whole path
 * that a reference manifest lists in another case) to the first spelling met - reference manifests first (in order: the
 * installed manifest of the same depot, other depots of the install), then folders already in game_dir (NULL: none), then
 * the manifest's own first spelling (files in case-insensitive order). Only same-length ASCII-case variants are rewritten
 * (sorting is unchanged). *changed (may be NULL): paths rewritten. 0 or -1 (EINVAL, ENOMEM). */
int install_manifest_spell(SteamManifest *manifest,const SteamManifest *const *refs,unsigned ref_count,const char *game_dir,uint32_t *changed);
/* Removal plan safety (DLC turned off, depot dropped): removals of paths that another depot of the install still lists
 * (compared case-insensitively) are dropped - the file belongs to that depot too. Returns how many removals were dropped
 * (>= 0), -1 EINVAL/ENOMEM. */
int install_plan_keep(InstallPlan *plan,const SteamManifest *other);

/* Space check on the file system holding path: required + reserve. 0 enough,
 * 1 not enough (errno ENOSPC, *available set), -1 error. */
int install_space_check(const char *path,uint64_t required,uint64_t *available);

/* Removal of "<games_root>/<stem>" only: never follows symbolic
 * links, never crosses into another file system, marks the record REMOVING
 * first so an interrupted removal is resumed by install_recover. 0 removed,
 * 1 absent, -1 error (ECANCELED, EXDEV, ...). */
int install_remove(const char *games_root,uint32_t appid,atomic_int *cancelled);
/* Copies an INSTALLED game to another target, verifies the copy (SHA-1 of
 * every file vs. the source, then the copy's inventory: files and bytes),
 * writes the move transaction (install_store_set_private_dir), switches the
 * records and removes the source. All metadata but the install record and
 * install-session state moves along (Epic/GOG launch records, manifests).
 * Space: tree size + keep_free (space the destination must keep for others,
 * e.g. the console's own reserve on /data) + reserve. 0 moved, -1 error
 * (source unchanged unless the switch already happened, in which case
 * install_recover completes it). */
int install_move(const StorageTarget *from,const StorageTarget *to,uint32_t appid,uint64_t keep_free,atomic_int *cancelled);
/* install_move with progress (INSTALL_PROGRESS_MOVE: bytes copied and read back of the total). */
int install_move_ex(const StorageTarget *from,const StorageTarget *to,uint32_t appid,uint64_t keep_free,atomic_int *cancelled,
                    InstallProgressFn progress,void *ctx);

/* Scan of "<stem>" game directories (any provider) on targets that are READY or READ_ONLY. */
typedef struct {
    uint32_t appid,target_id,state,flags,moved_from,depot_count,build_id;
    int record;              /* 0 valid, 1 missing, -1 unreadable/corrupt */
    uint64_t size_on_disk,updated_utc;
} InstallScanEntry;
/* 0 complete, 1 truncated to capacity (*count = stored entries), -1 error. */
int install_scan(const StorageTarget *targets,unsigned target_count,InstallScanEntry *out,unsigned capacity,unsigned *count);
/* Resumes REMOVING entries, discards interrupted move copies (STAGING+MOVING)
 * and completes switched moves: the source is removed only when the copy is
 * INSTALLED with MOVED, the private move transaction names the same source and
 * destination targets and the copy's inventory matches it (records on drives
 * are untrusted: they never authorize removing a game on another drive).
 * *actions = operations done. */
int install_recover(const StorageTarget *targets,unsigned target_count,atomic_int *cancelled,unsigned *actions);
/* Directory of the move transactions ("move-<id>.txn"): the launcher's private storage on /data (download manager: its
 * state_dir). NULL or "" = off: moves work, but recovery never completes a switched move. Not thread-safe; set at start. */
void install_store_set_private_dir(const char *dir);

#ifdef INSTALL_STORE_TEST
enum {INSTALL_FAULT_WRITE=1,INSTALL_FAULT_FSYNC,INSTALL_FAULT_RENAME,INSTALL_FAULT_MKDIR,INSTALL_FAULT_UNLINK,
      INSTALL_FAULT_OPEN,INSTALL_FAULT_READ,INSTALL_FAULT_COUNT};
/* Fails the countdown-th next call of op (1 = next) with error; 0 clears all. */
void install_store_test_fault(int op,unsigned countdown,int error);
void install_store_test_clock(uint64_t utc);
/* 1 = rename refuses to replace an existing destination (EEXIST), like
 * drivers that do not implement POSIX replace semantics. */
void install_store_test_no_replace(int on);
/* Every positioned read (verification, reuse) sleeps this long first (slow disk). */
void install_store_test_read_delay(unsigned us);
#endif
#endif
