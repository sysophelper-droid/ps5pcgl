/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_LAUNCH_H
#define PS5PCGL_GOG_LAUNCH_H
/* GOG launch facts (docs/GOG_LAUNCH.md, GOG_DESIGN §4): the per-install file ".ps5steam/gog-game.bin" (GogInstallInfo:
 * what the installer found in goggame-<id>.info - the primary FileTask's exe, workingDir and arguments - plus the build,
 * the game client id for Cloud, the language and the installed DLC), the argument checks and the command line of the
 * Prospero profile, and the registry fragment for games whose installer script (scriptInterpreter) writes GOG keys.
 * No network, no JSON, no logging: linked by the launch pipeline. clientId and product ids are secrets for diagnostics. */
#include <stddef.h>
#include <stdint.h>
#define GOG_INSTALL_INFO "gog-game.bin"          /* in <game>/.ps5steam */
#define GOG_INFO_PATH 260                        /* launch exe / working dir (install-relative, '/' separated) */
#define GOG_INFO_ARGS 256                        /* task arguments */
#define GOG_INFO_TEXT 128                        /* client id, install directory */
#define GOG_INFO_DLC 32u
#define GOG_LAUNCH_WORDS_MAX 31u                 /* = EPIC_LAUNCH_WORDS_MAX (pw_wine_launch_split) */
#define GOG_LAUNCH_LINE_MAX 512                  /* = PROSPERO_ARGUMENTS_MAX */
#define GOG_REG_FRAGMENT_MAX 16384u
enum {GOG_INFO_SCRIPT=1u<<0 /* meta scriptInterpreter */,GOG_INFO_TASK=1u<<1 /* launch_exe from playTasks */,
      GOG_INFO_DOSBOX=1u<<2 /* the task runs a dependency (DOSBox/ScummVM) in the game folder */,GOG_INFO_DEPENDENCIES=1u<<3 /* dependency package installed */,
      GOG_INFO_GALAXY=1u<<4 /* the game ships Galaxy(64).dll: GOG Galaxy SDK (GOG_DESIGN 4.3, details screen) */};
typedef struct {
    uint32_t id,flags;
    uint64_t product;                            /* base product id */
    char build_id[24],version_name[64],client_id[GOG_INFO_TEXT],language[16],install_dir[GOG_INFO_TEXT];
    char launch_exe[GOG_INFO_PATH],working_dir[GOG_INFO_PATH],arguments[GOG_INFO_ARGS];
    uint64_t dlc[GOG_INFO_DLC];unsigned dlc_count;   /* installed DLC products */
} GogInstallInfo;
/* Atomic replace (tmp, fsync, rename). 0 or -1 errno (EINVAL bad record). */
int gog_install_info_save(const char *game_dir,const GogInstallInfo *info);
/* 0 loaded, 1 absent, -1 errno (EBADMSG damaged). */
int gog_install_info_load(const char *game_dir,GogInstallInfo *out);
/* 1: printable ASCII, no control characters, balanced double quotes, < capacity (arguments, exe, working dir). */
int gog_launch_text_ok(const char *s,size_t capacity);
/* Words as the runtime splits them (space/tab, double quotes group). */
unsigned gog_launch_count_words(const char *s);
/* "<task arguments> <profile arguments>" (trimmed, either may be empty) into out[GOG_LAUNCH_LINE_MAX+1]; arguments go to
 * Wine unchanged ('\' kept). 0, or -1 (over GOG_LAUNCH_LINE_MAX bytes or GOG_LAUNCH_WORDS_MAX words; out ""). */
int gog_launch_line(const char *task_args,const char *profile_args,char out[GOG_LAUNCH_LINE_MAX+1]);
/* Wine registry fragment (runtime_prefix_registry text: HKLM-relative sections) with the GOG Galaxy keys of the game:
 * Software\GOG.com\Games\<product> and Software\Wow6432Node\GOG.com\Games\<product>; values path, exe, workingDir,
 * launchCommand, language, lang_code, gameID, productID, buildId, gameName, ver (names UNVERIFIED: GOG_DESIGN §4.4).
 * game_windows: the game folder as Wine sees it ("Z:\...", runtime_windows_path). now: the section time stamp.
 * Length, or -1 (EINVAL non-ASCII / unsafe text, ENAMETOOLONG). */
int gog_registry_fragment(const GogInstallInfo *info,const char *game_windows,int64_t now,char *out,size_t capacity);
/* Stamp of the fragment in the prefix ("gog<local number>", [a-z0-9] <= 16). */
int gog_registry_stamp(uint32_t id,char out[17]);
/* BCP-47 language of the Steam API name chosen in the profile ("polish" -> "pl-PL"); NULL/unknown -> "en-US". */
const char *gog_language_code(const char *steam_language);
#endif
