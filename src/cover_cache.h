/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_COVER_CACHE_H
#define PS5PCGL_COVER_CACHE_H
#include <stdint.h>
#include "cover_image.h"
#define COVER_DISK_SLOTS 1024       /* 180x270 thumbnails per provider, 194 496 B each (~190 MiB) */
#define COVER_DISK_SLOTS_V1 256     /* earlier builds: their index is read and widened on the next save */
#define COVER_LARGE_DISK_SLOTS 24   /* 420x630 masters (details + carousel), 1 058 496 B each */
#define COVER_HERO_DISK_SLOTS 8     /* 960x310 hero backgrounds, 1 190 496 B each */
/* Verified decoded pixels only, no credentials, fixed quota per provider and kind (LRU). Public images: since
 * 2026-10-28 (docs/GAME_COVERS.md "Okładki na dysku") they stay across sign-outs and account changes - loads take no
 * account (owner is ignored, may be NULL), entries never expire; a save still needs the provider's account (owner
 * checked, plus the authorized callback) so only artwork of a known library is written.
 * 0 hit/saved, 1 absent/invalid, -1 IO/unsafe. Worker threads only (several may run at once: one lock file). */
int cover_cache_load(const char *directory,const char *owner,uint32_t appid,uint32_t pixels[COVER_PIXELS]);
int cover_cache_save(const char *directory,const char *owner,uint32_t appid,const uint32_t pixels[COVER_PIXELS]);
/* Recheck authorization while holding the disk-cache lock to fence logout. */
int cover_cache_save_if(const char *directory,const char *owner,uint32_t appid,const uint32_t pixels[COVER_PIXELS],int (*authorized)(const char *,uint32_t));
/* Same per kind: COVER_KIND_THUMB (the cache above), COVER_KIND_DETAIL (420x630 master) or
 * COVER_KIND_HERO (960x310); every kind has its own index, slots and quota (LRU). pixels holds
 * cover_kind_size() pixels. Other kinds: -1. */
int cover_cache_load_kind(const char *directory,const char *owner,uint32_t appid,int kind,uint32_t *pixels);
int cover_cache_save_kind_if(const char *directory,const char *owner,uint32_t appid,int kind,const uint32_t *pixels,
                             int (*authorized)(const char *,uint32_t));
/* Drops appid's entry of one kind for owner (a newer image could not be stored over it). 0 (also when absent) or -1. */
int cover_cache_forget_kind(const char *directory,const char *owner,uint32_t appid,int kind);
/* Item 66: every function picks the files of the provider in appid's top bits (game_id.h); owner is that provider's
 * account key (Steam 17-digit SteamID, Epic 32 lowercase hex, GOG digits, local "local"). */
/* "Wyczyść cache" of one provider: removes its caches (thumbnails, masters, heroes) and their crash staging files; the
 * other providers' covers stay. Sign-outs no longer call it. -1 unknown provider/IO. */
int cover_cache_clear_provider(const char *directory,unsigned provider);
/* cover_cache_clear_provider(directory, PROVIDER_STEAM). */
int cover_cache_clear(const char *directory);
/* Every provider ("Wyczyść cache"); cover choices (cover-choices.bin) are not touched. 0 or -1 (the rest is still tried). */
int cover_cache_clear_all(const char *directory);
/* Ids stored for provider's kind, ascending, at most capacity (which ones when there are more is unspecified; "Pobierz wszystkie okładki" skips them); index only, the
 * image files are not verified. 0 (also when there is no index) or -1. */
int cover_cache_list(const char *directory,unsigned provider,int kind,uint32_t *ids,unsigned capacity,unsigned *count);
#endif
