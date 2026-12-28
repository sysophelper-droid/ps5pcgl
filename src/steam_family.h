/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_FAMILY_H
#define PS5PCGL_STEAM_FAMILY_H
#include "steam_native.h"
#include "steam_artwork.h"
/* Merge into the sorted personal snapshot. A NULL artwork pointer skips a broken stream. */
int steam_family_sync(SteamNative *,MetadataSnapshot *,SteamArtwork **,const uint32_t *personal);
int steam_family_refresh(SteamNative *);
#endif
