/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_SCRIPT_H
#define PS5PCGL_GOG_SCRIPT_H
/* GOG install scripts (goggame-<product>.script beside goggame-<product>.info; docs/GOG_LAUNCH.md "Skrypt instalacyjny"):
 * GOG Galaxy's script interpreter runs their "install" actions on Windows, and many games need what they leave - Call of
 * Juarez's HKLM\Software\Techland\CallOfJuarez (SerialNumber, DestinationDir, WriteDir; the game ends itself without
 * them), Gunslinger's {localappdata}/Techland/COJGunslinger/out/save (an uncaught std::filesystem error otherwise). Taken at
 * every GOG start (the prefix may be new), without running anything:
 *   setRegistry  HKEY_LOCAL_MACHINE / HKEY_CURRENT_USER keys and values: valueType "string" (default), "expandString",
 *                "dword" (number or decimal / 0x text); a key alone without valueName; "deleteSubkeys" is not followed
 *                (the values are written over what is there). HKLM\Software keys go to both registry views like the
 *                interpreter's (a 32-bit program on 64-bit Windows: Software\Wow6432Node) - fragment text merged into
 *                system.reg; HKCU values for runtime_prefix_reg_set("user.reg").
 *   supportData  a folder (arguments.type "folder" and no source) under {app} or a user folder of the prefix.
 * Placeholders: {app} (the game folder), {userdocs} {documents} {localappdata} {localappdatalow} {userappdata} {appdata}
 * {savedgames} {userprofile} {commonappdata} {allusersappdata}; an action with any other placeholder is skipped, as are
 * files copied from {supportDir}, other value types, keys or names outside printable ASCII. Actions whose "languages"
 * list neither "*" / "Neutral" nor the installed language are not used. Other actions (Execute, savePath, shortcuts) are
 * not run. One value of a name per key: the later action (later script) wins. Values may hold product keys: nothing of a
 * script reaches logs or diagnostics, only the counts of GogScriptReport. */
#include <stddef.h>
#include <stdint.h>
#include "runtime_prospero.h"

#define GOG_SCRIPT_MAX (256u*1024u)        /* bytes of one script read */
#define GOG_SCRIPT_FILES 8u                /* scripts read: the base product's, then installed DLC's */
#define GOG_SCRIPT_ACTIONS 1024u           /* actions looked at in all scripts */
#define GOG_SCRIPT_VALUES 256u             /* registry entries (values and bare keys) kept */
#define GOG_SCRIPT_FOLDERS 32u             /* folders made */
#define GOG_SCRIPT_DEPTH 16u               /* path components of a folder below its base */
#define GOG_SCRIPT_FRAGMENT (128u*1024u)   /* HKLM fragment text */
#define GOG_SCRIPT_USER "prospero"         /* the prefix's user (C:\users\prospero) */

typedef struct {unsigned scripts,actions,values,user_values,folders,skipped,unsupported;} GogScriptReport;
enum {GOG_SCRIPT_BASE_APP=0,GOG_SCRIPT_BASE_DRIVE_C=1};
typedef struct {uint8_t base;const char *rel;} GogScriptFolder;   /* rel: '/' separated, below the base, never empty */
typedef struct {
    char *fragment;size_t fragment_size;          /* HKLM sections (Wine's system.reg text, no header); "" when none */
    RuntimeRegValue user[GOG_SCRIPT_VALUES];unsigned user_count;   /* HKCU, key spelled as user.reg spells it */
    GogScriptFolder folders[GOG_SCRIPT_FOLDERS];unsigned folder_count;
    char *arena;size_t arena_used;
} GogScriptPlan;

/* The plan of count script texts (in order) for the installed language (BCP-47 "pl-PL", primary subtag or "" = only
 * language-neutral actions) and app_windows, the game folder as Wine sees it ("Z:\..."). 0 (an empty plan when there is
 * nothing to do), -1 errno (EINVAL bad arguments, ENOMEM, E2BIG over a limit). Malformed JSON of a script: that script is
 * skipped (report->skipped). gog_script_plan_free releases (also after a failure). */
int gog_script_plan(const char *const *texts,const size_t *sizes,unsigned count,const char *language,const char *app_windows,
                    GogScriptPlan *plan,GogScriptReport *report);
void gog_script_plan_free(GogScriptPlan *plan);
/* Reads goggame-<product>.script at the top of game_dir for each of products (base first; at most GOG_SCRIPT_FILES, no
 * links, missing ones skipped) and plans them. 0 planned, 1 no script, -1 errno. */
int gog_script_load(const char *game_dir,const uint64_t *products,unsigned count,const char *language,const char *app_windows,
                    GogScriptPlan *plan,GogScriptReport *report);
/* The plan's folders (under game_dir or <prefix_dir>/drive_c, existing names matched ignoring case, never through a link)
 * and HKCU values (runtime_prefix_reg_set). 0 done, -1 errno of the first failure (the rest is still tried); *made
 * counts folders made. */
int gog_script_apply(const GogScriptPlan *plan,const char *game_dir,const char *prefix_dir,unsigned *made);
#endif
