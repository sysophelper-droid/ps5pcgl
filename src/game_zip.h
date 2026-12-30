/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GAME_ZIP_H
#define PS5PCGL_GAME_ZIP_H
#include "offline_install.h"
#include "release_zip.h"

typedef struct {
    ReleaseZip zip;
    unsigned strip;
    OfflineRow row;
} GameZip;
/* Inspect only the directory of the pinned file. Always close, also on rejection. */
InnoResult game_zip_open(GameZip *game,int dir,const char *leaf,const OfflineSource *source,atomic_int *cancel);
void game_zip_close(GameZip *game);
InnoResult game_zip_extract(GameZip *game,int stage,atomic_int *cancel,InnoProgress progress,void *ctx);
#endif
