/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_REDIST_INSTALL_H
#define PS5PCGL_REDIST_INSTALL_H
/* Redistributables a game's install scripts run ("Run Process" entries of installscript*.vdf: PhysX, XNA, Games for
 * Windows Live, a vendor's runtime) installed into the game's prefix WITHOUT running their installers (docs/MSI_PACKAGE.md,
 * PEERS 2026-11-16 item C38; the idea from Playden's redist_install.cpp, reimplemented): the console cannot start a second
 * process, so
 *   - a Windows Installer package (msiexec /i <package>, or the .msi itself) is installed by msi_package.c;
 *   - a setup program that is a WiX Burn bundle gives its MSI packages (burn_bundle.c), each installed the same way;
 *   - another setup program that carries a package as is (WISE and other self-extractors: NVIDIA's PhysX System Software)
 *     gives that package (the first compound file after offset 0 that reads as a package with files);
 *   - installers whose files the runtime or the app already provide are "covered" and skipped (vcredist / vc_redist /
 *     vc_red*.msi / vc_runtime*.msi: vc_redist.c and Wine's builtins; DXSETUP: Wine's d3dx builtins; .NET: the runtime's; xnafx*.msi: Wine
 *     Mono's XNA 4.0 (its real assemblies would go to the GAC, which this installer leaves alone); oalinst: OpenAL Soft);
 *   - PhysX System Software (an entry or package named "physx") only when the game's program imports PhysXLoader.dll and
 *     has none beside it; otherwise it is covered (physx_redist.c's DLLs, a game's own PhysX, PhysX 3+ need none), so a game
 *     that runs today is not given a system PhysX it never had;
 *   - anything else is "not run".
 * Scripts: installscript*.vdf at the top of the game folder and in its redistributable folders (_CommonRedist, Redist,
 * Support, __Installer, __redist, ... up to REDIST_INSTALL_DEPTH folders deep). A game without a script (Epic, GOG, local)
 * still gets the .msi packages of those folders (REDIST_INSTALL_SCAN_FOLDERS); a game with a script gets only what its
 * scripts run, as from Steam. Steam's HasRunKey marker (a DWORD named
 * after the entry under the key the script names, 32-bit view) is written after a package installed, unless the key
 * already has a value of that name (the package wrote it).
 * Stamps in <prefix>/.ps5pcgl-msi/: "<fingerprint>.done" lists the files installed (checked at every launch: a prefix that
 * lost them installs again), ".none" a setup program without a package, ".fail" a package this reader cannot install
 * (EINVAL/ENOENT/EIO; other errors are retried). The fingerprint is the package's path below the game folder, size, time
 * and offset (Burn: + the package id). Nothing is downloaded, nothing logged (no names); a failure never blocks a launch. */
#include <stddef.h>
#include <stdint.h>

#define REDIST_INSTALL_SCRIPTS 16u          /* scripts read */
#define REDIST_INSTALL_SCRIPT_MAX (1024u*1024u)
#define REDIST_INSTALL_ENTRIES 64u          /* Run Process entries of all scripts */
#define REDIST_INSTALL_PACKAGES 32u         /* packages (.msi files) found in folders without a script */
#define REDIST_INSTALL_DEPTH 4u
#define REDIST_INSTALL_SEARCH_ENTRIES 20000u
#define REDIST_INSTALL_EMBEDDED 16u         /* compound-file candidates looked at in one setup program */
#define REDIST_INSTALL_EXE_MAX (512ull<<20) /* larger setup programs are not looked into */
#define REDIST_INSTALL_DIR ".ps5pcgl-msi"   /* in the prefix: stamps and the work folder */
#define REDIST_INSTALL_OFF ".ps5steam/msi-off"   /* in the game folder: the per-game way back (nothing installed) */

enum { REDIST_ACTION_MSI, REDIST_ACTION_EXE, REDIST_ACTION_COVERED, REDIST_ACTION_NOT_RUN };
enum { REDIST_INSTALL_SCAN_FOLDERS=1u };
typedef struct { char name[64],process[512],command[512],has_run_key[256]; } RedistEntry;
typedef struct {
    const char *game_root;        /* host path of the game folder */
    const char *install_dir_win;  /* its Windows path, %INSTALLDIR% of the scripts ("Z:\\data\\...") */
    const char *prefix_dir;       /* the game's Wine prefix */
    const char *builtin32,*builtin64;   /* Wine's PE builtins (i386-windows, x86_64-windows); NULL: not checked */
    unsigned flags;               /* REDIST_INSTALL_* */
    const char *program;          /* host path of the game's program; NULL: PhysX packages are covered */
} RedistInstallOptions;
typedef struct {
    unsigned scripts,entries,packages,installed,already,covered,not_run,failed,files,kept,builtin,registry,skipped;
    int error;                    /* errno of the last failure */
} RedistInstallReport;
/* Installs what the scripts (and the redistributable folders) name. Returns packages installed now (>= 0), -1 errno only
 * for bad arguments; every other failure is counted (report->failed, report->error). */
int redist_install_apply(const RedistInstallOptions *options,RedistInstallReport *report);
/* The Run Process entries of one script's text (only the first process of each; %INSTALLDIR% replaced, entries with another
 * %TOKEN% or non-printable text left out). 0 (*count), -1 EINVAL malformed. */
int redist_install_entries(const char *text,size_t size,const char *install_dir_win,RedistEntry *out,unsigned max,unsigned *count);
/* What is done with an entry (REDIST_ACTION_*); for MSI and EXE, relative = the file below the game folder ('/'). */
int redist_install_classify(const RedistEntry *entry,const char *install_dir_win,char *relative,size_t capacity);
#endif
