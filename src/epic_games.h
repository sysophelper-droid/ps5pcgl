/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_EPIC_GAMES_H
#define PS5PCGL_EPIC_GAMES_H
/* Epic game facts beyond the aggregated library (docs/EPIC_INSTALL.md): what installs, launches and cloud saves need
 * and ContractApp does not carry (appName, namespace, catalog ids, build, flags, CloudSaveFolder and its filters, the
 * catalog's extra command line, the DLC -> game link). provider_epic writes them at every library sync to
 * EPIC_GAMES_FILE in the private root (PrivateStore: atomic, read back; CRC-32); the download manager, the launch and
 * Epic Cloud read one record on demand (no table stays in memory). No titles are stored.
 * Also here: the per-install file ".ps5steam/epic-game.bin" (what the install found in the manifest: launch exe and
 * command, EOS scan, installed DLC) and the Epic session copy that other threads get from the account worker.
 * appNames, namespaces and catalog ids are secrets for diagnostics: nothing here logs. */
#include <stddef.h>
#include <stdint.h>
#define EPIC_GAMES_FILE "epic-games.bin"
#define EPIC_GAMES_LOCK "epic-games.lock"
#define EPIC_GAMES_MAX 5000u                 /* = EPIC_LIBRARY_ITEMS_MAX */
#define EPIC_FACT_NAME 64                    /* = EPIC_NAME_MAX: appName, namespace, catalogItemId */
#define EPIC_FACT_BUILD 128                  /* = EPIC_BUILD_MAX */
#define EPIC_FACT_TEXT 256                   /* CloudSaveFolder, CloudIncludeList, CloudExcludeList, AdditionalCommandLine */
#define EPIC_FACT_PATH 260                   /* launch exe (install-relative) */
#define EPIC_DLC_MAX 32u                     /* DLC packages installed with one game */
#define EPIC_GAMES_FILE_MAX (8u*1024u*1024u)
#define EPIC_INSTALL_INFO "epic-game.bin"    /* in <game>/.ps5steam */
#define EPIC_SESSION_TOKEN_MAX 8192          /* = EPIC_TOKEN_MAX */
typedef struct {
    uint32_t id,main_id;                     /* main_id: a DLC's game (0 = a game, or its game is unknown) */
    uint32_t flags;                          /* EPIC_GAME_* (epic_library.h) */
    uint8_t third_party;
    char app_name[EPIC_FACT_NAME],namespace_id[EPIC_FACT_NAME],catalog_item_id[EPIC_FACT_NAME],build_version[EPIC_FACT_BUILD];
    char cloud_folder[EPIC_FACT_TEXT],cloud_include[EPIC_FACT_TEXT],cloud_exclude[EPIC_FACT_TEXT],launch_args[EPIC_FACT_TEXT];
} EpicGameFacts;
/* Replaces the file (count 0 removes it). 0 or -1 errno (EINVAL bad record/count). */
int epic_games_save(const char *dir,const EpicGameFacts *facts,unsigned count);
/* Record of id; dlc (may be NULL): ids of DLC with main_id == id that have a Windows build (EPIC_GAME_WINDOWS_ASSET),
 * ascending, at most capacity. 0 found, 1 absent (no file or no record), -1 errno (EBADMSG corrupt). */
int epic_games_find(const char *dir,uint32_t id,EpicGameFacts *out,uint32_t *dlc,unsigned capacity,unsigned *dlc_count);
/* Pure (tests): encode into managed memory / decode one record from a file image. */
int epic_games_encode(const EpicGameFacts *facts,unsigned count,unsigned char **out,size_t *size);
int epic_games_decode_find(const unsigned char *data,size_t size,uint32_t id,EpicGameFacts *out,uint32_t *dlc,unsigned capacity,unsigned *dlc_count);
/* 1 when s is printable ASCII without '"' (values that reach command lines, paths and the info file). */
int epic_fact_text_ok(const char *s,size_t capacity);

/* ---- per-install info (written by the Epic installer after the commit, read by launch/cloud/details) ---- */
typedef struct {
    uint32_t id,flags,eos;                   /* EPIC_GAME_* of the facts at install time, EPIC_EOS_* of the file list */
    char app_name[EPIC_FACT_NAME],namespace_id[EPIC_FACT_NAME],catalog_item_id[EPIC_FACT_NAME],build_version[EPIC_FACT_BUILD];
    char launch_exe[EPIC_FACT_PATH],launch_command[EPIC_FACT_TEXT],launch_args[EPIC_FACT_TEXT];
    char cloud_folder[EPIC_FACT_TEXT],cloud_include[EPIC_FACT_TEXT],cloud_exclude[EPIC_FACT_TEXT];
    uint32_t dlc[EPIC_DLC_MAX];unsigned dlc_count;   /* installed DLC packages */
} EpicInstallInfo;
/* Atomic replace (tmp, fsync, rename). 0 or -1 errno. */
int epic_install_info_save(const char *game_dir,const EpicInstallInfo *info);
/* 0 loaded, 1 absent, -1 errno (EBADMSG damaged). */
int epic_install_info_load(const char *game_dir,EpicInstallInfo *out);
/* The facts' launch-relevant fields copied into an info record (id, flags, names, build, cloud, args). */
void epic_install_info_from_facts(EpicInstallInfo *info,const EpicGameFacts *facts);

/* ---- session copy for other threads (access token of the launcher client) ---- */
typedef struct {
    char access_token[EPIC_SESSION_TOKEN_MAX+1];
    char account_id[33];                     /* 32 lowercase hex */
    char display_name[129];
    int64_t expires_at;                      /* Unix seconds, 0 unknown */
} EpicSession;
void epic_session_wipe(EpicSession *session);
#endif
