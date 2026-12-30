/* SPDX-License-Identifier: GPL-3.0-or-later
 * Download manager (tasks 44 queue/resume, 45 updates/verify, 46 backend):
 * a persistent queue of install/update/verify/uninstall/move operations run
 * one at a time by a dedicated download thread (2 MiB stack) with a chunk
 * pipeline of up to DOWNLOAD_CONNECTIONS fetchers (one CDN connection each)
 * and DOWNLOAD_PROCESSORS processors (decrypt, decompress, SHA-1). All CM requests (appinfo, depot keys,
 * manifest request codes, CDN servers, Cloud) are executed by the network
 * worker that owns SteamNative (network_native_call); the download thread
 * never touches the CM. Disk work uses install_store/storage_targets.
 * The UI calls only the non-blocking functions below (they copy under a
 * mutex and never do IO); persistence happens on the download thread.
 * Secrets (depot keys, request codes, tickets, Cloud URLs) are never logged.
 * Return codes: 0 ok, 1 busy/try later where documented, -1 with errno.
 * Details and call order: docs/DOWNLOADS.md. */
#ifndef PS5PCGL_DOWNLOAD_MANAGER_H
#define PS5PCGL_DOWNLOAD_MANAGER_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "app_paths.h"
#include "epic_games.h"
#include "gog_auth.h"
#include "game_updates.h"
#include "install_store.h"
#include "memory_budget.h"
#include "network_client.h"
#include "steam_cloud.h"
#include "storage_targets.h"
#include "offline_install.h"

#define DOWNLOAD_QUEUE_MAX 32u
#define DOWNLOAD_CONNECTIONS 16u              /* CDN connections (fetcher threads), upper bound */
#define DOWNLOAD_PROCESSORS 8u                /* chunk processing threads, upper bound */
#define DOWNLOAD_NAME_MAX 96u                 /* UTF-8 bytes incl. NUL (cut on a character boundary) */
#define DOWNLOAD_INSTALLED_MAX 512u           /* install table (scan of every target) */
/* Chunk buffers of the pipeline, upper bound (also <= memory headroom): 16 MiB with the 64 MiB minimum
 * budget, growing with it up to 64 MiB (memory_share). */
#define DOWNLOAD_BUFFER_BUDGET memory_share(16u*1024u*1024u,1u,7u,64u*1024u*1024u)
/* GOG installs: chunks of ~10 MiB need ~20 MiB per worker (compressed + window); the shared budget gave 2 workers and
 * ~10 MB/s (PS5 trial G5, 2026-10-29). Half the managed budget instead (96 MiB at 192 MiB: ~4 workers), at most
 * 192 MiB; epic_install keeps it below the free managed memory. */
#define DOWNLOAD_GOG_BUFFER_BUDGET (memory_limit()/2u<192u*1024u*1024u?memory_limit()/2u:192u*1024u*1024u)
#define DOWNLOAD_COVER_SLOTS 16u              /* cover RAM slots kept while chunks are fetched */
#define DOWNLOAD_STATE_FILE "downloads.bin"   /* in the private root */
#define DOWNLOAD_STATE_VERSION 2u

/* Local-game jobs (docs/LOCAL_GAMES.md section 11): only on the player's explicit action, never persisted in downloads.bin
 * (an interrupted copy leaves a staging folder that is removed later, the source is untouched until its copy is verified). */
typedef enum {DL_OP_NONE=0,DL_OP_INSTALL=1,DL_OP_UPDATE=2,DL_OP_VERIFY=3,DL_OP_UNINSTALL=4,DL_OP_MOVE=5,
              DL_OP_LOCAL_COPY=6,DL_OP_LOCAL_MOVE=7,DL_OP_LOCAL_DELETE=8,DL_OP_OFFLINE_INSTALL=9,DL_OP_COUNT} DownloadOp;
typedef enum {
    DL_STATE_QUEUED=0,    /* waiting for its turn */
    DL_STATE_RUNNING=1,   /* the download thread works on it */
    DL_STATE_PAUSED=2,    /* by the player; resume puts it back in the queue */
    DL_STATE_WAITING=3,   /* automatic retry (network, account, drive, memory); see retry_seconds */
    DL_STATE_DONE=4,
    DL_STATE_FAILED=5,
    DL_STATE_CANCELLED=6,
    DL_STATE_COUNT
} DownloadState;
typedef enum {
    DL_PHASE_NONE=0,DL_PHASE_APPINFO=1,DL_PHASE_DEPOTS=2,DL_PHASE_MANIFEST=3,DL_PHASE_PLAN=4,DL_PHASE_REUSE=5,
    DL_PHASE_DOWNLOAD=6,DL_PHASE_COMMIT=7,DL_PHASE_VERIFY=8,DL_PHASE_REMOVE=9,DL_PHASE_MOVE=10,
    DL_PHASE_VALIDATE=11,   /* verification of the staged data before the commit ("Weryfikacja") */
    DL_PHASE_COUNT
} DownloadPhase;
typedef enum {
    DL_ERR_NONE=0,
    DL_ERR_OFFLINE=1,      /* not signed in / CM reconnecting */
    DL_ERR_NETWORK=2,      /* CM or CDN transport failure (retried with backoff) */
    DL_ERR_CDN=3,          /* every CDN server refused or served bad data */
    DL_ERR_NOT_OWNED=4,    /* Steam refused appinfo/depot key: no licence */
    DL_ERR_NO_DEPOTS=5,    /* no Windows depot for this account/language */
    DL_ERR_MANIFEST=6,     /* manifest missing, damaged or not matching */
    DL_ERR_SPACE=7,        /* not enough free space on the target */
    DL_ERR_STORAGE=8,      /* target missing, unplugged, read-only or unsupported */
    DL_ERR_IO=9,           /* local file system error */
    DL_ERR_PLAN=10,        /* file names not representable on the target (exFAT rules, collisions) */
    DL_ERR_MEMORY=11,      /* memory budget exhausted (retried later) */
    DL_ERR_DAMAGED=12,     /* verification found damage that could not be repaired now */
    DL_ERR_NOT_INSTALLED=13,
    DL_ERR_BUSY=14,        /* game is being moved/removed elsewhere */
    DL_ERR_INTERNAL=15,
    DL_ERR_EXISTS=16,      /* local game: a folder of that name already exists on the destination (never overwritten) */
    DL_ERR_INNO_FORMAT, DL_ERR_INNO_VERSION, DL_ERR_INNO_CHECKSUM, DL_ERR_INNO_ENCRYPTED, DL_ERR_INNO_BZIP2, DL_ERR_INNO_LIMIT,
    DL_ERR_ACCESS_LOST,DL_ERR_ACCESS_UNKNOWN,
    DL_ERR_ZIP_INVALID,DL_ERR_ZIP_SPLIT,DL_ERR_ZIP_METHOD,DL_ERR_ZIP_PATH,DL_ERR_ZIP_LIMIT,DL_ERR_ZIP_CRC,DL_ERR_ZIP_NOT_GAME,
    DL_ERR_BRANCH,
    DL_ERR_COUNT
} DownloadError;
/* Short advice shown under an error (download_hint_key / download_hint_text). */
typedef enum {
    DL_HINT_NONE=0,DL_HINT_SIGN_IN=1,DL_HINT_CHECK_NETWORK=2,DL_HINT_RETRY_LATER=3,DL_HINT_FREE_SPACE=4,
    DL_HINT_CONNECT_DRIVE=5,DL_HINT_CHOOSE_TARGET=6,DL_HINT_CHECK_LICENSE=7,DL_HINT_VERIFY_FILES=8,
    DL_HINT_CLOSE_APPS=9,DL_HINT_REPORT=10,DL_HINT_COUNT
} DownloadHint;

typedef struct {
    uint32_t appid;
    uint8_t op,state,phase,error,hint;    /* DownloadOp, DownloadState, DownloadPhase, DownloadError, DownloadHint */
    uint8_t eta_known;                    /* 0 = ETA unknown (never shown as 0 s) */
    uint32_t target_id;                   /* STORAGE_ID_* of the install (source for moves) */
    uint32_t dest_id;                     /* move destination, else 0 */
    uint64_t bytes_done,bytes_total;      /* network bytes (compressed) or bytes checked/copied; total 0 = unknown */
    uint64_t phase_done,phase_total;      /* local phases (REUSE, VALIDATE, COMMIT, VERIFY, MOVE): bytes of the phase;
                                           * phase_total 0 = not a local phase / nothing to do. speed and
                                           * eta_seconds then describe this phase */
    uint8_t stopping;                     /* RUNNING: 1 pause requested, 2 cancel requested (job still stopping) */
    uint8_t skipped_depots;               /* selected depots left out: not licensed by the account's packages or their
                                           * key refused by Steam (DLC/language/optional/other-app depots only; kept in
                                           * ".ps5steam/skipped.bin" for that build). Shown as a note, not an error */
    uint64_t write_done,write_total;      /* bytes written to the game folder */
    uint32_t files_done,files_total;      /* finished files (updated per depot) */
    uint32_t speed;                       /* bytes/s, exponential moving average */
    uint32_t eta_seconds;
    uint32_t retry_seconds;               /* WAITING: seconds until the next attempt */
    char name[DOWNLOAD_NAME_MAX];         /* display name (may be empty) */
} DownloadEntryStatus;
typedef struct {
    uint32_t revision;                    /* changes whenever anything below changes */
    uint32_t count;
    int active;                           /* index of the RUNNING entry or -1 */
    int ready;                            /* 1 after the queue and the install scan were loaded */
    int busy;                             /* live snapshot of pending/active background work, including off-screen jobs */
    int persist_error;                    /* errno of the last failed queue save (0 ok); ENOTSUP = newer file kept */
    int account_ready;                    /* signed in (downloads may run) */
    DownloadEntryStatus entries[DOWNLOAD_QUEUE_MAX];
} DownloadStatus;

/* Per-game install state (install table + queue). */
enum {DL_UPDATE_UNKNOWN=0,DL_UPDATE_NONE=1,DL_UPDATE_AVAILABLE=2};
typedef struct {
    uint32_t appid;
    uint32_t install_state;               /* InstallState (INSTALL_NONE when not found) */
    uint32_t target_id;                   /* where it is installed */
    uint64_t size_on_disk;
    uint32_t build_id;                    /* Steam build of the installed version, 0 unknown */
    uint8_t update;                       /* DL_UPDATE_* (from the last check) */
    int8_t queued;                        /* queue index of a pending operation or -1 */
    uint8_t size_known;                   /* install_size valid (download_query_size) */
    uint64_t install_size;                /* bytes on disk of the selected depots (appinfo) */
    uint64_t download_size;               /* compressed download, 0 unknown */
    uint32_t epic_eos;                    /* Epic games: EPIC_EOS_* flags of the installed files (epic_launch.h); GOG games: GOG_INFO_GALAXY; 0 none/unknown */
    uint8_t steam_path;                   /* L2, Steam games: INSTALL_STEAM_PATH_* of ".ps5steam/options.bin" (UNSET = off) */
    char branch[STEAM_BRANCH_BYTES];      /* Steam: empty for public */
    uint8_t branch_missing;               /* withdrawn/locked branch or installed choice needs confirmation */
} DownloadAppState;

typedef struct DownloadManager DownloadManager;
/* Epic Games (docs/EPIC_INSTALL.md): the Epic account behind installs, update checks and Epic Cloud. Epic games use the
 * same queue, install record, storage targets, verification, moves and removal; their content comes from the launcher
 * assets API and the Epic CDN (epic_install.c), their facts from EPIC_GAMES_FILE (epic_games.h). */
typedef struct {
    void *context;
    int (*ready)(void *context);                       /* 1 signed in to Epic (any thread, non-blocking) */
    int (*session)(void *context,EpicSession *out);    /* copy of the signed-in session (non-blocking): 0, or -1 */
    const char *facts_dir;                             /* directory of EPIC_GAMES_FILE; NULL = state_dir */
} DownloadEpicOps;
/* Local games (docs/LOCAL_GAMES.md section 11): the "Lokalne" worker behind the local jobs (local_library.c in the app). */
typedef struct {
    void *context;
    /* Folder of a present local game, its target and root kind (LOCAL_ROOT_*): 0, 1 unknown, 3 drive missing. */
    int (*source)(void *context,uint32_t id,char *dir,size_t capacity,uint32_t *target_id,int *root_kind);
    /* After a verified copy into dest_dir: moved 1 keeps the game's number (registry key moves), 0 = a new copy. 0 or -1. */
    int (*placed)(void *context,uint32_t id,int moved,const char *dest_dir);
    void (*rescan)(void *context);
    const char *local_dir;            /* APP_PATH_LOCAL (copies to the console go there), NULL/"" = none */
} DownloadLocalOps;
/* GOG (docs/GOG_INSTALL.md): the GOG account behind installs, update checks, repairs and GOG Cloud. GOG games use the same
 * queue, record, targets, verification, moves and removal; their content comes from content-system.gog.com and the GOG
 * CDN (gog_install.c, gog_cdn.c through the shared engine of epic_install.c). GAME_ID(PROVIDER_GOG, n) -> product id
 * through the registry gog-ids.bin in facts_dir (gog_library.h). Owned DLC are read at install/update time
 * (embed.gog.com/user/data/games). Launching never needs this (DRM-free). */
typedef struct {
    void *context;
    int (*ready)(void *context);                       /* 1 signed in to GOG (any thread, non-blocking) */
    int (*session)(void *context,GogToken *out);       /* fresh access token + refresh token + user id (non-blocking): 0, or -1 */
    const char *facts_dir;                             /* directory of gog-ids.bin; NULL = state_dir */
} DownloadGogOps;
typedef struct {
    NetworkClient *network;               /* required: the client that owns the CM session */
    NetworkClient *images;                /* optional: its cover RAM cache shrinks while fetching */
    const char *state_dir;                /* NULL = app_paths_private_root() (queue file) */
    const char *language;                 /* depot language (Steam name, steamworks_language_choice);
                                           * NULL/""/unknown = the console language (steamworks_system_language) */
    unsigned connections;                 /* 0 = DOWNLOAD_CONNECTIONS (max); fewer when the memory budget is short */
    unsigned processors;                  /* 0 = DOWNLOAD_PROCESSORS (max), at most connections */
    /* Optional hook on the download thread before verify/update/move/uninstall touch
     * a game folder (integrator: steamworks_restore). reason = DownloadOp. Non-zero
     * aborts the operation with DL_ERR_IO. */
    int (*prepare_game)(void *ctx,uint32_t appid,const char *game_dir,int reason);
    void *prepare_ctx;
    /* Optional hook on the download thread, once per installed game folder
     * (drive present), after the signed-in account logged out or another
     * account signed in (integrator: game_launch_forget, i.e. steamworks_forget
     * and the licence-bound SteamStub-free copy). ctx = prepare_ctx. */
    void (*forget_account)(void *ctx,uint32_t appid,const char *game_dir);
    /* Optional: Epic games (copied). NULL: every queue/Cloud call for an Epic game fails with ENOTSUP. */
    const DownloadEpicOps *epic;
    /* Optional: GOG games (copied). NULL: every queue/Cloud call for a GOG game fails with ENOTSUP. */
    const DownloadGogOps *gog;
    /* Optional, any worker thread (download thread, network worker; blocking file IO, never the UI thread): the
     * "Język gry" override of appid's game profile as a settings index (steamworks_language_choice), 0 = none
     * (the language of download_set_language). ctx = prepare_ctx. Integrator: game_launch_language_choice. */
    unsigned (*game_language)(void *ctx,uint32_t appid);
    /* Optional: local games (copied). NULL: every local job fails with ENOTSUP. */
    const DownloadLocalOps *local;
    /* Optional, download thread: "Usuń grę i dane" (docs/GAME_DATA_CLEANUP.md) - after an uninstall / local removal queued with
     * DL_ENQUEUE_PURGE finished successfully (not cancelled, the game in no install record any more), while its entry is still
     * RUNNING. Removes the game's data outside its folder (integrator: game_launch_purge). ctx = prepare_ctx. */
    int (*purge_game)(void *ctx,uint32_t appid);
} DownloadConfig;

/* ---- start-up (main thread, before any store or worker exists) ----
 * 1. download_prepare_root(grant, &report)  (app_paths_init: item 67 rename
 *    /data/ps5steam -> /data/ps5pcgamelauncher, private root selection and
 *    /download0 -> /data migration, then the root folder 0700; USB drives are
 *    renamed when storage_targets_refresh detects them)
 * 2. settings/network/image clients on app_paths_private_root()
 * 3. download_manager_create(&config)
 * Shut down in reverse: download_manager_destroy before network_destroy.
 * Returns APP_PATHS_* (report->result), or -1 with errno when the active
 * root cannot be created. */
int download_prepare_root(int data_granted,AppPathsReport *report);

/* Starts the download thread; it loads the queue, refreshes storage
 * targets, runs install_recover + install_scan, then works the queue. */
DownloadManager *download_manager_create(const DownloadConfig *config);
/* Pauses the running job (journal flushed, resumable), saves the queue,
 * withdraws pending network calls, joins all threads. */
void download_manager_destroy(DownloadManager *dm);

/* ---- queue (UI thread, non-blocking) ----
 * -1 errno: EINVAL bad argument, EAGAIN start-up scan not finished yet,
 * ENOSPC queue full (32 unfinished entries; the oldest finished entry is
 * dropped automatically to make room), EEXIST the game already has an
 * unfinished operation or is installed (install) / partly installed on
 * another target, ENOENT not installed (update/verify/uninstall/move),
 * ENODEV unknown target. name: display name (copied, may be NULL; filled
 * from appinfo when empty). Entries run in queue order. */
int download_enqueue_install(DownloadManager *dm,uint32_t appid,uint32_t target_id,const char *name);
/* List -> preview (row index) -> confirm (preview token). One chooser, no IO on the UI thread.
 * An installed choice is committed by the successful update. */
int download_query_branches(DownloadManager *dm,uint32_t appid);
void download_branch_status(DownloadManager *dm,SteamBranchView *out);
int download_preview_branch(DownloadManager *dm,uint32_t appid,unsigned index);
int download_set_branch(DownloadManager *dm,uint32_t appid,uint32_t token);
int download_enqueue_update(DownloadManager *dm,uint32_t appid);
int download_enqueue_verify(DownloadManager *dm,uint32_t appid);
int download_enqueue_uninstall(DownloadManager *dm,uint32_t appid);
/* DL_ENQUEUE_PURGE: "Usuń grę i dane" - DownloadConfig.purge_game runs after the removal succeeded. The flag lives only in
 * memory (downloads.bin keeps its format; a restart forgets it, the cleanup in Ustawienia finds what stays). Other flags: EINVAL. */
enum { DL_ENQUEUE_PURGE=1 };
int download_enqueue_uninstall_ex(DownloadManager *dm,uint32_t appid,unsigned flags);
int download_enqueue_move(DownloadManager *dm,uint32_t appid,uint32_t target_id);
/* download_enqueue_update/verify/uninstall_ex/move with the game's title for the queue row (name may be NULL or ""):
 * op DL_OP_UPDATE/VERIFY/UNINSTALL/MOVE, dest only for MOVE, flags (DL_ENQUEUE_PURGE) only for UNINSTALL. */
int download_enqueue_named(DownloadManager *dm,uint32_t appid,int op,uint32_t dest,unsigned flags,const char *name);
/* Local games (PROVIDER_LOCAL ids only; every other kind above refuses them with ENOTSUP): DL_OP_LOCAL_COPY / DL_OP_LOCAL_MOVE
 * to target_id (STORAGE_ID_INTERNAL = <private root>/local, a USB target = <mount>/Games), DL_OP_LOCAL_DELETE (target 0).
 * -1 errno: ENOTSUP no local ops / not a local game / bad op, ENODEV unknown target, EEXIST an unfinished job of the game,
 * EAGAIN start-up, ENOSPC queue full. */
int download_enqueue_local(DownloadManager *dm,uint32_t appid,int op,uint32_t target_id,const char *name);
/* The same with DL_ENQUEUE_PURGE (DL_OP_LOCAL_DELETE only, else EINVAL). */
int download_enqueue_local_ex(DownloadManager *dm,uint32_t appid,int op,uint32_t target_id,const char *name,unsigned flags);
/* Offline installer and local ZIP catalogue, RAM-only install jobs. IDs are queue handles, distinct from game IDs. */
int download_offline_refresh(DownloadManager *dm);
unsigned download_offline_rows(DownloadManager *dm,OfflineRow *rows,unsigned cap,int *scanning);
int download_enqueue_offline(DownloadManager *dm,uint32_t source,uint32_t target);
/* Pause/resume/cancel the unfinished entry of appid (ENOENT none). Resume
 * also re-queues the newest FAILED entry of appid ("Ponów"). Cancel of a
 * fresh install removes its staging and the partial game folder; a cancelled
 * update deletes its staging/journals and keeps the installed version (depots
 * already committed by it stay updated); a cancelled repair leaves the game
 * marked damaged (INSTALL_BROKEN). A running entry stops within ~1 s
 * (journal flushed); its state changes when the download thread finishes. */
int download_pause(DownloadManager *dm,uint32_t appid);
int download_resume(DownloadManager *dm,uint32_t appid);
int download_cancel(DownloadManager *dm,uint32_t appid);
/* Moves the entry one place up (ENOENT none, ERANGE already first). */
int download_move_up(DownloadManager *dm,uint32_t appid);
/* Drops DONE/FAILED/CANCELLED entries; returns how many. */
int download_clear_finished(DownloadManager *dm);
/* Re-checks one installed game (appid) or all connected providers (0). */
int download_check_updates(DownloadManager *dm,uint32_t appid);
void download_updates_status(DownloadManager *dm,GameUpdates *out);
int download_updates_cancel(DownloadManager *dm);
int download_updates_select(DownloadManager *dm,uint32_t appid);
int download_updates_enqueue(DownloadManager *dm,int all);
void download_cdn_status(DownloadManager *dm,unsigned provider,CdnView *out);
int download_cdn_select(DownloadManager *dm,unsigned provider,unsigned row);
int download_cdn_test(DownloadManager *dm,unsigned provider);

/* Asynchronous install size query (appinfo on the worker; selected depots of
 * this account); result in download_app_state (size_known). 0 started, 1
 * busy (one query at a time), -1 ENOTCONN signed out / ENOMEM. */
int download_query_size(DownloadManager *dm,uint32_t appid);
/* Hot-plug: re-probe storage targets on the download thread. */
void download_storage_refresh(DownloadManager *dm);

/* ---- status (UI thread, copy under lock, no IO) ---- */
/* Exclude install jobs during a Steam client or Workshop transaction. */
int download_online_reserve(DownloadManager *,int acquire);
void download_status(DownloadManager *dm,DownloadStatus *out);
/* 0 (always fills out; INSTALL_NONE when not installed), -1 EINVAL. */
int download_app_state(DownloadManager *dm,uint32_t appid,DownloadAppState *out);
/* Snapshot of the storage targets seen by the download thread (for the
 * "choose drive" dialog). */
void download_storage_targets(DownloadManager *dm,StorageTargetList *out);
/* Installed games (INSTALL_INSTALLED in the install table, unique, table
 * order) into appids[capacity] (copy under lock, no IO); returns the count. */
unsigned download_installed(DownloadManager *dm,uint32_t *appids,unsigned capacity);
/* Install table for the UI (copy under lock, no IO): every steam-<appid>
 * record of the last scan of READY/READ_ONLY targets (damaged records too,
 * record != 0), plus installs finished since. *revision: the caller's last
 * seen revision. 0 copied (*revision updated, *count entries), 2 unchanged
 * (nothing copied), 1 the start-up scan has not finished (EAGAIN), -1 EINVAL. */
int download_install_table(DownloadManager *dm,uint32_t *revision,InstallScanEntry *out,unsigned capacity,unsigned *count);
/* Game language for depot selection (UI thread, non-blocking): a Steam name
 * from steamworks_language_choice, NULL/"" = the console language. A change
 * drops cached install sizes and update states (selection differs; the next
 * check offers the other language's depots as an update). 0, -1 EINVAL. */
int download_set_language(DownloadManager *dm,const char *language);
/* Language in effect (static string, never NULL; any thread). */
const char *download_language(DownloadManager *dm);
/* Depot language of one game (docs/GAME_PROFILES.md "Język gry"): its profile override (DownloadConfig.game_language)
 * or the language above, checked against the game's language depots (steamworks_languages_of_depots): a language the
 * game lacks becomes English, else its first language. info NULL: no depot check. Static string, never NULL. Blocking
 * (the profile is read): worker threads only. */
const char *download_game_language(DownloadManager *dm,uint32_t appid,const SteamAppInstallInfo *info);
/* The player changed a game's "Język gry" (UI thread, non-blocking): drops that game's cached install size and update
 * state (the next check offers the other language's depots as an update). 0, -1 EINVAL. */
int download_game_language_changed(DownloadManager *dm,uint32_t appid);
/* Blocking (worker threads only, never the UI thread): the languages listed by the game's appinfo (common/languages,
 * common/supported_languages) as a steamworks_language_bit mask; *mask 0 = the appinfo has no list. 0 ok,
 * NETWORK_CALL_OFFLINE signed out, STEAM_IO_* CM error, -1 EINVAL / ENOTSUP (not a Steam game). */
int download_app_languages(DownloadManager *dm,uint32_t appid,uint32_t *mask,atomic_int *cancel);
/* Pure (tests): the mask above from an appinfo KeyValues text. 0 ok (0 = no list), -1 malformed text. A language block
 * of supported_languages counts unless its "supported" is false/0; a languages value counts unless it is 0/false;
 * names outside the gbe list are ignored. */
int download_parse_languages(const unsigned char *text,size_t size,uint32_t *mask);
/* Blocking (worker threads only): the game's DLC list from its appinfo
 * (extended/listofdlc) filtered to DLC the signed-in account owns (catalog
 * licences), DLC without depots included; for the Steamworks layer. 0 ok
 * (*count, at most capacity: the rest is dropped), NETWORK_CALL_OFFLINE,
 * STEAM_IO_* CM error, -1 EINVAL. */
int download_app_dlc(DownloadManager *dm,uint32_t appid,uint32_t *dlc,unsigned capacity,unsigned *count,atomic_int *cancel);
/* Pure (tests): extended/listofdlc of an appinfo KeyValues text, unique, in
 * list order. 0 ok, 1 cut (capacity or a truncated value) or bad entries
 * skipped, -1 malformed text. */
int download_parse_dlc_list(const unsigned char *text,size_t size,uint32_t *out,unsigned capacity,unsigned *count);
/* Blocking (worker threads only, never the UI thread): appinfo of appid
 * through the network worker, with per-depot DLC ownership (catalog first,
 * then the package depot lists) and public gids of shared depots, as used for
 * installs. Used by the launch pipeline (launch options, owned DLC for the
 * Steamworks layer). 0 ok, NETWORK_CALL_OFFLINE signed out, STEAM_IO_* CM
 * error (STEAM_IO_CANCELLED when *cancel withdrew the queued call), -1 EINVAL.
 * On failure *info and dlc_owned are zeroed. */
int download_steam_access(DownloadManager *dm,uint32_t appid,uint64_t player,uint32_t *owner,int *family,atomic_int *cancel);
int download_app_info(DownloadManager *dm,uint32_t appid,SteamAppInstallInfo *info,uint8_t dlc_owned[STEAM_APPINFO_DEPOTS],atomic_int *cancel);

/* ---- Night 2026-11-15 L2: DLC of an installed Steam game and its steamapps path (docs/STEAM_INSTALL_L2.md) ----
 * The player's choices live in the game folder (".ps5steam/options.bin", install_options_*): DLC turned off are left out of
 * the depot selection - an update removes only their files (paths another depot lists stay; a DLC that overlaid an earlier
 * depot's file queues "Sprawdź pliki" for it), turning one on again downloads only its depots. */
#define DOWNLOAD_DLC_MAX 64u
typedef struct {
    uint32_t appid;                       /* the DLC's AppID */
    uint8_t enabled;                      /* not turned off by the player */
    uint8_t installed;                    /* every selected depot of it is in the install record */
    uint16_t depots;                      /* its selected Windows depots (language, architecture rules of steam_depot_select) */
    uint64_t size,download;               /* bytes on disk / compressed download of those depots (appinfo; 0 unknown) */
} DownloadDlcEntry;
enum {DL_DLC_IDLE=0,DL_DLC_LOADING=1,DL_DLC_READY=2,DL_DLC_FAILED=3};
typedef struct {
    uint32_t appid;                       /* game of the last query (0 none) */
    int state;                            /* DL_DLC_* */
    int error;                            /* FAILED: NETWORK_CALL_OFFLINE / STEAM_IO_* of the appinfo call */
    uint8_t pending;                      /* an update of the game waits in the queue (the change is not applied yet) */
    uint8_t steam_path;                   /* INSTALL_STEAM_PATH_* of the game */
    unsigned count;                       /* owned DLC with depots (DLC without depots are not listed: nothing to install) */
    DownloadDlcEntry entries[DOWNLOAD_DLC_MAX];
    uint32_t revision;                    /* changes with every result or choice */
} DownloadDlcStatus;
/* UI thread, non-blocking: owned DLC (with depots) of an installed Steam game - appinfo on the network worker, the choices
 * and the install record read there too. 0 started, 1 busy (another query runs), -1 errno (EINVAL, ENOTSUP not a Steam
 * game, ENOENT not installed, ENOTCONN signed out, ENOMEM). */
int download_query_dlc(DownloadManager *dm,uint32_t appid);
/* UI thread, copy under lock, no IO. */
void download_dlc_status(DownloadManager *dm,DownloadDlcStatus *out);
/* UI thread, non-blocking: turns DLC dlc of the installed Steam game appid on (enabled 1) or off; the choice is written by
 * the download thread before the game's next job and an update is queued (it runs like "Aktualizuj": progress, pause,
 * cancel). 0 queued, -1 errno (EINVAL, ENOTSUP, EAGAIN start-up, ENOENT not installed, EBUSY another operation of the game
 * runs or waits, ENOSPC too many pending changes / queue full). Cancelling the update keeps the written choice: the next
 * update applies it. */
int download_set_dlc(DownloadManager *dm,uint32_t appid,uint32_t dlc,int enabled);
/* UI thread, non-blocking: "Ścieżka Steam" of the installed Steam game (on 1: the game starts from
 * C:\Program Files (x86)\Steam\steamapps\common\<installdir>, 0: from its own folder). Written by the download thread
 * (DownloadAppState.steam_path follows). 0, -1 errno (EINVAL, ENOTSUP, ENOENT, ENOSPC). */
int download_set_steam_path(DownloadManager *dm,uint32_t appid,int on);
/* Pure (tests): the DLC list of an appinfo - owned DLC (owned[] per depot) whose depots steam_depot_select picks for
 * language, with the install record (may be NULL) and the choices (may be NULL). 0, 1 cut to capacity, -1 EINVAL. */
int download_dlc_entries(const SteamAppInstallInfo *info,const uint8_t owned[STEAM_APPINFO_DEPOTS],const char *language,
                         const InstallRecord *record,const InstallOptions *options,DownloadDlcEntry *out,unsigned capacity,unsigned *count);

/* ---- Steam Cloud hooks (run on the network worker) ----
 * BEFORE_LAUNCH: check (+ launch intent) and apply automatically unless the
 * player must decide (conflict / account confirmation). AFTER_SESSION: check
 * and upload the same way. One sync at a time. */
enum {DL_CLOUD_BEFORE_LAUNCH=1,DL_CLOUD_AFTER_SESSION=2};
enum {DL_CLOUD_IDLE=0,DL_CLOUD_RUNNING=1,DL_CLOUD_DECISION=2,DL_CLOUD_DONE=3,DL_CLOUD_FAILED=4};
typedef struct {
    int state;                            /* DL_CLOUD_* */
    uint32_t appid;int phase;
    SteamCloudSummary summary;            /* valid after a check (DECISION, DONE) */
    SteamCloudOutcome outcome;            /* valid after an apply */
    int failure;                          /* STEAM_CLOUD_E_* (FAILED), 0 otherwise */
    uint32_t pending_remote;              /* launch intent: other devices' pending operations */
    uint64_t done,total;                  /* apply progress (bytes) */
    uint32_t revision;
} DownloadCloudStatus;
/* 0 started, 1 busy (another sync, a decision pending, or the game's queue
 * entry is running), -1 errno (EINVAL, ENOENT game not installed, ENOTCONN
 * signed out). The worker runs appinfo, launch intent (BEFORE_LAUNCH, games
 * with Cloud), check and, when no choice is needed, apply. */
int download_cloud_sync(DownloadManager *dm,uint32_t appid,int phase);
/* UI thread, non-blocking: 1 when the account of appid's provider (Steam, Epic, GOG) is signed in for downloads and Cloud. */
int download_provider_ready(DownloadManager *dm,uint32_t appid);
/* Epic playtime after a session (docs/PLAYTIME.md; epic_playtime_after_session in the app, none by default): runs on
 * the Epic Cloud thread after every DL_CLOUD_AFTER_SESSION sync of an Epic game, with the signed-in session and the
 * private root. 1 = the playtime table changed: the library's Epic part gets it (network_catalog_playtime_refresh). */
typedef int (*DownloadPlaytimeHook)(const char *dir,const char *token,const char *account_id,atomic_int *cancel);
void download_set_playtime_hook(DownloadPlaytimeHook);   /* process-wide, atomic */
/* GOG playtime after a session (docs/GOG_CLOUD.md "Czas gry"; gog_playtime_after_session in the app, none by default): on
 * the GOG Cloud thread after every DL_CLOUD_AFTER_SESSION sync of a GOG game, with the session copy and the private root. */
typedef int (*DownloadGogPlaytimeHook)(const char *dir,const GogToken *session,atomic_int *cancel);
void download_set_gog_playtime_hook(DownloadGogPlaytimeHook);
/* A pending decision is dropped (DL_CLOUD_FAILED, STEAM_CLOUD_E_LOCAL_CHANGED,
 * "check again") when a move or uninstall of that game starts: the plan was
 * made for the old folder. */
/* The player's decision for DL_CLOUD_DECISION: resolution STEAM_CLOUD_KEEP_LOCAL /
 * KEEP_CLOUD / AUTOMATIC, confirm_account 1 = this account may upload. 0 started,
 * -1 (EINVAL, ENOENT no decision pending). */
int download_cloud_resolve(DownloadManager *dm,int resolution,int confirm_account);
/* Skip the pending decision / clear a finished result (plan freed). */
void download_cloud_dismiss(DownloadManager *dm);
void download_cloud_status(DownloadManager *dm,DownloadCloudStatus *out);
/* Durable post-session uploads (docs/STEAM_CLOUD.md "Zapis oczekujący"): a game whose saves still have
 * to reach Steam Cloud after a session stays listed in <state dir>/DOWNLOAD_CLOUD_PENDING_FILE (AppID +
 * a hash of the account, never names) until a sync of that game is applied (or finds nothing to do) -
 * an AFTER_SESSION sync adds it when it starts, a failed one keeps it, so the upload is retried at the
 * next start of the app or by the sync before the game's next launch.
 * add: worker threads (blocking file write); steam_id "" = account not known yet (any account).
 * 0 or -1 errno. */
#define DOWNLOAD_CLOUD_PENDING_MAX 32u
#define DOWNLOAD_CLOUD_PENDING_FILE "cloud-pending.bin"
int download_cloud_pending_add(DownloadManager *dm,uint32_t appid,const char *steam_id);
/* UI thread, non-blocking: pending AppIDs of the signed-in account (and of an unknown one) into out;
 * returns the count (0 before the list was read at start-up). */
unsigned download_cloud_pending(DownloadManager *dm,uint32_t *out,unsigned capacity);
/* Production HTTP(S) transport for steam_cloud (SteamCloudHttp.send) over
 * steam_transport: HTTPS only (an http:// ticket is sent over HTTPS to the same
 * host), exact headers, streamed bodies, Content-Length/chunked/close framing.
 * ctx = atomic_int cancel flag (may be NULL). Never logs paths or headers. */
int download_cloud_http_send(void *ctx,const SteamCloudHttpRequest *request,int *status);

/* Text of a Cloud status for the UI (failure or result; Steam, Epic or GOG wording by the game's provider): the catalogue
 * key (any thread; I18N_KEY_COUNT = no text) and its text in the active language (UI thread only, docs/I18N.md). */
unsigned download_cloud_message_key(const DownloadCloudStatus *status);
const char *download_cloud_message(const DownloadCloudStatus *status);

/* ---- texts of the codes: catalogue keys (any thread; I18N_KEY_COUNT = no text) ---- */
unsigned download_state_key(int state);
unsigned download_phase_key(int phase);
unsigned download_op_key(int op);
unsigned download_error_key(int error);
unsigned download_hint_key(int hint);
unsigned download_error_key_for(int error,uint32_t appid);
unsigned download_hint_key_for(int hint,uint32_t appid);
/* ---- the same texts in the active language (UI thread only; never NULL, "" for none) ---- */
const char *download_state_text(int state);
const char *download_phase_text(int phase);
const char *download_op_text(int op);
const char *download_error_text(int error);
const char *download_hint_text(int hint);
/* The same for one game: Epic games get Epic wording (mod.download.error.epic.*), GOG games GOG wording. */
const char *download_error_text_for(int error,uint32_t appid);
const char *download_hint_text_for(int hint,uint32_t appid);

#ifdef DOWNLOAD_MANAGER_TEST
/* Test hooks: CDN/Cloud port by server (cell_id carries the port), short
 * timeouts and retry delays (ms scale), fault injection. */
void download_manager_test_config(unsigned retry_base_ms,unsigned cdn_timeout_ms,unsigned cloud_port);
/* The next job_alloc_failures Job allocations fail; a picked entry waits
 * pick_delay_ms before it starts; internal_reserve (bytes, 0 = default) is
 * the console reserve of the internal target. */
void download_manager_test_faults(unsigned job_alloc_failures,unsigned pick_delay_ms,uint64_t internal_reserve);
#endif
#endif
