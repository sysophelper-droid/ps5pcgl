/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_ONLINE_APP_H
#define PS5PCGL_STEAM_ONLINE_APP_H
#include "../steam_online/menu.h"
#include "../steam_online/workshop.h"
#include "install_store.h"
#include "steam_appinfo.h"
#include "ui_online.h"

typedef int (*OnlineCall)(void *,uint64_t,int (*)(void *,SteamNative *),void *,atomic_int *);
typedef struct {
    SoLaunch launch;
    SoCeg scan;
    SoDepot depots[INSTALL_MAX_DEPOTS];
    char parent[1024];
    RuntimeLaunchSpec *spec;
    uint64_t owner;
    atomic_int *cancel;
    int tile,blocked;
} OnlineLaunch;
void online_attach(SteamNative *);
int online_options(uint64_t,uint32_t,SoOptions *,int save);
int online_parent(char *,size_t,int create);
int online_record(const RuntimeLaunchSpec *,uint64_t owner);
int online_tile_locked(OnlineLaunch *);
int online_revoke(uint32_t app,const char *game);
int online_current_handoff(uint32_t app);
int online_recover(uint64_t owner);
int online_logout(void);
int online_forget(uint32_t app,const char *game);
int online_clear_ids(uint32_t app,const char *game);
int online_refresh(uint32_t app,uint64_t owner,uint64_t now);
int online_recent(uint32_t app);
void online_startup(void);
int online_warning(void);
int online_plan(OnlineLaunch *,RuntimeLaunchSpec *);
int online_prepare(OnlineLaunch *,void *,OnlineCall);
int online_install(OnlineLaunch *,SoProgress,void *);
int online_export(uint64_t,uint32_t,const char *,const char *,int);
typedef struct {
    SoMenu menu;
    unsigned page,view,confirm;
    uint64_t ids[ONLINE_PAGE],selected;
    int enabled,options_warned;
} OnlinePanel;
typedef struct {
    OnlinePanel *panel;
    UiOnline *out;
    SoWorkshop job;
    const char *game;
    unsigned cmd;
    int debug_registers;
} OnlineTask;
int game_online_originals(uint32_t,const char *);
int game_online_exclusive(int acquire);
void game_online_menu(OnlineTask *,void *,OnlineCall);
void online_menu(OnlineTask *,void *,OnlineCall);
#endif
