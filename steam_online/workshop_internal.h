/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_WORKSHOP_INTERNAL_H
#define PS5PCGL_WORKSHOP_INTERNAL_H
#include "internal.h"
#include "workshop.h"
#define SO_WS SO_APPS "/workshop"
#define SO_WS_MARK ".ps5pcgl-workshop"
#define SO_WS_STAGE ".ps5pcgl-incoming"
#define SO_WS_TRASH ".ps5pcgl-trash"
#define SO_WS_OLD ".ps5pcgl-previous"
#define SO_WS_LIMIT (32ull<<30)
typedef struct {
    unsigned char version[8];
    uint64_t owner;
    uint32_t app;
    SoLocal local;
    uint64_t author;
    char primary[256];
} SoInstalled;
int so_page(SoSubscriptions *,SteamSlice msg);
int so_ws_legacy_url(const char *,char host[128],const char **path,char digest[41]);
int so_ws_download(const SoWorkshop *,SteamNative *,uint32_t depot,const SoItem *,int content,int stage,SoInstalled *);
int so_ws_directory(const SoWorkshop *job,int *workshop,int *content);
int so_ws_read(int dir,const char *name,SoInstalled *);
#endif
