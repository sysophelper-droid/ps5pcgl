/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_D3DX_NATIVE_H
#define PS5PCGL_D3DX_NATIVE_H
/* Native D3DX (docs/D3DX_NATIVE.md): Microsoft's d3dx9_NN / d3dx10_NN / d3dx11_NN / d3dcompiler_NN for a game whose shaders
 * Wine's built-in D3DX does not compile (Call of Juarez: only the HUD is drawn; Bound in Blood: a garbage shader profile and a
 * crash in engine_x86.dll). Nothing of Microsoft's is shipped or downloaded: the DLLs come out of the DirectX redistributable
 * cabinets ("Feb2006_d3dx9_29_x86.cab") that owned games carry (Bound in Blood's DirectX\, Gunslinger's
 * Support\DirectX\Jun2010\, Steam's _CommonRedist\DirectX\...), searched in the game's folder and its sibling game folders,
 * kept in a cache (<prospero>/redist/d3dx/{syswow64,system32}) and copied into the prefix's system folder of the game's
 * bitness; the caller then sets "<name>=n". Names placed in a prefix are listed in <prefix>/.ps5steam-d3dx, and a later
 * sync removes those no longer wanted (a native DLL in system32 would win even without an override). No game names or
 * paths reach diagnostics: only D3dxNativeReport's counts. */
#include <stddef.h>
#include <stdint.h>

#define D3DX_NATIVE_MAX 8u                 /* DLL names of one game */
#define D3DX_NATIVE_NAME 24u               /* "d3dcompiler_43" + room */
#define D3DX_NATIVE_SCAN_FILES 64u         /* .exe / .dll beside the start file read for imports */
#define D3DX_NATIVE_DLL_MAX (32u<<20)      /* bytes of a DLL taken out of a cabinet */
#define D3DX_NATIVE_DEPTH 4u               /* folders below a game folder searched for cabinets */
#define D3DX_NATIVE_GAMES 512u             /* sibling game folders searched */
#define D3DX_NATIVE_DIRS 4096u             /* folders listed in one search, all roots together */
#define D3DX_NATIVE_MARKER ".ps5steam-d3dx"

typedef struct {char names[D3DX_NATIVE_MAX][D3DX_NATIVE_NAME];unsigned count;int arch;} D3dxNativeSet;   /* arch 32 / 64 */
typedef struct {unsigned wanted,cached,extracted,copied,present,missing,removed;} D3dxNativeReport;

/* "D3DX9_29.dll" / "d3dx9_29" -> "d3dx9_29" when it is one of ours: d3dx9_24..43, d3dx10 and d3dx10_33..43, d3dx11_42/43,
 * d3dcompiler_33..43 (Wine's d3dcompiler_46/47 and d3dx9 below 24 are not in any redistributable). 0, or -1. */
int d3dx_native_name(const char *dll,char out[D3DX_NATIVE_NAME]);
/* Adds name (d3dx_native_name form) and what it loads itself: d3dcompiler_NN for d3dx9/10/11_NN with NN >= 40. 0, -1 full
 * or not ours. A name already there is not added twice. */
int d3dx_native_add(D3dxNativeSet *set,const char *name);
/* The D3DX imports (regular and delay-load) of the .exe and .dll files in dir (not below; at most D3DX_NATIVE_SCAN_FILES,
 * no links) whose machine matches set->arch, added to set. Returns how many files were read, -1 errno. */
int d3dx_native_imports(const char *dir,D3dxNativeSet *set);
/* Makes the prefix hold exactly the native DLLs of set (prefix_dir/drive_c/windows/syswow64 for 32, system32 for 64): each from
 * cache_root/<folder>/<name>.dll, else taken out of a "*_<name>_x86.cab" ("_x64" for 64) found under roots (each a game
 * folder, searched D3DX_NATIVE_DEPTH deep through folders named like redistributables) or under the game folders inside
 * sibling_roots (folders of game folders), checked as a PE DLL of that machine and cached; names of the marker not in set
 * are removed. present (bit i = set->names[i]) tells which are in the prefix now - the ones to override "n". 0, -1 errno of
 * the first failure (the others are still done). */
int d3dx_native_sync(const char *cache_root,const char *const *roots,unsigned root_count,const char *const *sibling_roots,
                     unsigned sibling_count,const char *prefix_dir,const D3dxNativeSet *set,uint32_t *present,D3dxNativeReport *report);
#endif
