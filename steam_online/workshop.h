/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_WORKSHOP_H
#define PS5PCGL_WORKSHOP_H
#include "online.h"
#define SO_ITEMS 1000
typedef struct {
    uint64_t id,manifest,bytes,author;
    uint32_t updated;
    char title[257],filename[261],url[2049];
    int banned,legacy;
} SoItem;
typedef struct {
    uint64_t owner;
    uint32_t app,depot;
    unsigned count,complete,pages,received,total;
    SoItem items[SO_ITEMS];
} SoSubscriptions;
typedef struct {
    uint64_t id,manifest,bytes;
    uint32_t updated;
    char title[257];
} SoLocal;
typedef struct {
    unsigned downloaded,updated,kept,removed,manual,skipped,failed;
    int first_error;
} SoReport;
typedef struct {
    const char *prefix;
    uint32_t app;
    uint64_t owner;
    atomic_int *cancel;
    SoProgress progress;
    void *context;
} SoWorkshop;
/* Use only on the owning Steam worker. The caller frees the returned snapshot.
 * An incomplete snapshot may refresh known items but never implies a removal. */
int so_subscriptions(SteamNative *,uint32_t app,SoSubscriptions **);
void so_subscriptions_free(SoSubscriptions *);
int so_workshop_list(const SoWorkshop *,SoLocal *,unsigned capacity,unsigned *count);
int so_workshop_enabled(const SoWorkshop *,uint64_t id,int *enabled);
int so_workshop_enable(const SoWorkshop *,uint64_t id,int enabled);
int so_workshop_remove(const SoWorkshop *,uint64_t id);
/* Run after an explicit removal with the current snapshot. Never infer
 * abandonment from an incomplete subscription list. */
int so_workshop_prune(const SoWorkshop *,const SoSubscriptions *,uint64_t removed);
int so_workshop_sync(const SoWorkshop *,SteamNative *,const SoSubscriptions *,SoReport *);
/* Export the local view, also usable offline. settings may be NULL for Online.
 * SO_CONFLICT protects existing hand-authored files. */
int so_workshop_export(const SoWorkshop *,const char *settings);
#endif
