/* SPDX-License-Identifier: GPL-3.0-or-later
 * "Moje presety" (night 2026-11-15 L3, docs/GAME_PRESETS.md): named presets of a game's settings, the games that use
 * them, and the export/import of a preset or of one game's settings to a file on USB or /data.
 *
 * A preset holds the game-independent part of a GameProfile (graphics, DirectDraw, controls, runtime options, Steam Cloud,
 * Steam emulation, Wine log, pad extras, "Język gry") - never the executable, arguments, working directory, detection,
 * favourite, last played or status. A game linked to a preset follows it: "Użyj dla tej gry" and every "Zaktualizuj"
 * write the preset's settings into the stored profile of each linked game (materialised: the launch reads only the
 * profile, unchanged). A player's own change of a covered setting in a linked game drops its link (game_preset_saved).
 *
 * Files: <private>/presets/presets.bin (PrivateStore, all presets + links, GAME_PRESET_SET_FILE_MAX) and exchange files
 * <mount>/ps5pcgamelauncher/presets/<name>.ps5pcgl (plain, portable between consoles). No server, no community part. */
#ifndef PS5PCGL_GAME_PRESET_H
#define PS5PCGL_GAME_PRESET_H
#include <stddef.h>
#include <stdint.h>
#include "game_profile.h"

#define GAME_PRESET_MAX 32u              /* presets kept */
#define GAME_PRESET_NAME 48u             /* name bytes with NUL: 1..47 bytes of printable UTF-8 */
#define GAME_PRESET_LINKS 2048u          /* games linked to a preset (all presets together) */
#define GAME_PRESET_RECORD_ID 0x0fffffffu /* appid of the GameProfile record inside a preset (never a real game's) */
#define GAME_PRESET_SET_VERSION 1u
#define GAME_PRESET_SET_FILE "presets.bin"
#define GAME_PRESET_SET_FILE_MAX (32u+GAME_PRESET_MAX*(8u+GAME_PRESET_NAME+GAME_PROFILE_RECORD_MAX)+GAME_PRESET_LINKS*8u)
#define GAME_PRESET_FILE_VERSION 1u
#define GAME_PRESET_FILE_MAX (32u+GAME_PRESET_NAME+GAME_PROFILE_RECORD_MAX)
#define GAME_PRESET_DIR "ps5pcgamelauncher/presets"   /* under a drive's mount ("/data", "/mnt/usbN", "/mnt/extN") */
#define GAME_PRESET_EXT ".ps5pcgl"
#define GAME_PRESET_PATH 96u             /* relative path of an exchange file under its mount */
#define GAME_PRESET_SCAN_MAX 24u         /* exchange files listed for "Importuj z pliku…" */
#define GAME_PRESET_MOUNTS 11u           /* == STORAGE_TARGET_MAX (internal, 8 USB, 2 extended storage) */

typedef struct {uint32_t id;char name[GAME_PRESET_NAME];GameProfile settings;} GamePreset;   /* settings.appid = GAME_PRESET_RECORD_ID */
typedef struct {uint32_t game,preset;} GamePresetLink;
typedef struct {
    uint32_t next_id,count,link_count;   /* ids grow from 1 and are never reused within the file */
    GamePreset presets[GAME_PRESET_MAX];
    GamePresetLink links[GAME_PRESET_LINKS];   /* sorted by game */
} GamePresetSet;   /* ~130 KiB: memory_budget (memory_calloc), never on the stack */

/* ---- settings (pure) ---- */
/* settings = the covered fields of profile on a default record (appid GAME_PRESET_RECORD_ID). */
void game_preset_capture(GameProfile *settings,const GameProfile *profile);
/* The covered fields of settings into profile: controls/graphics with their override bits (no bit: back to the game's
 * own default, as "Automatycznie" in the editor). */
void game_preset_apply(GameProfile *profile,const GameProfile *settings);
/* 1 when profile has exactly the covered settings of settings (controls/graphics compared only when chosen). */
int game_preset_same(const GameProfile *settings,const GameProfile *profile);
/* Name typed by the player: surrounding spaces dropped, 1..47 bytes, valid UTF-8 without control characters. 0 or -1 EINVAL. */
int game_preset_name_clean(const char *in,char out[GAME_PRESET_NAME]);

/* ---- the set (pure) ---- */
void game_preset_set_init(GamePresetSet *set);
int game_preset_index(const GamePresetSet *set,uint32_t id);   /* -1 none */
/* New preset from profile's settings: 0 (*id), -1 errno EINVAL (name), EEXIST (same name, ASCII case ignored), ENOSPC. */
int game_preset_add(GamePresetSet *set,const char *name,const GameProfile *profile,uint32_t *id);
/* name, or "name (2)" ... "(99)" when taken (cut to fit). 0 or -1 (EINVAL / EEXIST: none free). */
int game_preset_unique_name(const GamePresetSet *set,const char *name,char out[GAME_PRESET_NAME]);
int game_preset_rename(GamePresetSet *set,uint32_t id,const char *name);       /* 0 or -1 ENOENT/EINVAL/EEXIST */
int game_preset_update(GamePresetSet *set,uint32_t id,const GameProfile *profile); /* 0 or -1 ENOENT */
int game_preset_delete(GamePresetSet *set,uint32_t id);   /* its links go too; 0 or -1 ENOENT */
int game_preset_link(GamePresetSet *set,uint32_t game,uint32_t id);   /* id 0 = unlink; 0 or -1 EINVAL/ENOENT/ENOSPC */
uint32_t game_preset_linked(const GamePresetSet *set,uint32_t game);  /* preset id, 0 none */
/* Games linked to id (sorted): the count of all of them, the first capacity into out. */
unsigned game_preset_followers(const GamePresetSet *set,uint32_t id,uint32_t *out,unsigned capacity);
int game_preset_set_encode(const GamePresetSet *set,unsigned char *out,size_t capacity,size_t *size);
/* 0, -1 errno EINVAL (corrupt) / ENOTSUP (newer version). */
int game_preset_set_decode(const unsigned char *data,size_t size,GamePresetSet *set);

/* ---- exchange files (pure codec) ---- */
enum {GAME_PRESET_FILE_PRESET=1,GAME_PRESET_FILE_GAME=2};
typedef struct {
    uint8_t kind;                        /* GAME_PRESET_FILE_* */
    uint32_t game;                       /* FILE_GAME: the game id the settings come from (0 for a preset) */
    char name[GAME_PRESET_NAME];         /* FILE_PRESET: the preset's name ("" for a game) */
    GameProfile settings;                /* FILE_PRESET: covered fields; FILE_GAME: + executable/arguments/working dir */
} GamePresetExchange;
int game_preset_exchange_encode(const GamePresetExchange *x,unsigned char *out,size_t capacity,size_t *size);
int game_preset_exchange_decode(const unsigned char *data,size_t size,GamePresetExchange *x);   /* 0, -1 EINVAL/ENOTSUP */
/* File name: "preset-<name in [a-z0-9-]>.ps5pcgl" (the id when nothing is left) or "game-<stem>.ps5pcgl". 0 or -1. */
int game_preset_file_name(const GamePresetExchange *x,uint32_t preset_id,char *out,size_t capacity);
/* A game's exchange settings: covered + launch choices (executable, arguments, working dir with their override bits). */
void game_preset_capture_game(GameProfile *settings,const GameProfile *profile);
/* Launch choices of a game file into profile (only for the same game id). */
void game_preset_apply_game(GameProfile *profile,const GameProfile *settings);

/* ---- store and files (worker threads: blocking file IO) ---- */
int game_preset_store_load(const char *dir,GamePresetSet *set);         /* 0 loaded, 1 none yet (empty set), -1 errno */
int game_preset_store_save(const char *dir,const GamePresetSet *set);   /* creates dir (0700); 0 or -1 errno */
/* Writes x to <mount>/GAME_PRESET_DIR/<file name> (folders made, atomic rename). The relative path into path. 0 or -1. */
int game_preset_export(const char *mount,const GamePresetExchange *x,uint32_t preset_id,char *path,size_t capacity);
typedef struct {
    char path[GAME_PRESET_PATH];         /* under the mount: "ps5pcgamelauncher/presets/x.ps5pcgl" or "x.ps5pcgl" (drive root) */
    char name[GAME_PRESET_NAME];         /* preset name ("" for a game's settings) */
    uint32_t game, target;               /* the game id of a game file; target = the drive's STORAGE_ID_* */
    uint8_t kind;                        /* GAME_PRESET_FILE_* */
} GamePresetFileInfo;
/* Readable exchange files in GAME_PRESET_DIR and the root of each mount (sorted by drive, then path). Count listed. */
unsigned game_preset_scan(const char *const *mounts,const uint32_t *targets,unsigned mount_count,GamePresetFileInfo *out,unsigned capacity);
/* Reads <mount>/<path> (path as listed: no "..", no absolute path, .ps5pcgl). 0 or -1 errno. */
int game_preset_import_read(const char *mount,const char *path,GamePresetExchange *x);

/* ---- commands (worker thread) ---- */
enum {GAME_PRESET_CMD_LIST=1,GAME_PRESET_CMD_SAVE,GAME_PRESET_CMD_APPLY,GAME_PRESET_CMD_UNLINK,GAME_PRESET_CMD_UPDATE,
      GAME_PRESET_CMD_RENAME,GAME_PRESET_CMD_DELETE,GAME_PRESET_CMD_EXPORT_PRESET,GAME_PRESET_CMD_EXPORT_GAME,GAME_PRESET_CMD_SCAN,
      GAME_PRESET_CMD_IMPORT,GAME_PRESET_CMD_COUNT};
typedef struct {
    void *context;
    int (*profile_load)(void *context,uint32_t game,GameProfile *out);   /* 0 loaded, 1 none (defaults), -1 errno */
    int (*profile_save)(void *context,const GameProfile *profile);       /* the editor's merge (game_launch_profile_edit) */
    const char *store_dir;               /* <private>/presets */
    unsigned mount_count;                /* drives for export/import */
    const char *mounts[GAME_PRESET_MOUNTS];
    uint32_t targets[GAME_PRESET_MOUNTS];
} GamePresetEnv;
typedef struct {
    int command;                         /* GAME_PRESET_CMD_* */
    uint32_t game,preset,target;         /* game of the menu; preset id; drive (STORAGE_ID_*) of an export */
    char name[GAME_PRESET_NAME];         /* SAVE / RENAME */
    char path[GAME_PRESET_PATH];         /* IMPORT: a scanned file (with target) */
    const GameProfile *profile;          /* SAVE / UPDATE / EXPORT_GAME: the game's settings now (editor copy), NULL = stored */
} GamePresetCommand;
typedef struct {
    int rc,error;                        /* 0 / -1 + errno */
    uint32_t preset;                     /* SAVE / IMPORT of a preset: the new id */
    unsigned followers,followers_failed; /* APPLY / UPDATE: games written, games that could not be written */
    uint8_t game_changed;                /* the stored profile of cmd.game changed (the editor reloads it) */
    uint8_t import_kind;                 /* IMPORT: GAME_PRESET_FILE_* */
    uint8_t import_other;                /* IMPORT of a game file from another game: launch choices not applied */
    char path[GAME_PRESET_PATH];         /* EXPORT: the file written (relative to the drive) */
    unsigned file_count;                 /* SCAN */
    GamePresetFileInfo files[GAME_PRESET_SCAN_MAX];
} GamePresetResult;
/* Runs one command on the stored set (loaded into *set, which holds the newest set afterwards, also on failure: the set as
 * stored). 0 or -1 (result->error). Diagnostics: profile.stage 20 + command (error = errno), 33 followers written (count). */
int game_preset_run(const GamePresetEnv *env,const GamePresetCommand *cmd,GamePresetSet *set,GamePresetResult *result);
/* After the editor's save of profile (worker): a linked game whose covered settings differ from its preset loses the link.
 * 1 link dropped, 0 nothing to do, -1 errno. scratch: a set buffer of the caller (NULL: allocated here). */
int game_preset_saved(const char *store_dir,const GameProfile *profile,GamePresetSet *scratch);
#endif
