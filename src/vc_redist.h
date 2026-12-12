/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_VC_REDIST_H
#define PS5PCGL_VC_REDIST_H
/* Visual C++ runtime DLLs from the installers a game has (docs/VC_REDIST.md). Steam runs vcredist_x86.exe & co. from the
 * shared "Steamworks Common Redistributables" depots (app 228980, now downloaded with the game: steam_depot_vc_redist) or
 * from the game's own _CommonRedist; the console cannot start a second process, so a DLL that Wine does not provide (MFC:
 * Fahrenheit's FahrenheitSub.exe imports MFC80.DLL) was missing and the game failed with c0000135. Before a launch the
 * imports of the program and of the DLLs beside it are checked; a name that is neither in the program's folder nor a Wine
 * builtin of the program's architecture is looked for in the installers (vcredist*.exe, vc_redist*.exe, vc_red*.msi below the
 * game root): MS Cabinets (libmspack), OLE compound files (MSI, merge modules) and embedded cabinets are opened recursively
 * and a DLL is recognised by its export name and machine, not by MSI file keys. Found DLLs are written next to the program.
 * Nothing is downloaded here; nothing is written when nothing is missing; a failure never blocks the launch. */
#include <stddef.h>
#include <stdint.h>

enum { VC_REDIST_NOT_NEEDED, VC_REDIST_EXTRACTED, VC_REDIST_NO_INSTALLER, VC_REDIST_NOT_IN_INSTALLER, VC_REDIST_FAILED,
       VC_REDIST_UNCHANGED };   /* UNCHANGED: same missing names and installers as the last fruitless search (stamp) */
#define VC_REDIST_NAMES 32u                   /* missing DLL names looked for at once */
#define VC_REDIST_PROGRAM_DLLS 256u           /* DLLs beside the program whose imports count */
#define VC_REDIST_PE_MAX (256ull<<20)         /* larger PE files are not parsed */
#define VC_REDIST_SEARCH_DEPTH 4u             /* folders below the game root searched for installers */
#define VC_REDIST_SEARCH_ENTRIES 20000u
#define VC_REDIST_INSTALLER_MAX (512ull<<20)
#define VC_REDIST_NEST 6u                     /* containers inside containers */
#define VC_REDIST_ITEM_MAX (256ull<<20)       /* one unpacked file */
#define VC_REDIST_ITEM_MIN 4096u              /* smaller files are skipped (no DLL or container) */
#define VC_REDIST_UNPACKED_MAX (1ull<<30)     /* bytes unpacked per launch */
#define VC_REDIST_ITEMS_MAX 20000u            /* files looked at per launch */

typedef struct { int result, error; unsigned missing, files, installers, containers, pooled; } VcRedistReport;

/* game_root: install root; program: the game's program (absolute host path); builtin_dir: Wine's PE builtins of the program's
 * architecture (<runtime>/win/wine/lib/wine/i386-windows or x86_64-windows); work_dir: a private folder for unpacked files and
 * the stamp (created; temporary files removed). Returns VC_REDIST_* (also report->result); report->files = DLLs written. */
int vc_redist_prepare(const char *game_root, const char *program, const char *builtin_dir, const char *work_dir, VcRedistReport *report);
/* M1 (docs/RUNTIME_INTEGRATION_19.md): the same with the shared redistributable pool (redist_pool.h; NULL = none): a name the
 * pool has for the program's architecture is not missing (the profile names the pool as a base layer), and every DLL found
 * in an installer is also added to the pool (report->pooled). */
int vc_redist_prepare_pool(const char *game_root, const char *program, const char *builtin_dir, const char *work_dir, const char *pool,
                           VcRedistReport *report);
/* Unpacks `installer` looking for DLLs whose export name equals names[i] (case-insensitive) and whose machine is `arch`
 * (32/64); writes them to out_dir as names[i] (atomic; an existing file is kept). bit i of *found = names[i] there.
 * Returns DLLs written or -1 (errno). *containers = cabinets and compound files opened. Tests use it directly. */
int vc_redist_extract(const char *installer, const char *const *names, unsigned count, int arch, const char *out_dir,
                      const char *work_dir, uint32_t *found, unsigned *containers);
#endif
