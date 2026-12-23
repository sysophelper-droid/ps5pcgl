/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_DXVK_SELECT_H
#define PS5PCGL_DXVK_SELECT_H

/* C37 (docs/NIGHT_PLAN_2026-11-16_BC.md, capability dxvk3, bit 31): DXVK 3.1.1 for one game. Every prefix gets DXVK
 * 2.6.2-prospero3 from the template (drive_c/windows/system32 for x64, syswow64 for x86, Wine loads them as native); a runtime
 * with dxvk3 also carries DXVK 3.1.1 beside the title, <runtime>/dxvk3/{x64,x86}/{d3d8,d3d9,d3d10core,d3d11,dxgi}.dll.
 * dxvk_select_apply puts the set the game's profile asks for into its prefix, at every start (idempotent):
 *  - DXVK_SELECT_3: each of the ten files the prefix has as the template's (or lacks: a thin prefix serves them from its base
 *    layer) is replaced by the runtime's 3.1.1 one, written atomically (temporary name, fsync, rename), 0666;
 *  - DXVK_SELECT_DEFAULT: each file the prefix has as the runtime's 3.1.1 one goes back: a thin prefix removes its copy (the
 *    base layer serves the template's again), a thick one gets the template's file back.
 * A file that is neither the template's nor the 3.1.1 one (a game's or a tool's own d3d9.dll in system32) is never touched,
 * and then nothing is changed at all: the five DLLs of one architecture must come from one DXVK (3.x's dxgi with 2.6.2's d3d11
 * fails). Files are compared by size and content, at most DXVK_SELECT_FILE_MAX bytes each. DXVK_SELECT_MARKER records the
 * 3.x files written (size and FNV-1a 64 digest), before the first copy: a copy of ours that the runtime no longer carries (an
 * update to another dxvk3 build, or a rollback to a runtime without dxvk3) is still ours to replace or take away - a thin
 * prefix's own copies would otherwise keep winning over the base layer, or stop every later change as foreign. Without a
 * marker DXVK_SELECT_DEFAULT returns 0 at once and reads nothing: a game that never asked for DXVK 3 is left exactly as the
 * runtime made its prefix. Call it at every start of a DXVK game, whatever the runtime (want DXVK_SELECT_3 only with the
 * capability and the profile asking for it). O10 (partly): every file is still read and compared at every start, but a marker
 * whose bytes would not change is not written again - a start that changes nothing writes nothing. */
#define DXVK_SELECT_FILE_MAX (64u<<20)
#define DXVK_SELECT_DIR "dxvk3"           /* below the runtime folder */
#define DXVK_SELECT_MARKER ".ps5pcgl-dxvk3" /* in the prefix's drive_c/windows: the 3.1.1 files written (names, sizes) */
/* Optional x64 BeamNG variant of the template D3D11 only. The existing
 * marker records this copy too, so selecting DXVK 3 or rolling back to
 * a runtime without the file uses the usual ownership checks. */
#define DXVK_BEAM_DIR "beamng-dxvk"
enum {DXVK_SELECT_DEFAULT=0,DXVK_SELECT_BEAMNG=154,DXVK_SELECT_3=3};
typedef struct {unsigned copied,removed,kept,foreign;} DxvkSelectReport;
/* runtime_dir: the title folder (holds dxvk3/); template_dir: the runtime version's prefix template (holds drive_c/windows);
 * prefix: the game's prefix; thin: 1 for a thin prefix (base layers). 0 done (report filled), 1 nothing changed because of a
 * foreign file (report.foreign > 0), -1 errno (ENOENT: a source file is missing - nothing written; EFBIG; I/O errors). */
int dxvk_select_apply(const char *runtime_dir,const char *template_dir,const char *prefix,int thin,int want,DxvkSelectReport *report);
#endif
