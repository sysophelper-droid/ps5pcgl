/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_ARTWORK_H
#define PS5PCGL_STEAM_ARTWORK_H
#include <stdint.h>
#include <stddef.h>
typedef struct {uint32_t appid;char path[129];} SteamArtwork;
/* Takes ownership of sorted verified entries. One active native account. */
int steam_artwork_replace(const char *owner,SteamArtwork *entries,size_t count);
void steam_artwork_clear(void);
int steam_artwork_lookup(const char *owner,uint32_t appid,char path[129]);
#endif
