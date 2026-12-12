/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PHYSX_REDIST_H
#define PS5PCGL_PHYSX_REDIST_H
/* Legacy NVIDIA PhysX System Software (docs/PHYSX.md): games on PhysX 2.x (Unreal Engine 3 era, e.g. Borderlands 2009) ship
 * their own PhysXCore.dll, which imports physxcudart_20.dll — a DLL that only the "PhysX System Software" installer puts
 * into system32. Steam/Windows run that installer from the game's install script; the console cannot start a second
 * process, so the game failed at PhysX init. Before a launch, when the game's PhysXCore.dll needs physxcudart_20.dll and
 * the folder of the game's program lacks it, the two DLLs (physxcudart_20.dll, PhysXDevice.dll) are taken from the
 * installer that ships with the game (WISE .exe or .msi containing an MS Cabinet, LZX/MSZIP/Quantum through libmspack)
 * and written next to the program. physxcudart_20.dll loads nvcuda.dll lazily; without it PhysX runs on the CPU.
 * Nothing is downloaded; nothing is written when not needed; a failure never blocks the launch (diagnostics only). */
#include <stddef.h>

enum { PHYSX_NOT_NEEDED, PHYSX_PRESENT, PHYSX_EXTRACTED, PHYSX_NO_INSTALLER, PHYSX_NOT_IN_INSTALLER, PHYSX_FAILED };
#define PHYSX_SEARCH_DEPTH 3u                 /* folders below the game root searched for the installer */
#define PHYSX_SEARCH_ENTRIES 20000u           /* directory entries looked at in total */
#define PHYSX_INSTALLER_MAX (512ull<<20)      /* larger "installers" are not scanned */
#define PHYSX_CORE_MAX (64u<<20)              /* PhysXCore.dll read to look for the import */
#define PHYSX_CABINETS_MAX 16u                /* MS Cabinet candidates per installer */

typedef struct { int result, error; unsigned files, cabinets, installers; } PhysxReport;

/* game_root: the install root; program_dir: the folder of the game's program (absolute host paths). Returns
 * PHYSX_* (also in report->result); report->files = DLLs written. */
int physx_redist_prepare(const char *game_root, const char *program_dir, PhysxReport *report);
/* Extracts the files of `names` (case-insensitive; a cabinet name "<name>.<suffix>" — MSI file keys — matches too) from
 * the MS Cabinets embedded in `installer` into `out_dir` (atomic: temporary name, fsync, rename; an existing file is kept).
 * Returns the number of names written (bit i of *found = names[i]), -1 on IO errors (errno). Tests use it directly. */
int physx_redist_extract(const char *installer, const char *const *names, unsigned count, const char *out_dir,
                         unsigned *found, unsigned *cabinets);
/* PhysX System Software for a program that loads PhysXLoader.dll (Shadowgrounds: Survivor): AGEIA's loader 2.7 reads the
 * registry value HKLM\Software\Ageia Technologies "PhysXCore Path", adds "\v<major>.<minor>.<bugfix>\" of the SDK the game
 * was built with and loads PhysXCore.dll (and NxCooking.dll) from there; the installer ships one such folder per engine
 * version and the loader. When `program` mentions PhysXLoader.dll and engines_dir has no engine, every 32-bit engine of the
 * installers the game ships goes to engines_dir/v<version>/ (the version from each DLL's own version resource) and the
 * loader next to the program when it lacks one; physx_redist_registry then names engines_dir in the prefix. PHYSX_*;
 * report->files = DLLs written. Never fatal. */
#define PHYSX_ENGINE_CABINETS_MAX 64u        /* cabinets looked at per installer for the engines */
int physx_redist_system(const char *game_root, const char *program_dir, const char *program, const char *engines_dir,
                        PhysxReport *report);
/* The registry fragment naming engines_dir_win ("Z:\\...") as "PhysXCore Path", both registry views. 0, -1 errno. */
int physx_redist_registry_fragment(const char *engines_dir_win, char *out, size_t capacity, size_t *size);
/* The file at path contains `needle` (ASCII, case-insensitive), read up to `limit` bytes: 1 yes, 0 no, -1 error. */
int physx_redist_file_mentions(const char *path, const char *needle, size_t limit);
#endif
