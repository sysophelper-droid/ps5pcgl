/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LOCAL_GAMES_H
#define PS5PCGL_LOCAL_GAMES_H
/* Local games (provider "local", docs/LOCAL_GAMES.md): Windows games the player copied to <USB>/Games/<folder> or
 * <private root>/local/<folder>. Pure logic without threads: scan of the roots, bounded walk of a game folder,
 * ranking of its .exe files, folder name cleaning and the id registry (local-ids.bin). Game folders are only read
 * (opendir, lstat, open O_RDONLY) - never written. Names and paths are never logged: diagnostics carry counts. */
#include "contract.h"
#include "game_id.h"
#include "pe_image.h"
#include "storage_targets.h"
#include <stdatomic.h>
#include <stdint.h>

#define LOCAL_GAMES_MAX 512u          /* game folders in one scan (all roots) */
#define LOCAL_ROOT_ENTRIES_MAX 4096u  /* entries read from one root directory */
#define LOCAL_DEPTH_MAX 6u            /* directory levels below a game folder */
#define LOCAL_WALK_ENTRIES_MAX 50000u /* entries visited in one game folder */
#define LOCAL_EXE_MAX 64u             /* .exe candidates collected per folder */
#define LOCAL_PE_PARSE_MAX 8u         /* best pre-scored candidates read by pe_parse */
#define LOCAL_NAME_MAX CONTRACT_MAX_NAME_UTF8_BYTES
#define LOCAL_REGISTRY_MAX 4096u      /* keys in local-ids.bin (numbers never return to the pool) */
#define LOCAL_KEY_MAX 788u            /* root key and folder name (<= 765 UTF-8 bytes) */
#define LOCAL_REGISTRY_FILE "local-ids.bin"
#define LOCAL_REGISTRY_FILE_MAX (4u*1024u*1024u)
#define LOCAL_GAMES_DIR "Games"       /* folder on a USB drive, matched case-insensitively */

enum {LOCAL_ROOT_DATA=0,LOCAL_ROOT_USB=1};   /* USB: <mount>/Games of a USB drive or of extended storage (/mnt/ext*), one key space */
enum {LOCAL_PROBLEM_NONE=0,LOCAL_PROBLEM_NO_EXE=1,LOCAL_PROBLEM_UNSUPPORTED=2 /* anti-cheat / publisher launcher */};
typedef struct {
    uint32_t id;                    /* GAME_ID(PROVIDER_LOCAL,n) */
    uint32_t target_id;             /* STORAGE_ID_INTERNAL / STORAGE_ID_USB(slot) / STORAGE_ID_EXT(slot) */
    uint8_t root_kind,arch,problem,size_complete;
    uint64_t size_bytes;
    uint64_t dev;                   /* st_dev of the game folder at the scan (0 unknown): locate refuses another drive */
    char dir[STORAGE_PATH_MAX];     /* absolute path of the game folder (never logged) */
    char exe[PE_PATH_MAX];          /* relative, '/'-separated; "" none */
    char name[LOCAL_NAME_MAX+1];    /* shown name: the player's "Zmień nazwę", else the matched Steam name, else folder */
    /* Stage 2 (section 11): steam_appid.txt of the folder, the AppID in effect (local_library.c applies local-meta.bin) and
     * its source (LOCAL_MATCH_* of local_meta.h), the registry key and the cleaned folder name (the default name). */
    uint32_t file_appid,steam_appid;
    uint8_t match,renamed,no_match,reserved;
    char key[LOCAL_KEY_MAX];
    char folder[LOCAL_NAME_MAX+1];
} LocalGame;
typedef struct {
    uint32_t roots_scanned,roots_absent,folders,games,no_exe,unsupported,invalid_names,skipped_symlinks,
             limit_games,limit_entries,limit_exe,duplicates,collisions,registry_new,registry_full;
} LocalScanStats;
typedef struct {LocalGame *games;uint32_t count;uint32_t generation;LocalScanStats stats;} LocalGameTable; /* sorted by id */

/* Key <-> number registry (local-ids.bin in a PrivateStore directory). */
typedef struct {uint32_t n;uint32_t offset;uint16_t length;} LocalRegistryEntry;
typedef struct {
    LocalRegistryEntry *entries;uint32_t count,capacity;
    char *pool;uint32_t pool_size,pool_capacity;
    uint8_t dirty,corrupt,ram_only;
    char directory[STORAGE_PATH_MAX];
} LocalRegistry;
/* Loads dir/local-ids.bin (dir NULL: RAM only). 0 (also absent file); a corrupt file is renamed to local-ids.bin.bad,
 * the registry starts empty (corrupt=1, diagnostics code 7) and still returns 0. -1 errno ENOMEM/EINVAL. */
int local_registry_load(LocalRegistry *r,const char *dir);
/* Saves when dirty (atomic, 0600). 0 or -1 errno. */
int local_registry_save(LocalRegistry *r);
/* Read-only: the numbers of dir/local-ids.bin (every key, retired ones too) into ids[capacity]. 0 (*count), 1 no file,
 * -1 errno (EBADMSG damaged, ENOSPC more than capacity, ENOMEM, EINVAL, IO). Never renames or writes (docs/GAME_DATA_CLEANUP.md). */
int local_registry_numbers(const char *dir,uint32_t *ids,unsigned capacity,unsigned *count);
/* Folded lookup after the caller verifies the registry's device and link count. 1 present, 0 absent, -1 error. */
int local_registry_contains_fd(int fd,const char *key,atomic_int *cancel);
void local_registry_free(LocalRegistry *r);
/* Number of key (folded comparison); new keys get FNV-1a32 & 0x0fffffff, collisions probed ("key#k", then +1).
 * 0 assigned, -1 errno ENOSPC (registry full), ENOMEM, EINVAL. *collided = 1 when the first number was taken. */
int local_registry_assign(LocalRegistry *r,const char *key,uint32_t *number,int *collided);

/* Scan: local_dir (APP_PATH_LOCAL, may be NULL/absent) and <mount>/Games of the USB targets READY, READ_ONLY or FULL.
 * 0; -1 errno ENOMEM / ECANCELED / EINVAL. out->games from memory_alloc (local_games_table_free). Never writes in roots. */
int local_games_scan(const StorageTargetList *targets,const char *local_dir,LocalRegistry *registry,atomic_int *cancelled,
                     LocalGameTable *out);
void local_games_table_free(LocalGameTable *t);
const LocalGame *local_games_find(const LocalGameTable *t,uint32_t id);
/* Name checks shared with the ZIP listing, before any PE bytes are available. */
int local_games_skip_folder(const char *name);
int local_games_start_role(const char *relative); /* game or launcher role, -1 if excluded */
/* One game folder: walk, ranking, name. 0 (out filled except id/target_id/root_kind), -1 errno (ENOENT, ECANCELED...). */
int local_games_inspect(const char *dir,const char *folder_name,atomic_int *cancelled,LocalGame *out,LocalScanStats *stats);
/* Bounded read-only walk of dir (depth <= LOCAL_DEPTH_MAX, <= LOCAL_WALK_ENTRIES_MAX entries, links skipped). visit gets
 * regular files: relative '/' path, depth, size; non-zero stops the walk. 0 complete, 1 truncated by a limit,
 * -1 errno (ENOENT/ENOTDIR on dir itself, ECANCELED, or visit's stop: EINTR). */
typedef int (*LocalVisit)(void *ctx,const char *relative,unsigned depth,uint64_t size);
int local_games_walk(const char *dir,LocalVisit visit,void *ctx,atomic_int *cancelled);
/* Library part (app_type 0, has_playtime 0), sorted by id; *apps managed (caller frees, network_catalog_attach owns). */
int local_games_to_apps(const LocalGameTable *t,ContractApp **apps,uint32_t *count);
/* Folder name -> UI name: control bytes -> space, invalid UTF-8 -> '?', trimmed, cut at a character boundary. */
void local_games_clean_name(const char *in,char *out,size_t capacity);
/* steam_appid.txt in the root of a game folder (O_NOFOLLOW, regular file, <= LOCAL_APPID_FILE_MAX bytes): optional UTF-8
 * BOM and surrounding whitespace, then 1..9 decimal digits, value 1..2^28-1. 0 (*appid set), 1 absent or invalid. */
#define LOCAL_APPID_FILE "steam_appid.txt"
#define LOCAL_APPID_FILE_MAX 64u
int local_games_read_appid(const char *dir,uint32_t *appid);
/* A game moved between roots keeps its number: old_key's entry gets new_key; an entry already holding new_key (another
 * number) is retired under "retired/<n>" (numbers never return to the pool). 0, -1 errno ENOENT (old_key unknown),
 * EINVAL, ENOMEM. Sets dirty. */
int local_registry_rekey(LocalRegistry *r,const char *old_key,const char *new_key);
/* Registry key of a folder: "data/<name>" or "usb/<name>". 0 or -1 (too long). */
int local_games_key(int root_kind,const char *folder_name,char *out,size_t capacity);
#ifdef LOCAL_GAMES_TEST
void local_games_set_hash_for_test(uint32_t (*hash)(const char *key));
void local_games_set_folder_hook_for_test(void (*hook)(const char *dir));
void local_games_set_readdir_fail_for_test(unsigned after);
#endif
#endif
