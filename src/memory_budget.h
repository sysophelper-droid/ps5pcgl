/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_MEMORY_BUDGET_H
#define PS5PCGL_MEMORY_BUDGET_H
#include <stddef.h>
#include <stdint.h>
/* Managed budget (docs/research/CODEBASE_MAP.md section 5): chosen once at start-up by
 * memory_budget_probe from the title's free flexible memory (the pool anonymous mmap and
 * libc draw from), between APP_MEMORY_LIMIT_MIN (the former fixed MVP cap) and
 * APP_MEMORY_LIMIT_MAX. PS5 builds start at MIN until probed; host builds and tests run with
 * APP_MEMORY_LIMIT_MAX unless they set it. */
#define APP_MEMORY_LIMIT_MIN (64u*1024u*1024u)
#define APP_MEMORY_LIMIT_MAX (512u*1024u*1024u)
/* Flexible memory left to everything outside the budget (libc heap: mbedTLS, cJSON,
 * settings; thread stacks; SDK modules) before the fraction below is taken. */
#define APP_MEMORY_RESERVE (160u*1024u*1024u)
#define APP_MEMORY_FRACTION_NUM 3u
#define APP_MEMORY_FRACTION_DEN 4u
#define APP_MEMORY_LIMIT memory_limit()
/* ui.renderer result codes of the start-up choice (error = MiB, -1 = query failed). */
/* 23: large blocks from direct memory (error = the flexible-memory share in MiB; 0 = direct memory not used). */
enum {MEMORY_DIAG_BUDGET=20,MEMORY_DIAG_AVAILABLE=21,MEMORY_DIAG_CONFIGURED=22,MEMORY_DIAG_DIRECT=23};
typedef struct {uint64_t budget,available,configured;int queried;} MemoryProbe;
size_t memory_limit(void);
/* Sets the budget (clamped to MIN..MAX, rounded down to 16 MiB; never below what is in use).
 * Returns the limit in force. Meant for start-up and tests. */
size_t memory_set_limit(size_t bytes);
/* Direct-memory backend (memory_budget_probe on the native app; tests): blocks >= 64 KiB come from direct memory
 * while enabled; the libc heap and anonymous mappings stay under the flexible limit (0 = unlimited, the default). */
void memory_set_flexible_limit(size_t bytes);
void memory_direct_enable(int on);
size_t memory_flexible_current(void);
/* Pure rule: (available - APP_MEMORY_RESERVE) * 3/4 rounded down to 16 MiB, clamped to
 * MIN..MAX; available 0 (query failed) gives MIN. */
size_t memory_budget_choose(uint64_t available);
/* Native app: sceKernelAvailableFlexibleMemorySize / sceKernelConfiguredFlexibleMemorySize,
 * memory_budget_choose, memory_set_limit, ui.renderer 20/21/22. Other PS5 flavours: MIN.
 * out may be NULL. Returns the budget in force. */
size_t memory_budget_probe(MemoryProbe *out);
/* Speed caches grow with the budget: base + (limit - APP_MEMORY_LIMIT_MIN) * num / den, at most cap
 * (docs/GAME_COVERS.md "Pamięć"): with the minimum budget every cache keeps its former MVP size. */
static inline size_t memory_share(size_t base,unsigned num,unsigned den,size_t cap){
 size_t l=memory_limit(),extra=l>APP_MEMORY_LIMIT_MIN?l-APP_MEMORY_LIMIT_MIN:0,v=base+extra/den*num;return v>cap?cap:v;
}
typedef struct {uint64_t current,peak,allocations,rejections;} MemoryStats;
typedef struct {uint64_t mapped_current,mapped_peak,map_failures,heap_failures;} MemoryBackendStats;
/* Application-managed buffers, including aligned headers and mapped pages.
 * Excludes SDK/TLS/runtime internals and fixed VideoOut direct memory. */
void *memory_alloc(size_t size);
void *memory_calloc(size_t count,size_t size);
void *memory_realloc(void *pointer,size_t size);
void memory_free(void *pointer);
void memory_stats(MemoryStats *out);
void memory_backend_stats(MemoryBackendStats *out);
#endif
