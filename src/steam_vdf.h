/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_VDF_H
#define PS5PCGL_STEAM_VDF_H
#include "steam_wire.h"
#include "contract.h"
int steam_vdf_app(SteamSlice input,ContractApp *app,char artwork[129]);
/* Same as steam_vdf_app; *windows (diagnostic aggregate only, docs/research/STEAM_GAME_COUNT.md section 6):
 * 1 common/oslist names windows, 0 it does not, -1 no (or an empty) oslist - unknown, never assumed. */
int steam_vdf_app_os(SteamSlice input,ContractApp *app,char artwork[129],signed char *windows);
int steam_kv_package(SteamSlice input,uint32_t package,uint32_t *ids,size_t capacity,size_t *count);
/* Same framing/validation as steam_kv_package; additionally collects the
 * package's depotids (int32, non-zero) when depots != NULL. 0 ok, -1 malformed
 * or a list exceeds its capacity. */
int steam_kv_package_ids(SteamSlice input,uint32_t package,uint32_t *apps,size_t app_capacity,size_t *app_count,uint32_t *depots,size_t depot_capacity,size_t *depot_count);
/* Same as steam_kv_package_ids; *billing = the package's billingtype (EBillingType, int32 field at the package
 * level), -1 when the package has none. */
int steam_kv_package_billing(SteamSlice input,uint32_t package,uint32_t *apps,size_t app_capacity,size_t *app_count,uint32_t *depots,size_t depot_capacity,size_t *depot_count,int64_t *billing);
int steam_artwork_path_valid(const char *path);
/* Text KeyValues walker (PICS appinfo). Exactly one root object; trailing NULs
 * allowed. Keys longer than 64 bytes appear as "?" in path[]. Values longer
 * than value_limit-1 bytes are cut and flagged (truncated=1). */
#define STEAM_VDF_DEPTH 32
#define STEAM_VDF_TEXT_LIMIT (4u*1024u*1024u)
enum {STEAM_VDF_VALUE,STEAM_VDF_OPEN,STEAM_VDF_CLOSE};
typedef struct {
    unsigned depth;              /* number of enclosing objects (root object name = path[0]) */
    const char *const *path;     /* path[0..depth-1] */
    const char *key;             /* VALUE: key; OPEN/CLOSE: object name */
    const char *value;           /* VALUE only, else NULL */
    int truncated;               /* value (or key) was cut */
} SteamVdfNode;
/* Return 0 to continue; any other value stops the walk and is returned. */
typedef int (*SteamVdfVisitor)(void *context,int event,const SteamVdfNode *node);
/* 0 ok, -1 malformed/limit (or the visitor's non-zero result). value_limit 64..65536. */
int steam_vdf_walk(SteamSlice input,size_t value_limit,SteamVdfVisitor visitor,void *context);
/* ASCII case-insensitive equality. */
int steam_vdf_key(const char *a,const char *b);
/* Normalizes a display name in place exactly like steam_vdf_app (UTF-8 check,
 * whitespace/control collapse, cut at 256 bytes). 0 ok, -1 invalid UTF-8. */
int steam_vdf_clean_name(char *name,int truncated);
#endif
