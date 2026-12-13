/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PSFWD_TILE_H
#define PS5PCGL_PSFWD_TILE_H
#include <stddef.h>
#include <stdint.h>
#include "lapy_client.h"
#include "smp_client.h"

/* Optional per-game Home tile in PS5 Forwarder Format v1
 * (third_party/ps5-forwarder-format/SPEC.md, GPL-3.0-or-later): a folder
 * /data/homebrew/PPSA992xx-998xx whose forwarder.json starts PS5 PC Game Launcher with
 * "--launch steam:<appid> --exit-after-game". Our bookkeeping file
 * ps5steam-tile.json marks tiles we own; nothing else is ever modified. */
#define PSFWD_FIRST_ID 99200u
#define PSFWD_LAST_ID 99899u
#define PSFWD_TAG_FILE "ps5steam-tile.json"
#define PSFWD_REQUEST_SIZE 0x1020u
#define PSFWD_REPLY_SIZE 0x18u
#define PSFWD_MAGIC 0x4C574650u
#define PSFWD_LAUNCHER_PORT 10199u
#define PSFWD_LAUNCHER_ELF_LIMIT (1024u*1024u)
#define PSFWD_ICON_SIZE 512u
/* template/ of ps5-forwarder-format @22e8762 (third_party/ps5-forwarder-format/UPSTREAM.json). */
#define PSFWD_EBOOT_SHA256 "3944ed19d258d348be0dda445959740919be4f727d6e6766e783b8a01c298331"
#define PSFWD_LIBC_SHA256 "e6ff45d16adf687855cc3b33b0c8a4132b6504360b221e0a34c7e99fb3ba0036"
#define PSFWD_LAUNCHER_SHA256 "21013001a777ffacf2d1104984989c705e57b5d855c45090fe8ba12cfa465d84"

int psfwd_title_valid(const char *title_id);         /* PPSA|CUSA|LAPY + 5 digits */
int psfwd_title_reserved(const char *title_id);      /* SPEC §5 + target registry */
/* forwarder.json for our app: {"format":"ps5-forwarder/1","target":"PPSA99587","args":[...],"creator":"PS5 PC Game Launcher"}.
 * The tag file and its format keep the pre-item-67 names: tiles made by earlier builds stay ours. */
int psfwd_forwarder_json(uint32_t appid,char *out,size_t capacity,size_t *length);
/* sce_sys/param.json exactly as psfwd_param_json() writes it (SPEC §3). */
int psfwd_param_json(const char *title_id,const char *name,char *out,size_t capacity,size_t *length);
/* 512x512 RGB PNG (stored deflate) of a cover (0x00RRGGBB, w x h), letterboxed
 * on the UI background; pixels NULL draws a placeholder. Buffer from memory_budget. */
int psfwd_icon_png(const uint32_t *pixels,unsigned width,unsigned height,unsigned char **png,size_t *size);
/* eboot.bin and sce_module/libc.prx in template_dir match the pinned hashes. 0 or -1 (EBADMSG). */
int psfwd_template_verify(const char *template_dir);

typedef struct {
    uint32_t appid;
    char name[257];                 /* tile title (UTF-8; control characters dropped) */
    const uint32_t *cover;          /* optional 0x00RRGGBB pixels */
    unsigned cover_width,cover_height;
    /* 1: the user chose "Utwórz kafelek" (clears the opt-out below after success);
     * 0 (memset default): automatic ("kafelek po instalacji") - refused with ECANCELED while the user opted out. */
    int user_request;
} PsfwdTileSpec;
typedef struct {
    char title_id[16];
    int replaced;                   /* an existing tile of this app was updated */
    int smp_state;                  /* SMP_STAGE_* after registration, -1 not attempted */
    uint32_t smp_code;
} PsfwdTileReport;
/* Our tile for appid under the homebrew root. 0 found, 1 none, -1 IO. */
int psfwd_tile_find(uint32_t appid,char title_id[16]);
/* Lowest free, unreserved ID in PPSA99200-PPSA99899. 0, or -1 (ENOSPC). */
int psfwd_tile_allocate(char title_id[16]);
/* Build the tile beside its place (.staging-<ID>) and rename it in; an
 * existing tile of the same app is replaced in place. template_dir NULL =
 * <app0>/psfwd. 0 or -1 errno. */
int psfwd_tile_create(const PsfwdTileSpec *spec,const char *template_dir,PsfwdTileReport *report);
/* Create + ShadowMountPlus registration (failure to register keeps the tile:
 * SMP rescans; report->smp_state tells). */
int psfwd_tile_install(const PsfwdTileSpec *spec,const char *template_dir,const SmpClient *smp,PsfwdTileReport *report);
/* Remove our tile of appid: folder first, then the SMP source/registration.
 * 0 removed, 1 no tile of appid, -1 errno. Leaves the opt-out alone (game uninstall). */
int psfwd_tile_remove(uint32_t appid,const SmpClient *smp,PsfwdTileReport *report);

/* ---- "Usuń kafelek" and detection (docs/GAME_TILES.md) ------------------------------------
 * Why removed tiles came back: ShadowMountPlus rescans /data/homebrew (~15 s) and registers every
 * folder with sce_sys/param.json that is missing from app.db - deleting the tile in the PS5 menu
 * leaves our folder, so SMP installs it again. Only removing the folder ends it. The user's choice
 * is kept in <private root>/tiles-optout.lst ("ps5pcgl-tile-optout/1", lines "<game id> <ID|->"),
 * outside /data/homebrew; automatic creation never overrides it. */
#define PSFWD_OPTOUT_FILE "tiles-optout.lst"
#define PSFWD_OPTOUT_LIMIT 20000u
enum {PSFWD_TILE_NONE=0,        /* no tile folder of this game */
      PSFWD_TILE_READY,         /* folder + SMP: registered and installed (on Home) */
      PSFWD_TILE_PENDING,       /* folder + SMP: submitted, waiting for its scan/install */
      PSFWD_TILE_UNREGISTERED,  /* folder, SMP has no row (its next scan adds it) */
      PSFWD_TILE_UNKNOWN,       /* folder, SMP not asked or not answering */
      PSFWD_TILE_COLLISION,     /* folder, but SMP shows the ID owned by another app/path */
      PSFWD_TILE_LEFTOVER};     /* no folder, SMP still registers the ID we removed ("Usuń kafelek" again cleans it) */
typedef struct {
    int state;                      /* PSFWD_TILE_* */
    int smp;                        /* SMP_* answer (SMP_UNAVAILABLE when not asked/failed) */
    int user_removed;               /* 1 opted out, 0 not, -1 opt-out list unreadable */
    char title_id[16];              /* tile ID ("" none) */
} PsfwdTileStatus;
/* Folder + registration state of appid's tile. smp NULL = folders only (state UNKNOWN/NONE,
 * no network). Worker thread (SMP blocks up to its timeout). 0, or -1 errno (homebrew unreadable). */
int psfwd_tile_status(uint32_t appid,const SmpClient *smp,PsfwdTileStatus *out);
/* 1 the user removed appid's tile (title_id, if given, = the ID it had or ""), 0 not, -1 errno
 * (list damaged/unreadable: automatic creation treats it as opted out). */
int psfwd_tile_optout_get(uint32_t appid,char title_id[16]);
/* Set (removed=1, title_id: its ID or NULL) or clear (removed=0) the opt-out; atomic rewrite. 0 or -1 errno. */
int psfwd_tile_optout_set(uint32_t appid,int removed,const char *title_id);
/* "Usuń kafelek": opt-out first (a crash cannot bring the tile back), then psfwd_tile_remove. With no
 * folder left it also retries the SMP clean-up of the ID it recorded, only while no folder holds that
 * ID (never another app's tile). Idempotent: 0 removed/cleaned, 1 nothing left, -1 errno. Never
 * touches game files or other tiles. */
int psfwd_tile_remove_user(uint32_t appid,const SmpClient *smp,PsfwdTileReport *report);

/* ---- launcher payload protocol (SPEC §7) -------------------------------------------- */
enum {PSFWD_STAGE_STARTED=0,PSFWD_STAGE_BAD_REQUEST=1,PSFWD_STAGE_NO_USER=2,PSFWD_STAGE_REFUSED=3};
enum {PSFWD_LAUNCHED,PSFWD_QUEUED,PSFWD_NO_LAUNCHER,PSFWD_BAD_REQUEST,PSFWD_NO_USER,PSFWD_REFUSED,PSFWD_NO_REPLY};
typedef struct {int received,status;uint32_t stage,first_code,second_code;int32_t user;} PsfwdReply;
int psfwd_launcher_encode(const char *target,int argc,const char *const *argv,unsigned char out[PSFWD_REQUEST_SIZE]);
int psfwd_launcher_decode(const unsigned char in[PSFWD_REPLY_SIZE],PsfwdReply *reply);
/* Probe 10199; when silent and elf is given, start it through elfldr and wait
 * up to 3 s; send the request, read the reply. 0 launched/queued, -1 otherwise. */
int psfwd_launcher_launch(const LocalNetOps *net,const char *target,int argc,const char *const *argv,
                          const unsigned char *elf,size_t elf_size,PsfwdReply *reply);
/* Our existing tiles get the current verified forwarder program (eboot.bin, libc.prx); template_dir NULL = <app0>/psfwd.
 * 0 (updated = tiles changed) or -1 errno. */
int psfwd_tile_refresh(const char *template_dir,unsigned *updated);

/* ---- tile remover payload (console/tile_remover_payload.c) ------------------------------
 * ShadowMountPlus refuses games/uninstall while a title runs (the app always is one). The app sends the remover to
 * elfldr; it serves one request on 127.0.0.1:PSFWD_REMOVER_PORT: request {u32 magic, u32 version 1, char title[9],
 * pad}, reply {u32 magic, u32 version 1, u32 stage, u32 code}. Only an ID of our tile range whose folder is gone. */
#define PSFWD_REMOVER_PORT 10196u
#define PSFWD_REMOVER_MAGIC 0x31524D54u   /* "TMR1" */
#define PSFWD_REMOVER_REQUEST_SIZE 24u
#define PSFWD_REMOVER_REPLY_SIZE 16u
#define PSFWD_REMOVER_ELF_LIMIT (256u*1024u)
enum {PSFWD_REMOVER_DONE=0,PSFWD_REMOVER_BAD_REQUEST=1,PSFWD_REMOVER_FOLDER_PRESENT=2,PSFWD_REMOVER_INIT_FAILED=3,
      PSFWD_REMOVER_REFUSED=4,PSFWD_REMOVER_NO_PAYLOAD=5,PSFWD_REMOVER_NO_REPLY=6};
/* Same IDs as the tile allocator: PPSA99200-99899 without the reserved ones in that range (tests compare). */
static inline int psfwd_remover_title_ok(const char *t)
{
    unsigned v=0;
    if(!t||t[0]!='P'||t[1]!='P'||t[2]!='S'||t[3]!='A') return 0;
    for(unsigned i=4;i<9;++i){if(t[i]<'0'||t[i]>'9') return 0;v=v*10+(unsigned)(t[i]-'0');}
    return !t[9]&&v>=PSFWD_FIRST_ID&&v<=PSFWD_LAST_ID&&v!=99203u&&v!=99764u&&v!=99587u;
}
/* Unregister a retired tile ID through the remover (embedded in the native app; elsewhere PSFWD_REMOVER_NO_PAYLOAD).
 * 0 accepted (asynchronous), -1 with stage and code set. */
int psfwd_tile_unregister(const LocalNetOps *net,const char *title_id,uint32_t *stage,uint32_t *code);
#endif
