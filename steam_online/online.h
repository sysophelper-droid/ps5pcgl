/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_ONLINE_H
#define PS5PCGL_ONLINE_H
#include "runtime_prospero.h"
#include "steam_native.h"
#include "steam_online_stage.h"

/* Standalone, single writer on the Steam worker. No UI, logging or global session.
 * The caller owns all plain structs. Zero-initialise options (offline) and snapshots. */
enum { SO_OK=0, SO_IO=-100, SO_FORMAT=-101, SO_AUTH=-102, SO_CONFLICT=-103,
       SO_LIMIT=-104, SO_VERIFY=-105, SO_RUNTIME=-106, SO_CANCEL=-107, SO_NET=-108, SO_PACKAGE_GONE=-109, SO_UNSUPPORTED=-110, SO_FALLBACK=-111 };
enum { SO_OFF, SO_ONLINE, SO_CEG }; /* explicit opt-in, per game */
enum { SO_INVITES_OFF, SO_JOIN, SO_ASK, SO_SHOW };
typedef struct {
    unsigned mode,invites;
    int keep,invisible,notice,chain,polish;
} SoOptions;
typedef struct { uint64_t owner; char name[128]; } SoAccount;
int so_account_from_poll(SoAccount *,SteamSlice approved,uint64_t owner);
void so_account_clear(SoAccount *);
int so_account_store(const char *private_dir,const SoAccount *); /* NULL removes */
int so_account_load(const char *private_dir,uint64_t owner,SoAccount *);
int so_game_ids(const RuntimeLaunchSpec *,int clear);

#define SO_MAX_FRIENDS 4096
#define SO_INVITES 16
typedef struct {
    uint64_t id,lobby;
    uint32_t app,state;
    char name[257],game[257];
    unsigned char avatar[20];
    unsigned pending;
} SoFriend;
typedef struct SoFriends SoFriends;
SoFriends *so_friends_create(uint64_t owner);
void so_friends_destroy(SoFriends *);
const SoFriend *so_friends_list(const SoFriends *,size_t *count);
int so_friends_event(SoFriends *,uint64_t owner,unsigned kind,SteamSlice);
/* opted_in defaults to zero. A silent login sends neither status nor persona requests. */
int so_friends_flush(SoFriends *,SteamNative *,int opted_in,int invisible);
typedef struct {
    uint64_t join_friend,invites[SO_INVITES];
    unsigned count;
} SoSocial;

/* parent is a trusted, app-private absolute path, e.g. <private>/steam-online.
 * hosts is a trusted package directory holding the two reproducible PE builds. */
typedef struct { char version[24],file[128],sha[65]; uint64_t size; } SoPackage;
typedef struct { char version[24],dll64[65],dll32[65],service[65]; } SoClient;
typedef void (*SoProgress)(void *,uint64_t done,uint64_t total);
int so_package_parse(SteamSlice manifest,SoPackage *);
int so_client_install(const char *parent,const char *hosts,atomic_int *cancel,SoProgress,void *,SoClient *);
int so_client_check(const char *parent,SoClient *);
int so_client_recover(const char *parent);
#define SO_LOCAL_ONLY 4u
int so_client_ensure(const char *,const char *,unsigned,atomic_int *,SoProgress,void *,SoClient *);
/* A check never downloads the archive. Keep the entire offer on the worker
 * until an explicit decision about that exact manifest. */
typedef struct {
    SoPackage package;
    char installed[24];
    unsigned modes,required;
    int off,fallback,available,untested,restored,incompatible,repair,load_failed,failed_before;
    /* Optional external game lock. The launch worker already owns it. */
    int (*exclusive)(int acquire);
} SoOffer;
enum { SO_QUERY_LOCAL, SO_QUERY_START, SO_QUERY_MANUAL, SO_QUERY_FALLBACK, SO_TOGGLE, SO_SKIP };
int so_client_query(const char *parent,int action,SoOffer *,atomic_int *);
int so_client_apply(const char *parent,const char *hosts,const SoOffer *,atomic_int *,SoProgress,void *,void (*commit)(void),SoClient *);

#define SO_CEG_MAX 32
typedef struct { unsigned count; char paths[SO_CEG_MAX][260]; int incomplete; } SoCeg;
/* A successful partial scan keeps confirmed hits. Without hits, use normal
 * Online and show the incomplete-scan hint. Cancellation or I/O clears out. */
int so_ceg_scan(const char *game,SoCeg *,atomic_int *cancel);
typedef struct { uint32_t id,owner; uint64_t manifest; } SoDepot;
typedef struct {
    const char *prefix,*parent,*installdir,*language,*branch;
    uint64_t install_bytes,updated;
    const SoDepot *depots;
    unsigned depot_count;
    const SoCeg *ceg;
    const SoAccount *account;
    const SoFriends *friends;
    SoSocial social;
    SoOptions options;
    uint32_t caps;
    int debug_registers; /* set only for a runtime with the companion patch */
    atomic_int *cancel; /* optional UI cancellation while validating the handoff */
    uint8_t *stage; /* optional per-launch diagnostic, owned by the caller */
} SoLaunch;
static inline void so_stage(const SoLaunch *l,uint8_t code)
{
    if(l&&l->stage)*l->stage=code;
}
/* Before publishing a profile. Preserves the spec on failure. Restores the game's
 * original Steam API. Offline callers continue the existing pipeline unchanged. */
int so_prepare(SteamNative *,const SoLaunch *,RuntimeLaunchSpec *);
int so_prepare_tile(uint64_t current_owner,const SoLaunch *,RuntimeLaunchSpec *);
int so_cleanup(const char *prefix,const char *parent,uint64_t preserve_owner);
int so_set_options(const char *private_dir,uint32_t app,const SoOptions *);
int so_get_options(const char *private_dir,uint32_t app,SoOptions *);
#endif
