/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GAME_UPDATES_H
#define PS5PCGL_GAME_UPDATES_H
#include "settings_store.h"
#include <stdint.h>

#define GAME_UPDATES_MAX 512u
#define GAME_UPDATE_INTERVAL (6u*60u*60u)
#define CDN_PROVIDER_COUNT 3u
#define CDN_HOST_COUNT 60u
#define CDN_TEST_CANDIDATES 4u
#define CDN_TEST_TTL (6u*60u*60u)
typedef struct {
    uint32_t appid;
    uint8_t selected,download_known,disk_known;
    uint64_t download;
    int64_t disk_delta;
} GameUpdate;
typedef struct {
    char host[SETTINGS_CDN_HOST_BYTES];
    uint32_t bytes_per_second;     /* 0: failed or awaiting measurement */
    uint64_t seen;                 /* UTC seconds the provider last offered it (a full list drops the oldest) */
} CdnHost;
typedef struct {
    SettingsCdnHost manual;
    char winner[SETTINGS_CDN_HOST_BYTES];
    uint64_t tested;
    unsigned count;
    CdnHost hosts[CDN_HOST_COUNT];
    uint8_t testing,connected;
    uint8_t waiting;               /* test requested, a download job runs first (status only) */
} CdnView;
typedef struct {
    unsigned count,checking,failed,ready;
    unsigned waiting;              /* checks pending while a download job runs (they get the next turn) */
    GameUpdate games[GAME_UPDATES_MAX];
} GameUpdates;
#endif
