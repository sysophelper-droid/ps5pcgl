/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GAME_DETAILS_H
#define PS5PCGL_GAME_DETAILS_H
#include "contract.h"
enum { DETAIL_SOURCE_UNKNOWN, DETAIL_SOURCE_OWN_PACKAGES, DETAIL_SOURCE_CACHED_PACKAGES };
typedef struct {
    ContractApp app;
    char owner[21];
    uint64_t synchronized_at;
    int source,has_sync;
} GameDetails;
/* UTC, independent of libc timezone and PS5 time imports. 0 is a valid epoch. */
int game_details_date(uint64_t seconds,char output[32]);
#endif
