/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_INSTALL_SCRIPT_H
#define PS5PCGL_INSTALL_SCRIPT_H
/* A Steam install script (installscript*.vdf at the top of the game folder): Steam applies its "Registry" section on a
 * game's first start, and some games look for those keys (Fallout: New Vegas's launcher offers only "Install" without
 * HKLM\SOFTWARE\Bethesda Softworks\FalloutNV "Installed Path"; from Playden's install_script.cpp). The keys go into the
 * prefix's system.reg as a fragment merged by runtime_prefix_registry (stamp "installscript": the same scripts once).
 * HKEY_LOCAL_MACHINE\Software keys go to both registry views (Steam, a 32-bit program, writes them where 32-bit and 64-bit
 * games find them); "string" and "dword" values only; %INSTALLDIR% is the game folder's Windows path; a value with another
 * %TOKEN% or a byte outside printable ASCII, keys under other roots (HKCU included) are skipped. Run Process entries
 * (redistributable installers) are not run here (vc_redist.c, physx_redist.c). docs/GAME_LAUNCH.md step 7. */
#include <stddef.h>

#define INSTALL_SCRIPT_MAX (1024u*1024u)    /* bytes of one script read */
#define INSTALL_SCRIPT_VALUES 256u          /* values taken from all scripts */
#define INSTALL_SCRIPT_FRAGMENT (256u*1024u)
#define INSTALL_SCRIPT_FILES 4u             /* scripts read (the first in file-name order) */
#define INSTALL_SCRIPT_NAMES 64u            /* installscript*.vdf names considered */
#define INSTALL_SCRIPT_BLOCKS 1024u         /* value blocks ("string", "dword", ...) of all scripts */

typedef struct { unsigned scripts, values, skipped; } InstallScriptReport;

/* The registry fragment (Wine's system.reg text, relative to HKLM) of the scripts' text; install_dir_win e.g.
 * "Z:\\data\\...\\steam-22380". 0 ok (*size 0 when there is nothing to write), -1 errno (EINVAL malformed, E2BIG over the
 * limits). report counts values written and skipped.
 * Language subkeys ("string" { "english" { "Language" "English" } "polish" { ... } }, Far Cry 3): only the subkey of language
 * (the game language, a Steam API name; NULL/"" = "english") is used, else the "english" one; other languages are unused.
 * A registry key holds one value of a name (any case): of several (duplicate keys or values, a "string" and a "dword" of
 * one name, several scripts) the fragment has one - the later script's, within a script a language's over the plain one,
 * else the later one in the text. Deterministic for the same texts and order. */
int install_script_fragment_language(const char *const *texts,const size_t *sizes,unsigned count,const char *install_dir_win,
                                     const char *language,char *out,size_t capacity,size_t *size,InstallScriptReport *report);
/* install_script_fragment_language with "english". */
int install_script_fragment(const char *const *texts,const size_t *sizes,unsigned count,const char *install_dir_win,
                            char *out,size_t capacity,size_t *size,InstallScriptReport *report);
/* Reads the installscript*.vdf files at the top of game_root (the first INSTALL_SCRIPT_FILES in file-name order, no links),
 * writes the fragment of language (install_script_fragment_language) beside the prefix's hives and merges it
 * (runtime_prefix_registry; another language changes the fragment, which is merged again). 0 merged, 1 nothing to do or
 * already merged, -1 errno. */
int install_script_apply_language(const char *game_root,const char *install_dir_win,const char *language,const char *prefix_dir,InstallScriptReport *report);
/* install_script_apply_language with "english". */
int install_script_apply(const char *game_root,const char *install_dir_win,const char *prefix_dir,InstallScriptReport *report);
#endif
