/* SPDX-License-Identifier: GPL-3.0-or-later
 * Steam Input map of a game for gbe_fork (PEERS_2026-11-16 item 33a, docs/STEAMWORKS_LAYER.md "Steam Input").
 * A game that ships a Steam Input action manifest (steam_input_manifest.vdf) names a controller configuration
 * ("controller_mappings" VDF) per controller type. gbe_fork's Steam Input reads one text file per action set,
 * steam_settings/controller/<set>.txt, one "ACTION=BUTTON[,BUTTON...][=source mode]" line per action (button and
 * analog names of gbe_fork README.release.md "Controller", release-2026_09_27). This module turns the Xbox (else
 * PlayStation) configuration into those files' text; steamworks_layer writes them. Idea from Playden
 * src/runtime/steam_input.cpp (leolobato/playden-ps5 98cb2d9, GPL-3.0): reimplemented in C, no code copied.
 * Pure parsing + a bounded walk of the game folder (no links, no hidden folders); nothing reaches the logs but
 * counts (diag 5110-5112). Worker threads only (blocking file IO). */
#ifndef PS5PCGL_STEAM_INPUT_H
#define PS5PCGL_STEAM_INPUT_H
#include <stddef.h>
#include <stdint.h>

#define STEAM_INPUT_SETS_MAX 32u          /* action sets written (more: E2BIG, nothing written) */
#define STEAM_INPUT_NAME_MAX 64u          /* set/action name bytes incl. NUL ([A-Za-z0-9_-]) */
#define STEAM_INPUT_TEXT_MAX 8192u        /* one set's file text incl. NUL */
#define STEAM_INPUT_FILE_MAX (4u*1024u*1024u) /* manifest / configuration size */
#define STEAM_INPUT_DEPTH_MAX 6u          /* folder depth searched for the manifest */
#define STEAM_INPUT_VISIT_MAX 50000u      /* folder entries looked at by that search */
#define STEAM_INPUT_LOST_MAX 16u          /* lost actions remembered (tests); the count is exact */
#define STEAM_INPUT_MANIFEST "steam_input_manifest.vdf"
#define STEAM_INPUT_SWITCH "PW_STEAM_INPUT" /* profile [debug] env line read by the app (off|auto|full) */

/* Policy of a launch (the profile's PW_STEAM_INPUT, else the built-in list):
 * OFF  - no map: files an earlier launch wrote are removed (the game reads the pad without Steam Input, as before 1.2.0);
 * AUTO - the map only when every stick and trigger action of every set converts (a game that also reads XInput hides
 *        that pad once Steam Input reports one: a lost stick would play worse than no map, Euro Truck Simulator 2);
 * FULL - the map without the actions gbe cannot drive. */
enum {STEAM_INPUT_OFF=0,STEAM_INPUT_AUTO=1,STEAM_INPUT_FULL=2};
/* Result of steam_input_load (also diag 5110 + status). */
enum {STEAM_INPUT_R_MAP=0,       /* count sets converted */
      STEAM_INPUT_R_NONE=1,      /* policy off, no manifest, or nothing bound */
      STEAM_INPUT_R_LOST=2,      /* AUTO refused: a stick/trigger action cannot be driven (lost > 0, count 0) */
      STEAM_INPUT_R_BAD=3,       /* manifest/configuration unreadable, malformed or over a limit (count 0) */
      STEAM_INPUT_R_COUNT};

typedef struct {char name[STEAM_INPUT_NAME_MAX];char text[STEAM_INPUT_TEXT_MAX];} SteamInputSet;
typedef struct {
    SteamInputSet set[STEAM_INPUT_SETS_MAX];
    unsigned count;                                  /* sets with at least one action */
    unsigned lost;                                   /* stick/trigger actions gbe cannot drive */
    char lost_name[STEAM_INPUT_LOST_MAX][2*STEAM_INPUT_NAME_MAX]; /* "<set>/<action or source>" (tests only, never logged) */
    int status;                                      /* STEAM_INPUT_R_* (steam_input_load) */
} SteamInputMap;

/* [A-Za-z0-9_-]{1,63}: a set or action name gbe can take as a file name and a key (inline: steamworks_layer uses it
 * without linking this module). */
static inline int steam_input_name_ok(const char *s){
 if(!s||!*s)return 0;size_t n=0;for(;s[n];++n){char c=s[n];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return 0;}return n<STEAM_INPUT_NAME_MAX;
}
/* Policy from the profile's PW_STEAM_INPUT value ("off"/"0", "auto"/"1", "full"/"2"; NULL/other = not set): the value,
 * else the built-in list (No Man's Sky 275850: AUTO), else OFF. */
int steam_input_policy(uint32_t appid,const char *value);
/* The configuration a manifest names for gbe's pad: controller_xboxone, controller_xbox360, controller_ps5,
 * controller_ps4 (first "path" of the first type present), '\' turned into '/'. 0 found, 1 none, -1 malformed. */
int steam_input_config_path(const char *manifest,size_t size,char *out,size_t capacity);
/* controller_mappings VDF -> sets (presets of the action sets only: action layers and mode shifts stay out; Full_Press
 * game_action bindings only). full=0 (AUTO): any lost stick/trigger action empties the map (out->lost says why).
 * 0 ok (out->count may be 0), -1 malformed or over a limit (errno EINVAL / E2BIG / ENOMEM; out->count 0). */
int steam_input_convert(const char *vdf,size_t size,int full,SteamInputMap *out);
/* steam_input_manifest.vdf (any case) below root, breadth before depth per folder, depth <= STEAM_INPUT_DEPTH_MAX,
 * no links, no hidden folders: relative path with '/' into rel. 0 found, 1 none, -1 errno. */
int steam_input_find_manifest(const char *root,char *rel,size_t capacity);
/* The whole chain for a launch: policy OFF -> R_NONE; else find, read (<= STEAM_INPUT_FILE_MAX, no links), resolve the
 * configuration next to the manifest (each part in any case, no "..", no absolute path) and convert. Returns the status
 * (also out->status); out->count sets when R_MAP. One diag line: 5110 + status, value count or lost. */
int steam_input_load(const char *root,int policy,SteamInputMap *out);
#endif
