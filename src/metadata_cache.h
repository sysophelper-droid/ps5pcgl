/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_METADATA_CACHE_H
#define PS5PCGL_METADATA_CACHE_H
#include "contract.h"
typedef struct {
    ContractApp *apps;
    uint32_t count,packages,counts[6],missing_names;
    int show_playtime,playtime_ready;
    uint32_t playtime_counts[3];
    uint64_t synchronized_at,playtime_sync,updated_at;
    int family_unavailable; /* native refresh only: retain prior family rows of this account */
    uint32_t family_allowed_count;
    uint32_t *family_allowed; /* optional after a successful service reply but failed PICS, never serialized */
} MetadataSnapshot;
/* Private, bounded, versioned cache. No credentials are stored. A successful
 * load owns apps; the caller releases it with metadata_cache_release. Failure leaves the destination intact.
 * 0 loaded/saved, 1 absent, 2 different account/service/pairing, -1 invalid/IO. */
int metadata_cache_load(const char *directory,const char *owner,const char *binding,MetadataSnapshot *out);
int metadata_cache_save(const char *directory,const char *owner,const char *binding,const MetadataSnapshot *snapshot);
int metadata_cache_clear(const char *directory);
/* Item 66: the same per provider (PROVIDER_* of game_id.h). Steam = the functions above (metadata.bin, owner =
 * SteamID digits); others metadata-<key>.bin, owner Epic 32 lowercase hex / GOG 1..20 digits / local "local", every
 * app id tagged with the provider. Clearing one provider never touches another's file. */
int metadata_cache_load_provider(const char *directory,unsigned provider,const char *owner,const char *binding,MetadataSnapshot *out);
int metadata_cache_save_provider(const char *directory,unsigned provider,const char *owner,const char *binding,const MetadataSnapshot *snapshot);
int metadata_cache_clear_provider(const char *directory,unsigned provider);
void metadata_cache_release(MetadataSnapshot *snapshot);
/* "Wyczyść cache": every provider's metadata file (and its staging file); the titles file below stays. 0 or -1 (the
 * rest is still tried). */
int metadata_cache_clear_all(const char *directory);
/* Titles of installed games, kept across sign-outs (docs/LIBRARY_PROVIDERS.md "Tytuły zainstalowanych gier"):
 * titles.bin holds records of any provider (appid, app_type, name; playtime and source not kept), strictly ascending,
 * valid game ids, non-empty UTF-8 names, at most METADATA_TITLES_MAX. No account binding (installed games are on the
 * console's disks anyway); never logged. load: 0 (*apps managed, caller frees; count may be 0), 1 absent, -1 invalid/IO.
 * save: count 0 removes the file. Neither touches the metadata files. */
#define METADATA_TITLES_MAX 1024u
int metadata_titles_load(const char *directory,ContractApp **apps,uint32_t *count);
int metadata_titles_save(const char *directory,const ContractApp *apps,uint32_t count);
#endif
