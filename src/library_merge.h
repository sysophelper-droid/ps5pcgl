/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LIBRARY_MERGE_H
#define PS5PCGL_LIBRARY_MERGE_H
/* Aggregated library (item 66, docs/research/DESIGN_H.md section 2, docs/LIBRARY_PROVIDERS.md). Every provider
 * delivers its owned apps as ContractApp records whose ids carry the provider in their top 4 bits (game_id.h).
 * The merged library is one array ascending by that tagged id, so each provider's part is one contiguous range
 * (Steam first, then Epic, GOG, local) and LibraryIndex works on it unchanged. Duplicates are removed only within a
 * provider (same id); the same game on two platforms stays two entries (decision 0a.1). No logging, no names. */
#include "contract.h"
#include "game_id.h"
#include <stdint.h>
#define LIBRARY_PROVIDERS_ALL ((1u<<PROVIDER_COUNT)-1u)
#define LIBRARY_HIDE_FAMILY (1u<<16) /* optional selection flag, outside provider bits */
#define LIBRARY_EPIC_MAX 5000u                   /* Epic entries (hard limit, the parser enforces it too) */
typedef struct {unsigned provider;const ContractApp *apps;uint32_t count;} LibraryPart;
typedef struct {
    uint32_t count;                              /* merged entries */
    uint32_t dropped;                            /* entries over a provider limit or the 20 000 total (explicit, never silent) */
    uint32_t duplicates;                         /* repeated ids within a provider, removed */
    uint32_t counts[6],missing_names,playtime_counts[3];   /* as MetadataSnapshot: per app_type, unnamed, playtime known/zero/missing */
    uint32_t provider_apps[PROVIDER_COUNT];      /* entries per provider */
    uint32_t provider_games[PROVIDER_COUNT];     /* games (app_type 0) per provider: platform tab counts */
    unsigned mask;                               /* bit p: provider p has at least one entry */
} LibraryMergeStats;
/* Entries one provider may contribute: Epic LIBRARY_EPIC_MAX, others CONTRACT_MAX_LIBRARY_GAMES; 0 unknown provider. */
uint32_t library_provider_limit(unsigned provider);
/* Range [*first, *first + n) of provider's entries in a merged (ascending) array; returns n (0: none, *first where
 * they would start). Binary search, no allocation. */
uint32_t library_merge_range(const ContractApp *apps,uint32_t count,unsigned provider,uint32_t *first);
/* Statistics of a merged array (counts per type, per provider, playtime). */
void library_merge_stats(const ContractApp *apps,uint32_t count,LibraryMergeStats *stats);
/* Retain only previous Steam family rows on an inconclusive refresh. Both lists
 * ascending and unique, fresh owns *apps. Returns rows retained or -1. */
int library_retain_family(ContractApp **apps,uint32_t *count,const ContractApp *prior,uint32_t total,int time_ready,const uint32_t *allowed,uint32_t allowed_count);
/* Merges parts (any order, each provider at most once, each part ascending by id with ids of its provider only;
 * equal neighbours are duplicates). Entries over library_provider_limit() and, in provider order, over
 * CONTRACT_MAX_LIBRARY_GAMES in total are dropped (lowest ids kept) and counted in stats->dropped.
 * 0: *out is a new managed array (memory_alloc, at least one record even when empty), *out_count its entries, stats
 * filled (optional). -1 with errno: EINVAL (bad part: unknown/repeated provider, foreign or invalid id, descending
 * order), ENOMEM. *out untouched on failure. */
int library_merge(const LibraryPart *parts,unsigned count,ContractApp **out,uint32_t *out_count,LibraryMergeStats *stats);
#endif
