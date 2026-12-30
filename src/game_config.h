/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GAME_CONFIG_H
#define PS5PCGL_GAME_CONFIG_H
#include "lan_fs.h"

#define GAME_CONFIG_FILES 128u
#define GAME_CONFIG_BYTES 65536u
#define GAME_CONFIG_LINES 4096u
#define GAME_CONFIG_PATH 384u
#define GAME_CONFIG_TEXT 512u
enum {CONFIG_SCAN=1,CONFIG_OPEN,CONFIG_EDIT,CONFIG_ADD,CONFIG_DELETE,CONFIG_RESTORE,CONFIG_ORIGINAL,CONFIG_CLOSE};
enum {CONFIG_OK,CONFIG_BUSY,CONFIG_MISSING,CONFIG_IO,CONFIG_READONLY,CONFIG_CHANGED,CONFIG_UNSUPPORTED,
      CONFIG_LIMIT,CONFIG_LEGACY,CONFIG_BACKUP,CONFIG_ENDING,CONFIG_SAVED,CONFIG_RESTORED,CONFIG_STATUS_COUNT};
enum {CONFIG_UTF8,CONFIG_UTF16,CONFIG_BYTES};
typedef struct {
    uint32_t appid;
    unsigned command,row;
    char text[GAME_CONFIG_TEXT];
} GameConfigJob;
typedef struct {
    char path[GAME_CONFIG_PATH]; /* install-relative or relative to drive_c/users */
    uint64_t size;
    unsigned prefix,rank;
} GameConfigFile;
typedef struct {
    unsigned start,end,after,display;
} GameConfigLine;
typedef struct {
    unsigned size,count,encoding,bom;
    uint8_t raw[GAME_CONFIG_BYTES];
    GameConfigLine lines[GAME_CONFIG_LINES];
    char text[2*GAME_CONFIG_BYTES+GAME_CONFIG_LINES]; /* UTF-8, NUL per line */
} GameConfigDoc;
typedef struct {
    uint32_t appid;
    unsigned count,partial,index,opened,readonly,previous,original;
    GameConfigFile files[GAME_CONFIG_FILES];
    GameConfigDoc doc;
    LanFsStamp stamp;
} GameConfig;
static inline const char *game_config_line(const GameConfigDoc *d,unsigned row){
    return d->text+d->lines[row].display;
}
/* ui-io only. Absolute roots come from the install table/local library, app_paths and the private store.
 * No path from a keyboard or intent. Non-scan commands refer to this session's list by index. */
int game_config_run(GameConfig *,const GameConfigJob *,const char *install,const char *prefix,const char *private_root);
#endif
