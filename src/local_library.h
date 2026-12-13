/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LOCAL_LIBRARY_H
#define PS5PCGL_LOCAL_LIBRARY_H
/* "Lokalne" worker (docs/LOCAL_GAMES.md section 4): scans the local game roots at start-up, after a drive change
 * (StorageTargetList.generation of storage_targets_presence every tick: no write probe) and on LOCAL_CMD_RESCAN; publishes the snapshot (mutex) and the
 * library part of PROVIDER_LOCAL through the attach callback (network_catalog_attach in the app). Every call below is
 * non-blocking (snapshot copies under the lock). Names and paths are never logged. */
#include "install_store.h"
#include "local_games.h"
#include "local_meta.h"
#include <stdint.h>

typedef struct LocalLibrary LocalLibrary;
/* Takes ownership of apps (memory_alloc'd, freed by the callee also on failure), as network_catalog_attach. 0 or -1 errno
 * (EAGAIN: try again at the next tick). */
typedef int (*LocalAttach)(void *ctx,unsigned provider,ContractApp *apps,uint32_t count);
enum {LOCAL_CMD_RESCAN=1};
typedef struct {
    int scanning,ready;            /* ready: at least one scan finished */
    uint32_t games,roots_usb,revision,no_exe,unsupported;   /* roots_usb: drives with a Games folder scanned (USB and extended storage) */
    uint64_t last_scan_utc;
    int last_error;                /* errno of the last failed scan / attach, 0 */
} LocalStatus;
/* private_root: registry directory (local-ids.bin, PrivateStore 0700); local_dir: APP_PATH_LOCAL (created 0777 when
 * missing, may be NULL - the app passes it only for a root in /data, never the legacy one that migration removes); attach may be NULL (tests). tick_ms 0 = 5000. Registers provider_local_ops(). NULL on failure. */
LocalLibrary *local_library_create(const char *private_root,const char *local_dir,LocalAttach attach,void *ctx,unsigned tick_ms);
void local_library_destroy(LocalLibrary *l);
/* 0 found and its folder exists on the scanned device (dir filled), 1 unknown game, 3 drive or folder unavailable. */
int local_library_locate(LocalLibrary *l,uint32_t id,char *dir,size_t capacity);
/* Copy of the scan entry. 0 or -1 (ENOENT). */
int local_library_info(LocalLibrary *l,uint32_t id,LocalGame *out);
/* "Installed" entries of present local games (state INSTALL_INSTALLED, record 0, size 0 when unknown). Count. */
unsigned local_library_scan_entries(LocalLibrary *l,InstallScanEntry *out,unsigned capacity);
/* Ids of present local games, ascending. Count. */
unsigned local_library_ids(LocalLibrary *l,uint32_t *ids,unsigned capacity);
int local_library_command(LocalLibrary *l,int command);
void local_library_status(LocalLibrary *l,LocalStatus *out);
/* The app's instance (set by create, cleared by destroy): provider_local reads covers through it. */
LocalLibrary *local_library_active(void);
/* Optional cover.jpg/.jpeg/.png (<= LOCAL_COVER_MAX) of a present game: managed buffer. 0, 1 none, -1 errno. */
#define LOCAL_COVER_MAX (2u*1024u*1024u)
int local_library_cover(LocalLibrary *l,uint32_t id,unsigned char **body,size_t *size);

/* ---- stage 2 (docs/LOCAL_GAMES.md section 11) ---- */
/* Metadata of a present game (non-blocking copy): the AppID in effect and its source, steam_appid.txt, the folder name. */
typedef struct {
    uint32_t id,steam_appid,file_appid;
    uint8_t match,renamed,no_match,root_kind;   /* LOCAL_MATCH_*, LOCAL_ROOT_* */
    uint32_t target_id;
    char name[LOCAL_NAME_MAX+1],folder[LOCAL_NAME_MAX+1];
} LocalMetaInfo;
int local_library_meta_info(LocalLibrary *l,uint32_t id,LocalMetaInfo *out);   /* 0 or -1 ENOENT */
/* AppID of the game's public Steam store data in effect, 0 none (non-blocking; provider_local, descriptions). */
uint32_t local_library_steam_appid(LocalLibrary *l,uint32_t id);
/* Blocking (local-meta.bin is written; worker threads only). "Zmień nazwę": name cleaned like a folder name, "" restores
 * the default name. set_match: the player's pick (appid + its store name); appid 0 = "Usuń dopasowanie" (no AppID from
 * steam_appid.txt or a search any more, the rename goes too). The library part is published again. 0 or -1 errno. */
int local_library_rename(LocalLibrary *l,uint32_t id,const char *name);
int local_library_set_match(LocalLibrary *l,uint32_t id,uint32_t appid,const char *steam_name);
/* Automatic metadata (game_meta.c, one lookup at a time): the next present game after after_id (ascending ids) that needs
 * a lookup now - SEARCH: no AppID, no choice of the player, never searched or the last search without a result older
 * than LOCAL_META_RETRY_S; NAME: steam_appid.txt without a known store name (same retry rule). 1 found, 0 none. */
enum {LOCAL_LOOKUP_SEARCH=1,LOCAL_LOOKUP_NAME=2};
typedef struct {uint32_t id,appid;int kind;char folder[LOCAL_NAME_MAX+1];char key[LOCAL_KEY_MAX];} LocalLookup;
int local_library_lookup_next(LocalLibrary *l,uint32_t after_id,uint64_t now_utc,LocalLookup *out);
/* Result of a lookup (blocking: local-meta.bin): appid + name of the match (SEARCH: AUTO match; NAME: the file's name),
 * or appid 0 = no result (negative cache: checked_utc). Ignored when the game's state changed meanwhile. 0 or -1 errno. */
int local_library_lookup_done(LocalLibrary *l,const LocalLookup *job,uint32_t appid,const char *steam_name,uint64_t now_utc);
/* Management (download_manager.c local jobs). source: folder, target and root kind of a present game (0, 1 unknown, 3 drive
 * missing). placed (blocking): after a verified copy into dest_dir (<APP_PATH_LOCAL>/<folder> or <USB>/Games/<folder>):
 * moved 1 = the registry key goes with the game (same number: profile, favourites and prefix stay) and so do its metadata,
 * moved 0 = the copy gets the player's choices (name, manual match); then a scan. rescan: after a removal. 0 or -1 errno. */
int local_library_source(LocalLibrary *l,uint32_t id,char *dir,size_t capacity,uint32_t *target_id,int *root_kind);
int local_library_placed(LocalLibrary *l,uint32_t id,int moved,const char *dest_dir);
const char *local_library_local_dir(LocalLibrary *l);   /* APP_PATH_LOCAL of the instance, "" none */
#endif
