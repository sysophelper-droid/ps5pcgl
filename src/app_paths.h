/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_APP_PATHS_H
#define PS5PCGL_APP_PATHS_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Console layout (docs/research/DESIGN_E_G.md §2, docs/GAME_RUNTIME.md, docs/REBRAND.md).
 * The private root is /download0/ps5steam until this title holds a Lapy /data
 * grant; after the grant /download0 is read-only for us (EACCES on writes),
 * so the store is migrated once to /data/ps5pcgamelauncher and stays there.
 * Item 67 (rebranding): /data/ps5steam (the /data root of earlier builds, with
 * games/) and /data/ps5steam-runtime are renamed once to the new names
 * (app_paths_rebrand); USB folders <mount>/ps5steam when the drive is detected.
 * The title id, /download0/ps5steam and the per-game ".ps5steam/" folders stay. */
#define APP_PATHS_NAME "ps5pcgamelauncher"       /* technical id: /data/<name>, <mount>/<name>/games */
#define APP_PATHS_OLD_NAME "ps5steam"            /* before item 67: migrated at start / on detection */
#define APP_PATHS_TITLE_ID "PPSA99587"
#define APP_PATHS_RUNTIME_TITLE_ID "PPSA99995"
#define APP_PATHS_LEGACY_ROOT "/download0/ps5steam"
#define APP_PATHS_DATA_ROOT "/data/" APP_PATHS_NAME
#define APP_PATHS_OLD_DATA_ROOT "/data/" APP_PATHS_OLD_NAME
/* Rebranding markers: "rebrand.pending" is written into the old folder before the rename
 * (so it travels with it) and removed from the new one after the prospero-win rewrite;
 * "rebrand.done" stays in the new folder (fixed text, no names). */
#define APP_PATHS_REBRAND_PENDING "rebrand.pending"
#define APP_PATHS_REBRAND_DONE "rebrand.done"
#define APP_PATHS_REBRAND_FILE_LIMIT (8u*1024u*1024u) /* profile / registry file rewritten in memory */
/* Shared, read-only runtime bundle (template prefix, gbe_fork) uploaded from the Mac
 * (FTP/file manager, owned by another uid): kept outside the private root, which this
 * title must create and own itself. Always <data root>"-runtime". */
#define APP_PATHS_SHARED_SUFFIX "-runtime"
#define APP_PATHS_RUNTIME_ROOT APP_PATHS_DATA_ROOT APP_PATHS_SHARED_SUFFIX "/"
#define APP_PATHS_HOMEBREW "/data/homebrew"
#define APP_PATHS_PROSPERO "/data/prospero-win"
#define APP_PATHS_SANDBOX_APP0 "/mnt/sandbox/" APP_PATHS_TITLE_ID "_000/app0"
#define APP_PATHS_MAX 1024
/* Marker written last into a finished /data root (fixed 64-byte record). */
#define APP_PATHS_MARKER "app-root.bin"
#define APP_PATHS_CLEANUP_PENDING "legacy-cleanup.pending"
/* Free-space reserve the console keeps on /data although statfs reports it. Playden measured
 * ENOSPC ~5.3 GB before zero; on the owner's console (2026-10-25) DiRT Rally hit ENOSPC with ~50 GB
 * still reported free, matching the owner's experience with emulators (50-60 GB must stay free). */
#define APP_PATHS_CONSOLE_RESERVE (60ull*1024u*1024u*1024u)
#define APP_PATHS_MIGRATION_MARGIN (64ull*1024u*1024u)
#define APP_PATHS_MIGRATION_FILES 4096u
#define APP_PATHS_MIGRATION_BYTES (1024ull*1024u*1024u)

enum { APP_ROOT_LEGACY=0, APP_ROOT_DATA=1 };
/* Result of app_paths_init (also diag runtime.stage results 100..109). */
enum {
    APP_PATHS_LEGACY_ONLY=0,     /* no /data grant: /download0/ps5steam */
    APP_PATHS_DATA_READY=1,      /* /data/<root> already migrated earlier */
    APP_PATHS_MIGRATED=2,        /* migrated in this call */
    APP_PATHS_CREATED=3,         /* no legacy store: fresh /data root */
    APP_PATHS_DEGRADED=4,        /* grant but migration failed: legacy root kept (read-mostly) */
    APP_PATHS_DATA_MISSING=5     /* no grant now, but the store moved to /data earlier ("<legacy>.moved"):
                                    the legacy root serves this session only and is removed at the next
                                    granted start (it never holds the account's data) */
};
typedef enum {
    APP_PATH_PRIVATE_ROOT,       /* active private root */
    APP_PATH_GAME_PROFILES,      /* <private>/profiles            (game_profile, WP-E) */
    APP_PATH_GAME_PROFILE,       /* <private>/profiles/<stem>.bin (stem: game_id_stem, steam-<appid>) */
    APP_PATH_CLOUD,              /* <private>/cloud                (steam_cloud, WP-G) */
    APP_PATH_LAUNCH,             /* <private>/launch               (launch journal) */
    APP_PATH_RUNTIME,            /* <private>/runtime */
    APP_PATH_TEMPLATE,           /* <private>/runtime/template/<arg=version> */
    APP_PATH_GAMES,              /* <arg=mount>/ps5pcgamelauncher/games ("/data", "/mnt/usbN" or "/mnt/extN") */
    APP_PATH_GAME,               /* <arg=mount>/ps5pcgamelauncher/games/<stem> */
    APP_PATH_RUNTIME_APP,        /* selected package, default /data/homebrew/PPSA99995 */
    /* <pw> = /data/prospero-win or <data>/prospero, selected once before workers. */
    APP_PATH_PW_PROFILES,        /* <pw>/profiles */
    APP_PATH_PW_PROFILE,         /* <pw>/profiles/<stem>.profile */
    APP_PATH_PW_LIST,            /* <pw>/profiles/profiles.lst */
    APP_PATH_PW_INPUT,           /* <pw>/input */
    APP_PATH_PW_PREFIXES,        /* <pw>/prefixes */
    APP_PATH_PW_PREFIX,          /* <pw>/prefixes/<stem> */
    APP_PATH_PW_LOGS,            /* <pw>/logs */
    APP_PATH_HOMEBREW,           /* /data/homebrew */
    APP_PATH_GBE,                /* <shared>/runtime/gbe/<arg=tag> (gbe_fork from the runtime package) */
    APP_PATH_LOCAL,              /* <private>/local (local games copied over FTP, docs/LOCAL_GAMES.md) */
    /* runtime .19 (docs/RUNTIME_INTEGRATION_19.md): base layers and session state */
    APP_PATH_PW_BASE,            /* <pw>/base (M1: <version>/windows base layers + .ps5pcgl-base) */
    APP_PATH_PW_REDIST,          /* <pw>/redist/windows (M1: VC++/MFC/PhysX pool, system32 + syswow64) */
    APP_PATH_PW_STATE,           /* <pw>/state (M2: <stem>.state session state files of the guard) */
    APP_PATH_RUNTIME_PRIVATE,    /* <data>-runtime/pw-<arg=version>, component <= 64 */
    APP_PATH_COUNT
} AppPath;

/* Item 67 outcome (AppPathsReport.rebrand; diag rebrand.stage, docs/REBRAND.md). */
enum {
    APP_REBRAND_NONE=0,          /* no old folder: nothing to migrate (fresh console or done earlier) */
    APP_REBRAND_MIGRATED=1,      /* old folder renamed in this call, prospero-win references rewritten */
    APP_REBRAND_RESUMED=2,       /* the new folder still had rebrand.pending: steps after the rename finished now */
    APP_REBRAND_CONFLICT=3,      /* both folders exist: nothing touched, the new one is used */
    APP_REBRAND_FALLBACK=4,      /* the rename failed (EXDEV, EBUSY, ...): the old folder serves this session */
    APP_REBRAND_FAILED=5         /* a later step failed: the rename stands, rebrand.pending repeats it next time */
};
enum { APP_REBRAND_RUNTIME_NONE=0, APP_REBRAND_RUNTIME_MOVED=1, APP_REBRAND_RUNTIME_CONFLICT=2, APP_REBRAND_RUNTIME_FAILED=3 };
typedef struct {
    int state;                   /* APP_REBRAND_* */
    int runtime;                 /* APP_REBRAND_RUNTIME_*: <old>-runtime -> <new>-runtime */
    int error;                   /* errno of the failed step, else 0 */
    uint32_t profiles,registries;/* prospero-win files rewritten (counts only) */
    uint32_t skipped;            /* files over APP_PATHS_REBRAND_FILE_LIMIT or unreadable (left as they were) */
} AppRebrandReport;

typedef struct {
    int result;                  /* APP_PATHS_* */
    int error;                   /* errno of a failed migration, else 0 */
    uint32_t files,directories,skipped,reused; /* migration counters (no names) */
    uint64_t bytes;
    int cleanup_pending;         /* legacy files could not be removed (EACCES after grant) */
    int legacy_unreadable;       /* legacy store existed but was unreadable: fresh root, re-login needed */
    AppRebrandReport rebrand;    /* item 67, filled by app_paths_init with a grant */
} AppPathsReport;

/* Active private root (never NULL). Thread-safe after app_paths_init. */
const char *app_paths_private_root(void);
int app_paths_root_kind(void);
/* Decide the private root. data_granted: a verified Lapy /data grant.
 * With a grant the legacy store is migrated (copy, verify, switch, cleanup;
 * resumable). An existing <data> folder without a valid marker (e.g. the
 * runtime template unpacked into /data/ps5steam before the first granted
 * start) is adopted: the store is copied into it and the marker written last.
 * Call once at start, single-threaded, before stores are opened. */
int app_paths_init(int data_granted,AppPathsReport *report);
/* After app_paths_init, before workers. NULL selects the legacy title. A verified
 * version migrates managed data once. On error PW access is blocked until retry. */
int app_paths_select_runtime(const char *version);
const char *app_paths_private_runtime(void);   /* canonical LoadExec word value, NULL for legacy */
int app_paths_runtime_valid(const char *dir);
int app_paths_prefix_safe(uint32_t appid);     /* 0 if safe to prepare, -1 if saves may be elsewhere */
/* Migration as a separate step (also used by tests). 0 done, -1 errno. */
int app_paths_migrate(const char *legacy,const char *data,AppPathsReport *report);
/* Item 67: rename old_root -> new_root (same file system, one rename(2)) and
 * <old_root>-runtime -> <new_root>-runtime, then rewrite references to the old
 * folders (Windows "Z:\<mount>\ps5steam\...", escaped .reg "\\" and "/" forms) in
 * the managed prospero-win profiles (<provider>-<n>.profile) and in user.reg,
 * system.reg and userdef.reg of the managed prefixes. Resumable: rebrand.pending
 * is written into old_root first and removed from new_root last. Only with no
 * game running and before any worker thread (start-up, or a USB drive just
 * detected). 0 done or nothing to do, 1 conflict (both folders exist, nothing
 * touched), -1 errno (state in report->state). report may be NULL. */
int app_paths_rebrand(const char *old_root,const char *new_root,AppRebrandReport *report);
/* USB drive detected: <mount>/ps5steam -> <mount>/ps5pcgamelauncher (app_paths_rebrand,
 * references "Z:\\<mount>\\ps5steam" rewritten). Same return values; afterwards
 * app_paths_games_dir names the folder to use. */
int app_paths_rebrand_mount(const char *mount,AppRebrandReport *report);
/* "<mount>/ps5pcgamelauncher/games", or "<mount>/ps5steam/games" while only the old
 * folder exists (rename not done or failed). 0, or -1 (EINVAL, ENAMETOOLONG). */
int app_paths_games_dir(const char *mount,char *out,size_t capacity);
/* Build one path; arg is the mount/version where documented. 0, or -1 with
 * errno (EINVAL bad arg / invalid game id: 0, unknown provider; ENAMETOOLONG). */
int app_paths_build(AppPath which,uint32_t appid,const char *arg,char *out,size_t capacity);
/* First readable app image directory: /app0, else the sandbox view of it
 * (/app0 is hidden after the /data grant). 0, or -1 (ENOENT). */
int app_paths_app0(char *out,size_t capacity);
/* Free bytes of the file system holding path (nearest existing ancestor).
 * Native: libkernel _fstatfs via sceKernelDlsym (fstatfs is not importable).
 * 0, or -1 with errno. */
int app_paths_free_bytes(const char *path,uint64_t *bytes);
int app_paths_free_bytes_fd(int fd,uint64_t *bytes);
/* O10 diagnostics (docs/GAME_LAUNCH.md "Typ systemu plików"): statfs f_fstypename of the file system holding path (nearest
 * existing ancestor), NUL-terminated, cut to capacity. 0, or -1 with errno. Only for the fixed class below: never logged. */
int app_paths_fs_name(const char *path,char *out,size_t capacity);
/* Fixed allow-list of file-system names as one digit for diagnostics: 1 bfs, 2 nullfs, 3 exfat (exfat, exfatfs), 4 ufs,
 * 5 msdosfs, 6 tmpfs, 7 pfs, 8 unionfs, 9 any other name ("other"); 0 unknown (NULL or empty: statfs failed). Pure. */
enum {APP_FS_UNKNOWN=0,APP_FS_BFS=1,APP_FS_NULLFS=2,APP_FS_EXFAT=3,APP_FS_UFS=4,APP_FS_MSDOSFS=5,APP_FS_TMPFS=6,APP_FS_PFS=7,
      APP_FS_UNIONFS=8,APP_FS_OTHER=9};
int app_paths_fs_class(const char *name);
/* app_paths_fs_class of path's file system (APP_FS_UNKNOWN when statfs fails). */
int app_paths_fs_class_of(const char *path);
/* Directory listing usable in the console app: the native libc shim has no
 * opendir/readdir, so natively getdents (libkernel) is parsed with a 64 KiB
 * buffer (/data uses 64 KiB blocks; smaller buffers get EINVAL, prospero-win
 * measurement). Names are NUL-terminated and valid until the next call;
 * type is the d_type hint (0 unknown, 4 dir, 8 file, 10 link), never trusted
 * alone. next: NULL with errno 0 at the end, NULL with errno on error. */
typedef struct AppDir AppDir;
AppDir *app_dir_open(const char *path);
const char *app_dir_next(AppDir *dir,unsigned *type);
void app_dir_close(AppDir *dir);
/* Descriptor of the open directory (fstat it to check what was opened), or -1 with errno. */
int app_dir_fd(AppDir *dir);
/* mkdir -p: missing components are created with exactly mode (chmod after
 * mkdir, so the umask does not apply); existing ones are left as they are. */
int app_paths_mkdirs(const char *path,unsigned mode);
/* Tests: replace the console roots (legacy, data, homebrew, prospero, app0);
 * NULL keeps the default. Resets the active root to legacy. */
void app_paths_set_roots_for_test(const char *legacy,const char *data,const char *homebrew,const char *prospero,const char *app0);
/* Tests: the pre-item-67 /data root migrated by app_paths_init (set_roots_for_test clears it: no rebrand). */
void app_paths_set_old_root_for_test(const char *old_data);
#ifdef APP_PATHS_TEST
/* Fault injection: fail the n-th checkpoint (1-based) with errno=error; 0 off. */
void app_paths_fail_at_for_test(unsigned checkpoint,int error);
void app_paths_free_bytes_for_test(int enabled,uint64_t bytes);
/* O10: statfs answers this name for every path ("" = fails, NULL = real), or "PATH=name|PATH=name" (longest prefix; "" fails). */
void app_paths_fs_name_for_test(const char *name);
/* The native getdents record parser on a synthetic buffer: names found, or -1. */
int app_paths_dirents_for_test(const unsigned char *buffer,size_t used,char names[][256],unsigned capacity);
#endif

/* Directory exception for console-private stores: the private roots (and
 * their direct sanitized subdirectories) present files owned by uid 0 with
 * st_nlink 0 on 13.60. Stateless and header-only so store modules keep their
 * existing link dependencies. Used only inside PS5PCGL_NATIVE_APP builds. */
static inline int app_paths_is_private_root(const char *directory)
{
    /* The old /data root stays a private root: it serves a session whose rename failed. */
    static const char *const roots[]={APP_PATHS_LEGACY_ROOT,APP_PATHS_DATA_ROOT,APP_PATHS_OLD_DATA_ROOT};
    if(!directory) return 0;
    for(unsigned i=0;i<3;++i) {
        size_t n=strlen(roots[i]);
        if(strncmp(directory,roots[i],n)) continue;
        const char *rest=directory+n;
        if(!*rest) return 1;
        if(*rest!='/' || !rest[1]) return 0;
        ++rest;
        size_t length=strlen(rest);
        if(length>80 || rest[0]=='.') return 0;
        for(const char *p=rest;*p;++p) if(!((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='-'||*p=='_'||*p=='.')) return 0;
        return 1;
    }
    return 0;
}
#endif
