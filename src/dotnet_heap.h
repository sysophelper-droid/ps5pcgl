/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_DOTNET_HEAP_H
#define PS5PCGL_DOTNET_HEAP_H
/* .NET 7 and later reserve 256 GiB of address space for the garbage collector's regions at start, which the console
 * refuses ("GC heap initialization failed": Slay the Spire 2, from Playden's dotnet_heap.cpp). A hard heap limit shrinks
 * that reservation. Games that ship their own CoreCLR (coreclr.dll beside a *.runtimeconfig.json, as Godot .NET exports
 * do; the game root and its first-level folders) get "System.GC.HeapHardLimit" written into the runtimeconfig's
 * configProperties unless they set one themselves. Only the plain layout the .NET SDK writes is changed (one
 * "runtimeOptions", at most one "configProperties"); links are never followed; the game must not run.
 * docs/GAME_LAUNCH.md (step 5b). */
#include <stddef.h>
#include <stdint.h>

#define DOTNET_HEAP_HARD_LIMIT (2ull<<30)
#define DOTNET_HEAP_CONFIG_MAX (64u*1024u)
#define DOTNET_HEAP_FOLDERS 256u

typedef struct { unsigned found, changed, refused; int error; } DotnetHeapReport;

/* found = runtimeconfig files beside a coreclr.dll, changed = given the limit now, refused = a layout left alone.
 * Returns 0, or -1 with report->error = errno of a write that failed. */
int dotnet_heap_limit(const char *game_root, DotnetHeapReport *report);
/* The text with the limit added: 1 changed (*out managed, memory_free), 0 already set, -1 a layout left alone. Tests. */
int dotnet_heap_with_limit(const char *text, size_t size, char **out, size_t *out_size);
#endif
