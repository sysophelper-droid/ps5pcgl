/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_REMEDY_GAMES_H
#define PS5PCGL_REMEDY_GAMES_H

/* CONTROL Resonant (#14) and Alan Wake 2 (#12), both on Remedy's Northlight engine (runtime .44, docs/RUNTIME_44.md). They draw
 * the world with indirect commands the runtime's VKD3D-Proton leaves out on the PS5 and map more sparse textures than a title has
 * page tables for, so the runtime carries a second x64 d3d12core.dll and a second Vulkan driver for these two games only:
 *   <runtime>/remedy/d3d12core.dll                            copied into the game's own prefix (d3d12_core)
 *   <runtime>/win/wine/lib/wine/x86_64-unix/libvulkan-remedy.prx   chosen by PW_VK_DRIVER=remedy (fork 0161)
 * A runtime without them gets no part of the recipe. */
#define REMEDY_CORE "remedy/d3d12core.dll"
#define REMEDY_DRIVER "win/wine/lib/wine/x86_64-unix/libvulkan-remedy.prx"
/* The .46 DEATHLOOP pair uses the same ownership marker. A prefix has only one system32 core. */
#define DEATHLOOP_CORE "deathloop/d3d12core.dll"
#define DEATHLOOP_DRIVER "win/wine/lib/wine/x86_64-unix/libvulkan-deathloop.prx"
#define DEATHLOOP_TIER "VKD3D_DEATHLOOP_TIER2"
#define REMEDY_MARKER ".ps5pcgl-remedy"   /* in the prefix's drive_c/windows: SHA-256 of the copy this module wrote */
#define REMEDY_CORE_MAX (16u<<20)
typedef struct {
    const char *program;    /* start file name (any case) */
    const char *core,*driver;
    const char *settings;   /* renderer.ini's folder in the prefix */
    const char *renderer;   /* renderer.ini of a first start: the settings the game was played with on the console */
} D3d12Game;
/* the game of a start file (a path or a name), NULL: another program */
const D3d12Game *d3d12_game(const char *executable);
/* 1: the runtime has both files, 0: not */
int d3d12_ready(const D3d12Game *game,const char *runtime_dir);
/* renderer.ini when the prefix has none (in any letter case): 1 written, 0 there already, -1 errno */
int remedy_settings(const D3d12Game *g,const char *prefix);
/* game: the runtime's d3d12core.dll over the template's one or over an older copy of ours; NULL: a copy of ours goes back
 * to the template's file (a thin prefix just loses it). A file of another origin is never touched.
 * 1 changed, 0 nothing to do, 2 foreign file, -1 errno. */
int d3d12_core(const char *runtime_dir,const char *template_dir,const char *prefix,int thin,const D3d12Game *game);
#endif
