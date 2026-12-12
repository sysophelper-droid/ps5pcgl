/* SPDX-License-Identifier: GPL-3.0-or-later
 * Steam Cloud save sync for one game (task 53): Cloud.*#1 service methods over
 * the CM (EMsg 151), PICS "ufs" rules (SteamAppInstallInfo.cloud) mapped onto
 * the game folder and its Wine prefix, three-way merge against a per-account
 * baseline (SHA-1 + size; timestamps never decide), user decision on
 * conflicts, backups of both sides before any replacement (newest 5 kept),
 * atomic local writes, abort when the Cloud change number moved.
 * Runs synchronously on the worker that owns the CM session. HTTP transfers go
 * through an injected transport (integrator: steam_cdn/steam_transport).
 * Ticket URLs/headers and save contents are secrets: never logged. */
#ifndef PS5PCGL_STEAM_CLOUD_H
#define PS5PCGL_STEAM_CLOUD_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "steam_appinfo.h"
#include "steam_native.h"

#define STEAM_CLOUD_MAX_LOCAL_FILES 10000u
#define STEAM_CLOUD_MAX_LOCAL_BYTES (512ull*1024u*1024u)
#define STEAM_CLOUD_MAX_REMOTE_FILES 20000u
#define STEAM_CLOUD_MAX_FILE (64u*1024u*1024u)  /* raw bytes of one save file */
#define STEAM_CLOUD_NAME_MAX 1024u              /* remote name bytes incl. NUL */
#define STEAM_CLOUD_PATH_MAX 1024u
#define STEAM_CLOUD_BACKUPS 5u
#define STEAM_CLOUD_MAX_BLOCKS 4096u
#define STEAM_CLOUD_MACHINE "PS5 PC Game Launcher"

/* ---- transports ---- */
/* One unified service call ("Cloud.<Method>#1"). On 0 *reply stays valid until
 * the next call or forget; *eresult is the Steam EResult (1 = OK). */
typedef struct {
    int (*call)(void *ctx,const char *method,SteamSlice request,SteamSlice *reply,int *eresult);
    void (*forget)(void *ctx); /* wipe the last reply (it may hold signed URLs); may be NULL */
    void *ctx;
} SteamCloudRpc;
/* CM adapter: steam_cm_request(cm,151,...,20 s). */
void steam_cloud_rpc_cm(SteamCloudRpc *rpc,SteamCM *cm);
/* Same, for an authenticated SteamNative (state 3); *steamid = logged-on SteamID64.
 * 0 ok, STEAM_IO_PROTOCOL when not signed in. */
int steam_cloud_rpc_native(SteamCloudRpc *rpc,SteamNative *session,uint64_t *steamid);

enum {STEAM_CLOUD_HTTP_GET=1,STEAM_CLOUD_HTTP_POST=3,STEAM_CLOUD_HTTP_PUT=4};
typedef struct {const char *name,*value;} SteamCloudHeader;
typedef struct {
    int method,https;                 /* STEAM_CLOUD_HTTP_*; https 0 = plain HTTP as Steam asked */
    const char *host,*path;           /* host [A-Za-z0-9.-] (validated), path starts with '/' */
    const SteamCloudHeader *headers;unsigned header_count; /* send exactly these, never log values; never
                                      * Host/Content-Length/Connection/Transfer-Encoding/Expect (the
                                      * transport writes the framing; ticket copies are checked and dropped) */
    uint64_t body_size;               /* request body (Content-Length), 0 for GET */
    int (*body)(void *ctx,uint64_t offset,unsigned char *out,size_t size); void *body_ctx; /* exact read, 0 ok */
    uint64_t response_limit;          /* refuse a longer response body */
    int (*sink)(void *ctx,const unsigned char *data,size_t size); void *sink_ctx; /* response body, 0 ok; a
                                      * non-zero return (STEAM_IO_*) aborts and is returned by send. NULL (uploads):
                                      * read and discard up to response_limit bytes. */
} SteamCloudHttpRequest;
/* 0 with *status = HTTP status (body streamed to sink), or STEAM_IO_*. */
typedef struct {int (*send)(void *ctx,const SteamCloudHttpRequest *request,int *status);void *ctx;} SteamCloudHttp;

typedef struct {
    SteamCloudRpc rpc;
    SteamCloudHttp http;                /* needed by apply only */
    atomic_int *cancelled;              /* may be NULL */
    void (*progress)(void *ctx,uint64_t done,uint64_t total); void *progress_ctx; /* apply bytes, may be NULL */
} SteamCloudIo;

/* Where one game's saves live. state_root (e.g. <private_root>/cloud/<appid>) outlives
 * the install; it holds baseline.txt, client-id.txt, backup/<unix-ts>/... and work/. */
typedef struct {
    uint32_t appid;
    uint64_t steamid;                   /* signed-in owner (placeholders + account binding) */
    const char *game_root;              /* install folder; NULL/"" = not installed */
    const char *prefix_root;            /* Wine prefix folder holding drive_c (must exist) */
    const char *state_root;             /* created 0700 when missing */
} SteamCloudLocation;

/* ---- plan ---- */
enum {STEAM_CLOUD_NONE,          /* no "ufs" section: the game does not use Steam Cloud */
      STEAM_CLOUD_UNSUPPORTED,   /* a save location cannot be mapped on this console */
      STEAM_CLOUD_UP_TO_DATE,
      STEAM_CLOUD_READY,         /* transfers run without a choice */
      STEAM_CLOUD_CONFLICT,      /* the player picks local or Cloud (steam_cloud_resolve) */
      STEAM_CLOUD_NEEDS_ACCOUNT};/* uploads wait for the player to confirm this account */
enum {STEAM_CLOUD_UNCHANGED,STEAM_CLOUD_DOWNLOAD,STEAM_CLOUD_UPLOAD,STEAM_CLOUD_DELETE_LOCAL,
      STEAM_CLOUD_DELETE_REMOTE,STEAM_CLOUD_CONFLICTED,STEAM_CLOUD_UNAVAILABLE,STEAM_CLOUD_UNMAPPED};
enum {STEAM_CLOUD_AUTOMATIC,STEAM_CLOUD_KEEP_LOCAL,STEAM_CLOUD_KEEP_CLOUD};
/* Failure reasons (outcome/check), also the diagnostic `error` of cloud.failed. */
enum {
    STEAM_CLOUD_OK=0,STEAM_CLOUD_E_ARGUMENT=1,STEAM_CLOUD_E_TRANSPORT=2,STEAM_CLOUD_E_REFUSED=3,
    STEAM_CLOUD_E_PROTOCOL=4,STEAM_CLOUD_E_LOCATION=5,STEAM_CLOUD_E_TOO_LARGE=6,STEAM_CLOUD_E_LOCAL_IO=7,
    STEAM_CLOUD_E_CHANGED=8,STEAM_CLOUD_E_LOCAL_CHANGED=9,STEAM_CLOUD_E_DOWNLOAD=10,STEAM_CLOUD_E_DAMAGED=11,
    STEAM_CLOUD_E_UPLOAD=12,STEAM_CLOUD_E_COMMIT=13,STEAM_CLOUD_E_ENCRYPTED=14,STEAM_CLOUD_E_NEEDS_CHOICE=15,
    STEAM_CLOUD_E_NEEDS_ACCOUNT=16,STEAM_CLOUD_E_ACCOUNT=17,STEAM_CLOUD_E_BACKUP=18,STEAM_CLOUD_E_STATE=19,
    STEAM_CLOUD_E_CANCELLED=20,STEAM_CLOUD_E_BUSY=21,STEAM_CLOUD_E_MAPPING=22,STEAM_CLOUD_E_NOT_READY=23,
    STEAM_CLOUD_E_COUNT
};
typedef struct SteamCloudPlan SteamCloudPlan;
typedef struct {
    int status;                         /* STEAM_CLOUD_NONE.. */
    uint64_t change_number;             /* Cloud change number seen by the check */
    uint8_t first_overwrite;            /* uploads would replace Cloud saves this console never uploaded */
    uint8_t needs_account;              /* no baseline for this account yet */
    uint8_t resolution,confirmed;       /* from steam_cloud_resolve */
    uint32_t downloads,uploads,conflicts,unchanged,unavailable,unmapped;
    uint32_t local_files,remote_files;  /* for the conflict dialog: what each side holds */
    uint64_t local_bytes,remote_bytes,local_latest,remote_latest; /* bytes, newest unix time */
} SteamCloudSummary;
typedef struct {
    const char *name;                   /* remote name; valid while the plan lives; never log */
    int action;                         /* STEAM_CLOUD_UNCHANGED.. */
    uint8_t local_present,remote_present;
    uint64_t local_size,remote_size,local_time,remote_time;
} SteamCloudItem;
typedef struct {
    int failure;                        /* STEAM_CLOUD_E_* (0 ok) */
    int eresult;                        /* Steam EResult of a refused call (E_REFUSED), else 0 */
    uint32_t downloaded,uploaded,removed_local,removed_remote,backed_up;
    uint64_t change_number;             /* after apply */
} SteamCloudOutcome;

/* Lists the Cloud (GetAppFileChangelist), scans local saves, merges with the
 * baseline. 0 with *plan (any status) or STEAM_IO_* with *failure set. An
 * up-to-date check also refreshes the baseline. */
int steam_cloud_check(const SteamCloudLocation *location,const SteamAppInstallInfo *info,const SteamCloudIo *io,SteamCloudPlan **plan,int *failure);
void steam_cloud_plan_summary(const SteamCloudPlan *plan,SteamCloudSummary *out);
size_t steam_cloud_plan_count(const SteamCloudPlan *plan);
int steam_cloud_plan_item(const SteamCloudPlan *plan,size_t index,SteamCloudItem *out); /* 0 ok, -1 range */
/* The player's decision: conflicts -> keep local (upload / delete in Cloud) or keep
 * Cloud (download / delete here), and the account confirmation. 0 ok, -1 EINVAL. */
int steam_cloud_resolve(SteamCloudPlan *plan,int resolution,int confirm_account);
/* Carries out the plan: re-list (abort when the change number moved), downloads
 * (verified, local copy backed up first, atomic replace, mtime = Cloud time),
 * local deletes (backed up), uploads (re-hashed, Cloud copies backed up, one
 * batch, commit per file), remote deletes, then a new baseline. 0 or STEAM_IO_*,
 * outcome->failure says why. A failed apply never updates the baseline; a plan
 * that was applied successfully is spent (check again for the next sync). */
int steam_cloud_apply(SteamCloudPlan *plan,const SteamCloudLocation *location,const SteamCloudIo *io,SteamCloudOutcome *outcome);
void steam_cloud_plan_free(SteamCloudPlan *plan);
/* Optional, before launch: Cloud.SignalAppLaunchIntent#1. *pending = remote
 * operations reported (another device playing/uploading); *mask = bit (1<<op). */
int steam_cloud_launch_intent(const SteamCloudLocation *location,const SteamCloudIo *io,uint32_t *pending,uint32_t *mask);
/* Night 2026-11-15 L2 (Playden #714, docs/STEAM_INSTALL_L2.md section 4): before a launch, the folders of the game's
 * Windows save rules (ufs savefiles: root + path with {64BitSteamID}/{Steam3AccountID}, shell folders from the prefix's
 * user.reg) and gbe's remote folder are created in the prefix (and in the game folder for GameInstall, when it exists) -
 * as Steam does, so a game that expects them finds them even when Cloud is off or empty. Existing spellings are reused
 * (Windows ignores case), links and files on the way are never followed or replaced (that rule is skipped), new folders
 * get 0777 (the runtime title writes there). No network, no names logged. 0 (*created = folders made, may be NULL), -1 errno
 * (EINVAL; a rule that cannot be mapped is skipped, not an error). */
int steam_cloud_prepare_folders(const SteamCloudLocation *location,const SteamAppInstallInfo *info,unsigned *created);
/* Sentences for the player: catalogue keys (any thread) and their text in the active language (UI thread only). */
unsigned steam_cloud_status_key(int status);
unsigned steam_cloud_failure_key(int failure);
const char *steam_cloud_status_message(int status);
const char *steam_cloud_failure_message(int failure);
/* Pure helpers (host tests). Glob with '*' and '?', ASCII case-insensitive. */
int steam_cloud_glob(const char *pattern,const char *text);
/* Normalises a Cloud name ("%Root%path/file" or bare); 0 ok, -1 unsafe. */
int steam_cloud_normalize(const char *name,char *out,size_t capacity);
#endif
