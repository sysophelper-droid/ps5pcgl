/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Glue between navigation and the services: turns UI state into app actions (pure) | Spoina nawigacji i usług: zamienia stan UI na akcje aplikacji (czysta logika) */
#include "app_shell.h"
#include "app_version.h"
#include "game_id.h"
#include "game_details.h"
#include "game_profile.h"
#include "i18n.h"
#include "library_sort.h"
#include "prospero_env.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
void app_shell_init(AppShell *s){memset(s,0,sizeof(*s));s->start_sync=-1;}
/* Texts come from the catalogue (docs/I18N.md; UI thread only): tx() of a key table entry, NO_TEXT = "". */
#define NO_TEXT I18N_KEY_COUNT
static const char *tx(unsigned key){return key<I18N_KEY_COUNT?i18n_text(key):"";}
static void put(char *value,size_t capacity,unsigned key){snprintf(value,capacity,"%s",tx(key));}
/* Signed in, or a saved Steam session reconnecting without network (7, owner known): the cached library stays usable. */
static int session_known(const NetworkStatus *net){return net->auth_state==3||(net->auth_state==7&&net->auth_steam_id[0]);}
/* Item 15 (no provider is required): some account's library can be shown - Steam's session (above), a committed library
 * of other providers only (Epic without a Steam account), or (UI 2.0) a signed-in Epic account whose games still load. */
static int library_known(const NetworkStatus *net,const UiModel *m)
{
    if(session_known(net)||network_library_usable(net))return 1;
    return m&&((m->epic.feature==UI_FEATURE_READY&&m->epic.state==UI_EPIC_SIGNED_IN)||(m->gog.feature==UI_FEATURE_READY&&m->gog.state==UI_EPIC_SIGNED_IN));
}
/* Konto Steam (docs/STEAM_LIBRARY_SYNC.md): the sync row while signed in; a sync may start when the worker is idle. */
int app_shell_steam_sync_row(const UiModel *m){return m&&m->account==UI_ACCOUNT_READY;}
int app_shell_steam_sync_ready(const NetworkStatus *net)
{
    return net&&!net->busy&&net->auth_state==3&&net->logout_state==LOGOUT_NONE&&net->licenses_state!=1&&net->refresh_state!=REFRESH_LOADING&&
           !net->licenses_retry_seconds;
}
const char *app_shell_steam_sync_label(const UiModel *m,char *value,size_t capacity)
{
    if(value&&capacity){
        const UiSteamSync *y=m?&m->steam_sync:NULL;value[0]=0;
        if(y&&y->state==UI_STEAM_SYNC_LOADING&&y->retry_seconds)I18N_FORMAT(value,capacity,I18N_SHELL_SYNC_RETRY_IN,I18N_ARG_UINT("seconds",y->retry_seconds));
        else if(y&&y->state==UI_STEAM_SYNC_LOADING)put(value,capacity,I18N_SHELL_SYNC_RUNNING);
        else if(y&&y->state==UI_STEAM_SYNC_FAILED)put(value,capacity,I18N_SHELL_SYNC_RETRY);
    }
    return i18n_text(I18N_SHELL_SYNC_LABEL);
}
/* Where a missing account sends the player: the sign-in choice "Konta" (UI 2.0: Steam or Epic Games), Konto Steam on
 * the legacy screens, the connection screen while the (legacy) service refuses the console. */
static unsigned account_view(const Navigation *n,const NetworkStatus *net){return net->pairing==PAIR_DENIED?NAV_CONNECTION:n->ui2?NAV_ACCOUNTS:NAV_LOGIN;}
/* 2026-10-28: an installed game of a signed-out platform shows its kept title and cover; launching it asks to sign in to
 * that platform first (network_launch_sign_in: Steam known; Epic ui_epic_known). */
int app_shell_sign_in_needed(const NetworkStatus *net,const UiModel *m,uint32_t appid)
{
    /* Local and GOG games start without an account (GOG: DRM-free, docs/GOG_LAUNCH.md; PS5 trial G9 2026-10-29). */
    unsigned known=(!m||ui_epic_known(&m->epic)?1u<<PROVIDER_EPIC:0u)|1u<<PROVIDER_GOG|1u<<PROVIDER_LOCAL;
    return net&&appid?network_launch_sign_in(net,known,appid):-1;
}
const char *app_shell_tile_text(int tile)
{
    static const unsigned short t[UI_TILE_COUNT]={NO_TEXT,I18N_SHELL_TILE_CHECKING,I18N_SHELL_TILE_NONE,I18N_SHELL_TILE_INSTALLED,
        I18N_SHELL_TILE_WAITING_SMP,I18N_SHELL_TILE_INSTALLED,I18N_SHELL_TILE_CONFLICT,I18N_SHELL_TILE_CLEANUP,I18N_SHELL_TILE_REMOVED_BY_USER};
    return tile>=0&&tile<UI_TILE_COUNT?tx(t[tile]):"";
}
const char *app_shell_tile_line(int tile)
{
    static const unsigned short t[UI_TILE_COUNT]={NO_TEXT,I18N_SHELL_TILE_LINE_CHECKING,I18N_SHELL_TILE_LINE_NONE,I18N_SHELL_TILE_LINE_HOME,
        I18N_SHELL_TILE_LINE_WAITING_SMP,I18N_SHELL_TILE_LINE_NO_SMP,I18N_SHELL_TILE_LINE_CONFLICT,I18N_SHELL_TILE_LINE_CLEANUP,
        I18N_SHELL_TILE_LINE_REMOVED_BY_USER};
    return tile>=0&&tile<UI_TILE_COUNT?tx(t[tile]):"";
}
static void expect_catalog(AppShell *s,const Navigation *n,const NetworkStatus *net)
{
    s->fetch_pending=net->licenses_state!=1;s->focus_after_load=1;
    s->load_moves=n->moves;s->load_accepts=n->accepts;
}

/* ====================== UI 2.0 controller ====================== */
/* "Profil gry" and its sub-screens: leaving the group saves the edits (PROFILE_CLOSE). */
static int profile_view(unsigned view)
{
    return view==NAV_GAME_PROFILE||view==NAV_PROFILE||view==NAV_KEYS||view==NAV_PICK||view==NAV_RUNTIME||view==NAV_TEXT||
           view==NAV_CONFIG_FILES||view==NAV_CONFIG_LINES;
}
static int game_view(unsigned view)
{
    return view==NAV_GAME||view==NAV_INSTALL||view==NAV_CONFIRM||view==NAV_CONTEXT||profile_view(view)||view==NAV_CLOUD||view==NAV_COVER||
           view==NAV_META;
}
/* NAV_TEXT of a preset's name (L3): "Zapisz jako mój preset…" / "Zmień nazwę…" (inside "Profil gry": the editor stays open). */
static int preset_text(unsigned field){return field==UI_PTEXT_PRESET_NAME||(field>=UI_PTEXT_PRESET_RENAME&&field<UI_PTEXT_PRESET_RENAME+UI_PRESET_MAX);}
/* NAV_TEXT of a local game's name or search query (not a "Profil gry" field: leaving it saves no profile). */
static int local_text(unsigned field){return field==UI_PTEXT_LOCAL_NAME||field==UI_PTEXT_LOCAL_QUERY;}
/* Views a Cloud decision or a launch screen may open above (never over an
 * editor, the keyboard or another dialog: they open once that one closes). */
static int may_interrupt(unsigned view)
{
    return view!=NAV_SEARCH&&!profile_view(view)&&view!=NAV_CONFIRM&&view!=NAV_INSTALL&&view!=NAV_EXIT&&
           view!=NAV_LOGOUT&&view!=NAV_CLOUD&&view!=NAV_CONTEXT&&view!=NAV_MAIN_MENU&&view!=NAV_REPORT;
}
static void add_intent(AppActions *a,int kind,uint32_t appid,uint32_t value)
{
    if(a->intent_count<APP_INTENT_MAX)a->intents[a->intent_count++]=(UiIntent){kind,appid,value};
}
/* AppID of grid entry `index` when it is inside the model window, else 0. */
static uint32_t window_appid(const UiModel *m,uint32_t index)
{
    if(!m||index<m->window_first||index-m->window_first>=m->window_count||index-m->window_first>=UI_WINDOW_MAX)return 0;
    return m->window[index-m->window_first].appid;
}
static const UiGame *model_game(const UiModel *m,uint32_t appid)
{
    if(!m||!appid)return NULL;
    if(m->detail.game.appid==appid)return &m->detail.game;
    for(uint32_t i=0;i<m->window_count&&i<UI_WINDOW_MAX;++i)if(m->window[i].appid==appid)return &m->window[i];
    for(uint32_t i=0;i<m->carousel_count&&i<UI_CAROUSEL_MAX;++i)if(m->carousel[i].appid==appid)return &m->carousel[i];
    for(uint32_t i=0;i<m->download_count&&i<UI_DOWNLOAD_MAX;++i)if(m->downloads[i].appid==appid)return NULL;
    return NULL;
}
static int game_install(const UiModel *m,uint32_t appid)
{
    /* A failed entry (UNKNOWN) says nothing about the install: the record decides (an installed game stays playable). */
    for(uint32_t i=0;m&&i<m->download_count&&i<UI_DOWNLOAD_MAX;++i)
        if(m->downloads[i].appid==appid&&m->downloads[i].state!=UI_INSTALL_UNKNOWN)return m->downloads[i].state;
    const UiGame *g=model_game(m,appid);
    return g?g->install:UI_INSTALL_UNKNOWN;
}
static int game_favorite(const UiModel *m,uint32_t appid){const UiGame *g=model_game(m,appid);return g&&g->favorite;}
static void push(AppShell *s,int item,int enabled)
{
    if(s->item_count<APP_MENU_MAX)s->items[s->item_count++]=(AppMenuItem){(uint8_t)item,(uint8_t)(enabled!=0),0};
}
static void push_at(AppShell *s,int item,int enabled,unsigned index)
{
    if(s->item_count<APP_MENU_MAX)s->items[s->item_count++]=(AppMenuItem){(uint8_t)item,(uint8_t)(enabled!=0),(uint8_t)index};
}
/* Install/launch rows shared by the details list and the library menu. */
static void push_install_items(AppShell *s,const UiModel *m,uint32_t appid,int with_manage)
{
    const UiGame *g=model_game(m,appid);
    int state=game_install(m,appid),dlc=g&&g->app_type==1,local=GAME_ID_PROVIDER(appid)==PROVIDER_LOCAL;
    /* A local game runs in place (docs/LOCAL_GAMES.md): Graj; "Zarządzaj…" holds its metadata and the player's copy, move and
     * removal (section 11); a job of it running: "Anuluj". */
    if(local){
        if(state==UI_INSTALL_INSTALLED||state==UI_INSTALL_UPDATE){push(s,APP_ITEM_PLAY,m->launch_feature==UI_FEATURE_READY);if(with_manage)push(s,APP_ITEM_MANAGE,1);}
        else if(state==UI_INSTALL_QUEUED||state==UI_INSTALL_DOWNLOADING||state==UI_INSTALL_PAUSED||state==UI_INSTALL_REMOVING)
            push(s,APP_ITEM_CANCEL,m->downloads_feature==UI_FEATURE_READY);
        return;}
    if(g&&g->no_access&&(state==UI_INSTALL_INSTALLED||state==UI_INSTALL_UPDATE||state==UI_INSTALL_BROKEN)){
        push(s,APP_ITEM_UNINSTALL,m->manage_feature==UI_FEATURE_READY);
        return;
    }
    switch(state){
    case UI_INSTALL_INSTALLED: case UI_INSTALL_UPDATE:
        push(s,APP_ITEM_PLAY,m->launch_feature==UI_FEATURE_READY);
        if(state==UI_INSTALL_UPDATE)push(s,APP_ITEM_UPDATE,m->manage_feature==UI_FEATURE_READY);
        if(with_manage)push(s,APP_ITEM_MANAGE,1);
        break;
    case UI_INSTALL_QUEUED: case UI_INSTALL_DOWNLOADING: case UI_INSTALL_VERIFYING:
        push(s,APP_ITEM_PAUSE,m->downloads_feature==UI_FEATURE_READY);
        push(s,APP_ITEM_CANCEL,m->downloads_feature==UI_FEATURE_READY);
        break;
    case UI_INSTALL_PAUSED:
        push(s,APP_ITEM_RESUME,m->downloads_feature==UI_FEATURE_READY);
        push(s,APP_ITEM_CANCEL,m->downloads_feature==UI_FEATURE_READY);
        break;
    case UI_INSTALL_BROKEN:
        push(s,APP_ITEM_VERIFY,m->manage_feature==UI_FEATURE_READY);
        push(s,APP_ITEM_UNINSTALL,m->manage_feature==UI_FEATURE_READY);
        break;
    case UI_INSTALL_REMOVING:
        break;
    default:   /* an Epic game of a publisher's launcher / a GOG game without Windows is never installable (DESIGN_H 0a.3, GOG_DESIGN 2.2) */
        push(s,APP_ITEM_INSTALL,m->install_feature==UI_FEATURE_READY&&!dlc&&!(m->detail.game.appid==appid&&m->detail.unsupported)&&
                                (UI_GOG_INSTALL_READY||GAME_ID_PROVIDER(appid)!=PROVIDER_GOG));   /* part B switch (ui_model.h) */
        break;
    }
    if(m->branch_feature==UI_FEATURE_READY&&game_id_steam_appid(appid)&&!dlc&&!(g&&g->no_access)&&
       (state==UI_INSTALL_NONE||state==UI_INSTALL_UNKNOWN||state==UI_INSTALL_BROKEN||state==UI_INSTALL_INSTALLED||state==UI_INSTALL_UPDATE))
        push(s,APP_ITEM_BRANCH,1);
}
/* "Runtime": download (when it is not ready) and the full repair (both asked first); while a job runs only its interruption
 * (off from the commit on); "Uruchom ponownie teraz" always last while a restart is pending (asked first too). */
static void push_runtime_items(AppShell *s,const UiModel *m)
{
    const UiSysUpdate *y=&m->system;
    if(y->rt_state==UI_RTF_RUNNING)push(s,APP_ITEM_RT_CANCEL,y->can_cancel);
    else{
        if(y->rt_state!=UI_RTF_OK&&y->rt_state!=UI_RTF_UNAVAILABLE)push(s,APP_ITEM_RT_DOWNLOAD,!y->busy);
        push(s,APP_ITEM_RT_REPAIR,!y->busy&&y->rt_state!=UI_RTF_UNAVAILABLE);
    }
    if(y->restart_pending||y->version_mismatch)push(s,APP_ITEM_UPD_RESTART,!y->busy);
}
/* "Aktualizacja aplikacji": check, install the version found, roll back to the backup, the interruption of a running install,
 * restart after an install / rollback. */
static void push_update_items(AppShell *s,const UiModel *m)
{
    const UiSysUpdate *y=&m->system;int job=y->up_state==UI_UPD_INSTALLING||y->up_state==UI_UPD_ROLLING_BACK;
    if(job)push(s,APP_ITEM_UPD_CANCEL,y->can_cancel);
    else{
        push(s,APP_ITEM_UPD_CHECK,!y->busy&&y->up_state!=UI_UPD_UNAVAILABLE&&!y->restart_requested);
        if(y->up_state==UI_UPD_AVAILABLE&&y->up_version[0])push(s,APP_ITEM_UPD_INSTALL,!y->busy);
        if(y->up_prev[0])push(s,APP_ITEM_UPD_ROLLBACK,!y->busy&&y->up_state!=UI_UPD_UNAVAILABLE);
    }
    if(y->restart_pending||y->version_mismatch)push(s,APP_ITEM_UPD_RESTART,!y->busy);   /* last: a later check never moves it under the focus */
}
/* 1.4.3 UX round: the rows of one group of Ustawienia (accounts are on Konta only; "Diagnostyka zapisu" left Ustawienia). */
static void push_group_items(AppShell *s,const UiModel *m,unsigned group)
{
    int prefs=m->prefs.state==UI_PREFS_LOADED;
    switch(group){
    case APP_GROUP_GENERAL:
        push(s,APP_ITEM_SET_APP_LANGUAGE,1);   /* its own file (ui-lang.txt): also without ui-prefs.bin */
        push(s,APP_ITEM_SET_SOUNDS,prefs);
        push(s,APP_ITEM_SET_START,1);
        push(s,APP_ITEM_SET_RENDERER,prefs);
        push(s,APP_ITEM_SET_DLC_TAB,prefs);
        if(m->family_games)push(s,APP_ITEM_SET_FAMILY,prefs);
        push(s,APP_ITEM_SET_LIGHTBAR,prefs);
        push(s,APP_ITEM_SET_THEME,prefs);
        break;
    case APP_GROUP_LIBRARY:
        push(s,APP_ITEM_SET_TARGET,prefs&&m->storage_ready);
        if(m->offline.feature==UI_FEATURE_READY)push(s,APP_ITEM_OFFLINE,1);
        if(m->updates_feature==UI_FEATURE_READY)push(s,APP_ITEM_SET_GAME_UPDATES,1);
        if(m->lan_web.feature==UI_FEATURE_READY)push(s,APP_ITEM_SET_LAN_WEB,m->lan_web.state!=UI_LAN_WEB_STOPPING);
        push(s,APP_ITEM_SET_TILES,prefs);
        push(s,APP_ITEM_SET_SYNC,prefs);
        push(s,APP_ITEM_SET_SGDB,m->sgdb_key!=UI_SGDB_KEY_BUSY);   /* square on it: "Usuń klucz" */
        push(s,APP_ITEM_SET_SGDB_AUTO,prefs);
        push(s,APP_ITEM_SET_COVERS,m->covers_feature==UI_FEATURE_READY);   /* cross again interrupts it */
        push(s,APP_ITEM_SET_CACHE,m->cache_feature==UI_FEATURE_READY&&m->cache_clear!=UI_CLEAR_RUNNING);
        if(m->data_feature==UI_FEATURE_READY)push(s,APP_ITEM_SET_DATA,m->data_clean.state!=UI_DATA_CLEANING);   /* glue without the ops: no row */
        break;
    case APP_GROUP_GAMES:   /* defaults of every game: its profile's own choice wins */
        push(s,APP_ITEM_SET_LANGUAGE,prefs);
        push(s,APP_ITEM_SET_HZ,prefs);          /* 1.4.4: before the frame limit whose 40 needs it; a runtime without refresh_120 ignores it */
        push(s,APP_ITEM_SET_FPS_LIMIT,prefs);    /* runtime .37 (docs/PERF_OVERLAY.md); a runtime without hud ignores them */
        push(s,APP_ITEM_SET_HUD_CORNER,prefs);
        push(s,APP_ITEM_SET_HUD_SIZE,prefs);
        push(s,APP_ITEM_SET_SWITCH_KEYS,prefs);
        push(s,APP_ITEM_SET_CLOUD,prefs);
        break;
    case APP_GROUP_RUNTIME:   /* system_update.c; the build without the service shows the state row only */
        push(s,APP_ITEM_SET_RUNTIME,1);
        if(m->system.feature==UI_FEATURE_READY)push_runtime_items(s,m);
        break;
    case APP_GROUP_APP:
        push(s,APP_ITEM_SET_VERSION,1);         /* information only: cross and left/right do nothing */
        if(m->system.feature==UI_FEATURE_READY){push(s,APP_ITEM_SET_UPDATE,1);push_update_items(s,m);}
        if(m->system.valve.enabled){
            const UiSysUpdate *y=&m->system;
            push(s,APP_ITEM_VALVE_ROW,1);
            push(s,APP_ITEM_VALVE_AUTO,!y->busy);
            if(y->job==UI_SYS_CMD_VALVE_INSTALL)push(s,APP_ITEM_VALVE_CANCEL,y->can_cancel);
            else push(s,APP_ITEM_VALVE_CHECK,!y->busy&&!y->restart_pending);
        }
        break;
    default:break;
    }
}
static void build_items(AppShell *s,const Navigation *n,const UiModel *m)
{
    s->item_count=0;memset(s->items,0,sizeof(s->items));s->items_view=n->view;
    if(!m)return;
    uint32_t appid=s->game_appid;
    if(n->view==NAV_GAME&&appid){
        const UiGame *g=model_game(m,appid);
        int state=game_install(m,appid),installed=state==UI_INSTALL_INSTALLED||state==UI_INSTALL_UPDATE;
        push_install_items(s,m,appid,1);
        push(s,APP_ITEM_FAVORITE,m->favorites_loaded);
        push(s,APP_ITEM_PROFILE,m->profile_feature==UI_FEATURE_READY&&!(g&&g->app_type==1));
        if(installed&&GAME_ID_IS_STEAM(appid)&&m->steam_online)push(s,APP_ITEM_ONLINE,1);
        push(s,APP_ITEM_COVER,m->cover_feature==UI_FEATURE_READY);
        if(GAME_ID_PROVIDER(appid)!=PROVIDER_LOCAL)push(s,APP_ITEM_CLOUD,m->cloud_feature==UI_FEATURE_READY&&installed);   /* no Cloud for local games */
        /* One tile row: "Usuń kafelek…" while the game has a tile (or a registration left behind), else "Utwórz kafelek". */
        int tile=m->detail.game.appid==appid?m->detail.tile:UI_TILE_UNKNOWN,busy=m->detail.game.appid==appid&&m->detail.tile_busy;
        if(ui_tile_present(tile))push(s,APP_ITEM_TILE_REMOVE,m->tile_feature==UI_FEATURE_READY&&!busy);
        else push(s,APP_ITEM_TILE,m->tile_feature==UI_FEATURE_READY&&installed&&!busy);
        push(s,APP_ITEM_REPORT_PROBLEM,1);push(s,APP_ITEM_REPORT_WORKS,1);
    }else if(n->view==NAV_CONTEXT&&s->menu_kind==APP_MENU_MANAGE&&appid&&GAME_ID_PROVIDER(appid)==PROVIDER_LOCAL){
        /* Local game (docs/LOCAL_GAMES.md section 11): its data first, then the files (only on the player's action). */
        const UiGameDetail *d=&m->detail;int here=d->game.appid==appid,meta=m->meta_feature==UI_FEATURE_READY,files=m->manage_feature==UI_FEATURE_READY;
        int internal=0;for(uint32_t i=0;i<m->target_count&&i<UI_TARGET_MAX;++i)internal|=m->targets[i].id==STORAGE_ID_INTERNAL&&m->targets[i].status==0;
        push(s,APP_ITEM_META_SEARCH,meta&&!m->meta.busy);push(s,APP_ITEM_META_RENAME,meta&&!m->meta.busy);
        push(s,APP_ITEM_META_UNMATCH,meta&&!m->meta.busy&&here&&(d->local_steam_appid||d->local_renamed));
        push(s,APP_ITEM_LOCAL_COPY,files&&here&&d->local_root==1&&internal);
        push(s,APP_ITEM_LOCAL_MOVE,files&&m->target_count>1);
        push(s,APP_ITEM_LOCAL_DELETE,files);
        if(m->windows_reset_feature==UI_FEATURE_READY)push(s,APP_ITEM_WINDOWS_RESET,1);   /* docs/WINDOWS_RESET.md (no op: no row) */
    }else if(n->view==NAV_CONTEXT&&s->menu_kind==APP_MENU_MANAGE&&appid){
        int ready=m->manage_feature==UI_FEATURE_READY&&GAME_ID_PROVIDER(appid)!=PROVIDER_LOCAL;
        push(s,APP_ITEM_VERIFY,ready);push(s,APP_ITEM_UPDATE,ready);
        push(s,APP_ITEM_MOVE,ready&&m->target_count>1);push(s,APP_ITEM_UNINSTALL,ready);
        if(m->windows_reset_feature==UI_FEATURE_READY)push(s,APP_ITEM_WINDOWS_RESET,1);   /* docs/WINDOWS_RESET.md (no op: no row) */
        /* L2 (docs/STEAM_INSTALL_L2.md): Steam games only; a build without the ops shows no rows. */
        if(m->dlc_feature==UI_FEATURE_READY&&GAME_ID_PROVIDER(appid)==PROVIDER_STEAM){push(s,APP_ITEM_DLC,ready);push(s,APP_ITEM_STEAM_PATH,ready&&m->detail.game.appid==appid);}
        if(m->branch_feature==UI_FEATURE_READY&&game_id_steam_appid(appid))push(s,APP_ITEM_BRANCH,ready);
    }else if(n->view==NAV_CONTEXT&&s->menu_kind==APP_MENU_BRANCH&&appid){
        const SteamBranchView *v=&m->branches;
        if(v->appid!=appid||!v->list.count||v->state==BRANCH_LOADING||v->state==BRANCH_FAILED)
            push(s,APP_ITEM_BRANCH_STATUS,0);
        else for(unsigned i=0;i<v->list.count&&i<STEAM_BRANCH_MAX;++i)
            push_at(s,APP_ITEM_BRANCH_ROW,v->state!=BRANCH_ESTIMATING&&v->state!=BRANCH_SAVING,i);
    }else if(n->view==NAV_CONTEXT&&APP_MENU_IS_PRESET(s->menu_kind)&&appid){
        /* L3 "Moje presety" (docs/GAME_PRESETS.md): rows wait (disabled) while a command runs or the list is not this game's. */
        const UiPresets *p=&m->presets;int here=p->appid==appid,ready=here&&p->state==UI_PRESETS_READY&&!p->busy&&!p->damaged&&
            m->preset_feature==UI_FEATURE_READY;
        if(s->menu_kind==APP_MENU_PRESETS){
            if(here&&p->state==UI_PRESETS_READY&&p->count&&!p->damaged)for(uint32_t i=0;i<p->count&&i<UI_PRESET_MAX;++i)push_at(s,APP_ITEM_PRESET_ENTRY,ready,i);
            else push(s,APP_ITEM_PRESET_STATUS,0);
            push(s,APP_ITEM_PRESET_SAVE,ready&&p->count<UI_PRESET_MAX&&m->profile.state==UI_PROFILE_READY);
            if(here&&p->linked)push(s,APP_ITEM_PRESET_UNLINK,ready);
            push(s,APP_ITEM_PRESET_EXPORT_GAME,ready);
            push(s,APP_ITEM_PRESET_IMPORT,ready);
        }else if(s->menu_kind==APP_MENU_PRESET){
            int ok=ready&&s->preset_index<p->count;
            push(s,APP_ITEM_PRESET_APPLY,ok);push(s,APP_ITEM_PRESET_UPDATE,ok&&m->profile.state==UI_PROFILE_READY);
            push(s,APP_ITEM_PRESET_RENAME,ok);push(s,APP_ITEM_PRESET_EXPORT,ok);push(s,APP_ITEM_PRESET_DELETE,ok);
        }else if(s->menu_kind==APP_MENU_PRESET_EXPORT){
            for(uint32_t i=0;i<m->target_count&&i<UI_TARGET_MAX;++i)push_at(s,APP_ITEM_PRESET_TARGET,ready&&m->targets[i].status==0,i);
            if(!s->item_count)push(s,APP_ITEM_PRESET_FILES_STATUS,0);
        }else{
            if(here&&p->files_state==UI_PRESETS_READY&&p->file_count)for(uint32_t i=0;i<p->file_count&&i<UI_PRESET_FILES;++i)push_at(s,APP_ITEM_PRESET_FILE,ready,i);
            else push(s,APP_ITEM_PRESET_FILES_STATUS,0);
        }
    }else if(n->view==NAV_CONTEXT&&s->menu_kind==APP_MENU_ONLINE&&appid){
        const UiOnline *u=&m->steam_panel;
        if(u->app!=appid||u->busy)push_at(s,APP_ITEM_ONLINE_ROW,u->busy,ONLINE_ROWS);
        else for(unsigned i=0;i<u->count&&i<ONLINE_ROWS;++i)push_at(s,APP_ITEM_ONLINE_ROW,u->rows[i].command!=0,i);
    }else if(n->view==NAV_CONTEXT&&s->menu_kind==APP_MENU_DLC&&appid){
        /* One row per DLC of the list asked for (cross turns it on/off: an update in the queue); a state row otherwise. */
        const UiDlcList *d=&m->dlc;
        if(d->appid==appid&&d->state==UI_DLC_READY&&d->count)for(uint32_t i=0;i<d->count&&i<UI_DLC_MAX;++i)push_at(s,APP_ITEM_DLC_ENTRY,m->manage_feature==UI_FEATURE_READY,i);
        else push(s,APP_ITEM_DLC_STATUS,0);
    }else if(n->view==NAV_CONTEXT&&s->menu_kind==APP_MENU_RUNTIME){
        push_runtime_items(s,m);
    }else if(n->view==NAV_CONTEXT&&s->menu_kind==APP_MENU_UPDATE){
        push_update_items(s,m);
    }else if(n->view==NAV_CONTEXT&&s->menu_kind==APP_MENU_OFFLINE){
        push(s,APP_ITEM_OFFLINE_SCAN,!m->offline.scanning);
        if(m->offline.scanning||!m->offline.count)push(s,APP_ITEM_OFFLINE_STATUS,0);
        else for(unsigned i=0;i<m->offline.count&&i<OFFLINE_INSTALL_MAX;++i)
            push_at(s,APP_ITEM_OFFLINE_FILE,m->offline.rows[i].status==INNO_OK,i);
    }else if(n->view==NAV_CONTEXT&&s->menu_kind==APP_MENU_LIBRARY){
        if(appid){push(s,APP_ITEM_DETAILS,1);push_install_items(s,m,appid,0);push(s,APP_ITEM_FAVORITE,m->favorites_loaded);}
        /* From the Start carousel: only actions whose result Start shows (sort, tab and search change the hidden grid). */
        if(s->menu_start){push(s,APP_ITEM_REFRESH,1);return;}
        push(s,APP_ITEM_SORT,m->library==UI_LIBRARY_READY);
        push(s,APP_ITEM_TAB,1);
        push(s,APP_ITEM_SEARCH,m->library==UI_LIBRARY_READY);
        if(m->query[0])push(s,APP_ITEM_CLEAR_SEARCH,1);
        push(s,APP_ITEM_REFRESH,1);
        if(m->offline.feature==UI_FEATURE_READY)push(s,APP_ITEM_OFFLINE,1);
    }else if(n->view==NAV_SETTINGS){   /* 1.4.3 UX round: the groups; "Runtime" only in a build with the service */
        for(unsigned g=0;g<APP_GROUP_COUNT;++g)if(g!=APP_GROUP_RUNTIME||m->system.feature==UI_FEATURE_READY)push_at(s,APP_ITEM_SET_GROUP,1,g);
    }else if(n->view==NAV_SETTINGS_GROUP){
        push_group_items(s,m,s->settings_group);
    }else if(n->view==NAV_ACCOUNTS){   /* "Konta": every provider signs in on its own (item 15); its download servers under it */
        int cdn=m->updates_feature==UI_FEATURE_READY;
        push(s,APP_ITEM_ACCOUNT_STEAM,1);
        if(cdn)push_at(s,APP_ITEM_ACCOUNT_CDN,1,PROVIDER_STEAM);
        push(s,APP_ITEM_SET_EPIC,m->epic.feature==UI_FEATURE_READY);
        if(cdn)push_at(s,APP_ITEM_ACCOUNT_CDN,m->epic.feature==UI_FEATURE_READY,PROVIDER_EPIC);
        if(m->gog.feature==UI_FEATURE_READY){push(s,APP_ITEM_SET_GOG,1);if(cdn)push_at(s,APP_ITEM_ACCOUNT_CDN,1,PROVIDER_GOG);}
    }else if(n->view==NAV_GOG){
        /* Default: the LAN page (QR to the console's page + QR to the GOG login); fallback: the code typed with the keyboard. */
        const UiGog *g=&m->gog;int ready=g->feature==UI_FEATURE_READY,idle=g->phase==UI_GOG_PHASE_IDLE;
        if(g->state==UI_EPIC_SIGNED_IN||g->state==UI_EPIC_RECONNECTING){
            push(s,APP_ITEM_GOG_SYNC,ready&&idle&&g->state==UI_EPIC_SIGNED_IN&&g->sync!=UI_GOG_SYNC_LOADING);
            push(s,APP_ITEM_GOG_LOGOUT,ready&&g->phase!=UI_GOG_PHASE_LOGOUT);
        }else if(g->state==UI_EPIC_WAITING||g->state==UI_EPIC_CONNECTING){
            push(s,APP_ITEM_GOG_CANCEL,ready);push(s,APP_ITEM_GOG_CODE,ready);
        }else if(s->gog_code_view){push(s,APP_ITEM_GOG_CODE_ENTER,ready&&idle);push(s,APP_ITEM_GOG_LAN,ready&&idle);}
        else{push(s,APP_ITEM_GOG_LAN,ready&&idle);push(s,APP_ITEM_GOG_CODE,ready&&idle);}
    }else if(n->view==NAV_EPIC){
        const UiEpic *e=&m->epic;int ready=e->feature==UI_FEATURE_READY,idle=e->phase==UI_EPIC_PHASE_IDLE;
        if(e->state==UI_EPIC_SIGNED_IN||e->state==UI_EPIC_RECONNECTING){
            push(s,APP_ITEM_EPIC_SYNC,ready&&idle&&e->state==UI_EPIC_SIGNED_IN&&e->sync!=UI_EPIC_SYNC_LOADING);
            push(s,APP_ITEM_EPIC_LOGOUT,ready&&e->phase!=UI_EPIC_PHASE_LOGOUT);
        }else if(e->state==UI_EPIC_WAITING||e->state==UI_EPIC_CONNECTING){
            push(s,APP_ITEM_EPIC_CANCEL,ready);push(s,APP_ITEM_EPIC_CODE,ready);
        }else if(s->epic_code_view){push(s,APP_ITEM_EPIC_CODE_ENTER,ready&&idle);push(s,APP_ITEM_EPIC_QR,ready&&idle);}
        else{push(s,APP_ITEM_EPIC_QR,ready&&idle);push(s,APP_ITEM_EPIC_CODE,ready&&idle);}
    }else if(n->view==NAV_CLOUD&&m->cloud.state==UI_CLOUD_DECISION){
        if(m->cloud.choice==UI_CLOUD_CHOICE_CONFLICT){push(s,APP_ITEM_CLOUD_LOCAL,1);push(s,APP_ITEM_CLOUD_REMOTE,1);}
        else push(s,APP_ITEM_CLOUD_ACCOUNT,1);
        push(s,APP_ITEM_CLOUD_SKIP,1);
    }else if(n->view==NAV_LAUNCH){
        int st=m->launch.state;
        if(st==UI_LAUNCH_PREFLIGHT||st==UI_LAUNCH_CLOUD)push(s,APP_ITEM_LAUNCH_CANCEL,1);
        else if(st==UI_LAUNCH_FAILED&&app_shell_launch_runtime(s,m)){
            /* 1.4.3: the runtime job for this game - stop it while it runs, then start the game or restart the app */
            int rt=app_shell_launch_runtime(s,m);const UiSysUpdate *y=&m->system;
            if(rt==APP_RT_LINE_RUNNING)push(s,APP_ITEM_RT_CANCEL,y->can_cancel);
            else if(rt==APP_RT_LINE_READY)push(s,APP_ITEM_LAUNCH_RETRY,m->launch_feature==UI_FEATURE_READY);
            else if(rt==APP_RT_LINE_RESTART||rt==APP_RT_LINE_RECOVER)push(s,APP_ITEM_UPD_RESTART,!y->busy&&!y->restart_requested);
            else push(s,APP_ITEM_LAUNCH_RUNTIME,!ui_system_blocks_launch(y));   /* failed: download again */
            push(s,APP_ITEM_LAUNCH_CLOSE,1);
        }else if(st==UI_LAUNCH_FAILED){
            if(m->launch.cloud_failed)push(s,APP_ITEM_LAUNCH_SKIP_CLOUD,1);
            if(m->system.valve.enabled&&i18n_code_key(&m->launch.reason_code)==I18N_ONLINE_VERIFY_ERROR)
                push(s,APP_ITEM_VALVE_CHECK,!m->system.busy&&!m->system.restart_pending);
            /* 2026-12-13: no runtime (or a damaged one) and the app can download it */
            if((m->launch.error==UI_LAUNCH_E_RUNTIME_MISSING||m->launch.error==UI_LAUNCH_E_RUNTIME_DAMAGED)&&m->system.feature==UI_FEATURE_READY)
                push(s,APP_ITEM_LAUNCH_RUNTIME,!ui_system_blocks_launch(&m->system));
            push(s,APP_ITEM_LAUNCH_RETRY,m->launch_feature==UI_FEATURE_READY);push(s,APP_ITEM_LAUNCH_CLOSE,1);
        }else if(st==UI_LAUNCH_RESULT||st==UI_LAUNCH_IDLE){
            /* 1.4.5: the memory fix question first (Yes, No: not asked again), then Close (no answer: asked after the next such session) */
            if(st==UI_LAUNCH_RESULT&&m->launch.memory_fix==UI_MEMFIX_ASK){push(s,APP_ITEM_MEMFIX_YES,1);push(s,APP_ITEM_MEMFIX_NO,1);}
            if(st==UI_LAUNCH_RESULT&&m->launch.online_failure==9&&m->system.valve.enabled&&m->launch.memory_fix!=UI_MEMFIX_ASK)
                push(s,APP_ITEM_VALVE_CHECK,!m->system.busy&&!m->system.restart_pending);
            if(st==UI_LAUNCH_RESULT&&m->launch.relaunch_changes)
                push(s,APP_ITEM_LAUNCH_RETRY,m->launch_feature==UI_FEATURE_READY&&m->launch.memory_fix!=UI_MEMFIX_SAVING&&
                     !ui_launch_upload_pending(&m->launch));
            push(s,APP_ITEM_LAUNCH_CLOSE,1);
        }
    }
}
/* Value of "Język aplikacji": "Systemowy (English)" for "auto" (the language it resolves to), else the endonym. */
void app_shell_app_language_text(const char *preference,char *out,size_t capacity)
{
    if(!out||!capacity)return;
    if(preference&&!strcmp(preference,I18N_PREF_AUTO))
        I18N_FORMAT(out,capacity,I18N_SETTINGS_APP_LANGUAGE_AUTO,I18N_ARG_STR("language",i18n_language_name(i18n_resolve(preference,i18n_system()))));
    else snprintf(out,capacity,"%s",i18n_language_name(preference?preference:""));
}
const char *app_shell_tab_label(int tab)
{
    static const unsigned short tabs[UI_TAB_COUNT]={I18N_SHELL_TAB_ALL,I18N_SHELL_TAB_INSTALLED,I18N_SHELL_TAB_FAVORITES,I18N_SHELL_TAB_DLC,
        I18N_SHELL_TAB_STEAM,I18N_SHELL_TAB_EPIC,I18N_SHELL_TAB_GOG,I18N_SHELL_TAB_LOCAL,I18N_SHELL_TAB_ATTENTION};
    return tab>=0&&tab<UI_TAB_COUNT?tx(tabs[tab]):"";
}
const char *app_shell_settings_group_label(unsigned group)
{
    static const unsigned short t[APP_GROUP_COUNT]={I18N_SETTINGS_GROUP_GENERAL,I18N_SETTINGS_GROUP_LIBRARY,I18N_SETTINGS_GROUP_GAMES,
        I18N_SETTINGS_GROUP_RUNTIME,I18N_SETTINGS_GROUP_APP};
    return group<APP_GROUP_COUNT?tx(t[group]):"";
}
/* Pomoc (1.4.3 UX round, docs/APP_NAVIGATION.md "Pomoc"): every topic's title and paragraphs (lang helpdoc.*). */
static const struct { unsigned short title; unsigned char count; unsigned short p[APP_HELP_PARAGRAPHS]; } help_topics[APP_HELP_COUNT]={
        {I18N_HELPDOC_CONTROLS_TITLE,0,{}},
        {I18N_HELPDOC_ACCOUNTS_TITLE,6,{I18N_HELPDOC_ACCOUNTS_P1,I18N_HELPDOC_ACCOUNTS_P2,I18N_HELPDOC_ACCOUNTS_P3,I18N_HELPDOC_ACCOUNTS_P4,I18N_HELPDOC_ACCOUNTS_P5,I18N_HELPDOC_ACCOUNTS_P6}},
        {I18N_HELPDOC_INSTALL_TITLE,5,{I18N_HELPDOC_INSTALL_P1,I18N_HELPDOC_INSTALL_P2,I18N_HELPDOC_INSTALL_P3,I18N_HELPDOC_INSTALL_P4,I18N_HELPDOC_INSTALL_P5}},
        {I18N_HELPDOC_LOCAL_TITLE,6,{I18N_HELPDOC_LOCAL_P1,I18N_HELPDOC_LOCAL_P2,I18N_HELPDOC_LOCAL_P3,I18N_HELPDOC_LOCAL_P4,I18N_HELPDOC_LOCAL_P5,I18N_HELPDOC_LOCAL_P6}},
        {I18N_HELPDOC_OFFLINE_TITLE,5,{I18N_HELPDOC_OFFLINE_P1,I18N_HELPDOC_OFFLINE_P2,I18N_HELPDOC_OFFLINE_P3,I18N_HELPDOC_OFFLINE_P4,I18N_HELPDOC_OFFLINE_P5}},
        {I18N_HELPDOC_PROFILES_TITLE,5,{I18N_HELPDOC_PROFILES_P1,I18N_HELPDOC_PROFILES_P2,I18N_HELPDOC_PROFILES_P3,I18N_HELPDOC_PROFILES_P4,I18N_HELPDOC_PROFILES_P5}},
        {I18N_HELPDOC_PERF_TITLE,5,{I18N_HELPDOC_PERF_P1,I18N_HELPDOC_PERF_P2,I18N_HELPDOC_PERF_P3,I18N_HELPDOC_PERF_P4,I18N_HELPDOC_PERF_P5}},
        {I18N_HELPDOC_RUNTIME_TITLE,4,{I18N_HELPDOC_RUNTIME_P1,I18N_HELPDOC_RUNTIME_P2,I18N_HELPDOC_RUNTIME_P3,I18N_HELPDOC_RUNTIME_P4}},
        {I18N_HELPDOC_MOVE_TITLE,4,{I18N_HELPDOC_MOVE_P1,I18N_HELPDOC_MOVE_P2,I18N_HELPDOC_MOVE_P3,I18N_HELPDOC_MOVE_P4}},
        {I18N_HELPDOC_CLOUD_TITLE,5,{I18N_HELPDOC_CLOUD_P1,I18N_HELPDOC_CLOUD_P2,I18N_HELPDOC_CLOUD_P3,I18N_HELPDOC_CLOUD_P4,I18N_HELPDOC_CLOUD_P5}},
        {I18N_HELPDOC_RESET_TITLE,5,{I18N_HELPDOC_RESET_P1,I18N_HELPDOC_RESET_P2,I18N_HELPDOC_RESET_P3,I18N_HELPDOC_RESET_P4,I18N_HELPDOC_RESET_P5}},
        {I18N_HELPDOC_TROUBLE_TITLE,6,{I18N_HELPDOC_TROUBLE_P1,I18N_HELPDOC_TROUBLE_P2,I18N_HELPDOC_TROUBLE_P3,I18N_HELPDOC_TROUBLE_P4,I18N_HELPDOC_TROUBLE_P5,I18N_HELPDOC_TROUBLE_P6}}};
const char *app_shell_help_title(unsigned topic){return topic==APP_HELP_REPORT?tx(I18N_REPORT_PROBLEM):topic<APP_HELP_COUNT?tx(help_topics[topic].title):"";}
unsigned app_shell_help_paragraphs(unsigned topic,const char *out[APP_HELP_PARAGRAPHS])
{
    if(topic>=APP_HELP_COUNT||!out)return 0;
    unsigned n=help_topics[topic].count<APP_HELP_PARAGRAPHS?help_topics[topic].count:APP_HELP_PARAGRAPHS;
    for(unsigned i=0;i<n;++i)out[i]=tx(help_topics[topic].p[i]);
    return n;
}
static int play_runtime(const AppShell *s,const UiModel *m,char *value,size_t capacity);
const char *app_shell_item_label(const AppShell *s,const UiModel *m,unsigned index,char *value,size_t capacity)
{
    if(value&&capacity)value[0]=0;
    if(!s||index>=s->item_count)return "";
    const AppMenuItem *it=&s->items[index];
    static const unsigned short labels[]={NO_TEXT,I18N_SHELL_ITEM_DETAILS,I18N_SHELL_ITEM_PLAY,I18N_SHELL_ITEM_INSTALL,I18N_SHELL_ITEM_PAUSE,
        I18N_SHELL_ITEM_RESUME,I18N_SHELL_ITEM_CANCEL_DOWNLOAD,I18N_SHELL_ITEM_MANAGE,I18N_SHELL_ITEM_VERIFY,I18N_SHELL_ITEM_UPDATE,I18N_SHELL_ITEM_MOVE,I18N_SHELL_ITEM_UNINSTALL,
        I18N_SHELL_ITEM_FAVORITES,I18N_SHELL_ITEM_PROFILE,I18N_SHELL_ITEM_CLOUD,I18N_SHELL_ITEM_TILE,I18N_SHELL_ITEM_SORT,I18N_SHELL_ITEM_TAB,I18N_SHELL_ITEM_SEARCH,
        I18N_SHELL_ITEM_CLEAR_SEARCH,I18N_SHELL_ITEM_REFRESH,
        I18N_SHELL_ITEM_CLOUD_LOCAL,I18N_SHELL_ITEM_CLOUD_REMOTE,I18N_SHELL_ITEM_CLOUD_ACCOUNT,I18N_SHELL_ITEM_CLOUD_SKIP,
        I18N_SHELL_ITEM_CANCEL,I18N_SHELL_ITEM_RETRY,I18N_SHELL_ITEM_SKIP_CLOUD,I18N_SHELL_ITEM_CLOSE,
        I18N_SHELL_ITEM_SET_START,I18N_SHELL_ITEM_SET_TARGET,I18N_SHELL_ITEM_SET_RENDERER,I18N_SHELL_ITEM_SET_TILES,NO_TEXT /* APP_ITEM_SET_STORAGE: left Ustawienia (1.4.3) */,I18N_SHELL_ITEM_SET_LANGUAGE,
        I18N_SHELL_ITEM_COVER,I18N_SHELL_ITEM_SGDB_KEY,I18N_SHELL_ITEM_SGDB_REMOVE,
        I18N_SHELL_ITEM_EPIC_ACCOUNT,I18N_SHELL_ITEM_EPIC_QR,I18N_SHELL_ITEM_EPIC_CODE,I18N_SHELL_ITEM_ENTER_CODE,I18N_SHELL_ITEM_CANCEL_SIGN_IN,I18N_SHELL_SYNC_LABEL,
        I18N_SHELL_ITEM_EPIC_LOGOUT,I18N_SHELL_ITEM_STEAM_ACCOUNT,I18N_SHELL_ITEM_SET_SYNC,
        I18N_SHELL_ITEM_TILE_REMOVE,I18N_SHELL_ITEM_SET_COVERS,I18N_SHELL_ITEM_SET_CACHE,
        I18N_SHELL_ITEM_META_SEARCH,I18N_SHELL_ITEM_META_RENAME,I18N_SHELL_ITEM_META_UNMATCH,I18N_SHELL_ITEM_LOCAL_COPY,I18N_SHELL_ITEM_MOVE,I18N_SHELL_ITEM_LOCAL_DELETE,
        I18N_SHELL_ITEM_GOG_ACCOUNT,I18N_SHELL_ITEM_GOG_LAN,I18N_SHELL_ITEM_GOG_CODE,I18N_SHELL_ITEM_ENTER_CODE,I18N_SHELL_ITEM_CANCEL_SIGN_IN,I18N_SHELL_SYNC_LABEL,I18N_SHELL_ITEM_GOG_LOGOUT,
        I18N_SHELL_ITEM_SET_DATA,I18N_SHELL_ITEM_SET_SGDB_AUTO,I18N_SHELL_ITEM_SET_DLC_TAB,
        I18N_SETTINGS_ROW_APP_LANGUAGE /* APP_ITEM_SET_APP_LANGUAGE (bilingual) */,
        I18N_SHELL_ITEM_SET_SOUNDS,I18N_SHELL_ITEM_SET_VERSION,I18N_SHELL_ITEM_WINDOWS_RESET,
        I18N_SHELL_ITEM_DLC,I18N_SHELL_ITEM_STEAM_PATH,NO_TEXT /* APP_ITEM_DLC_ENTRY: the DLC's name */,NO_TEXT /* APP_ITEM_DLC_STATUS */,
        NO_TEXT /* APP_ITEM_PRESET_ENTRY: the preset's name */,NO_TEXT /* APP_ITEM_PRESET_STATUS */,I18N_SHELL_ITEM_PRESET_SAVE,I18N_SHELL_ITEM_PRESET_UNLINK,
        I18N_SHELL_ITEM_PRESET_EXPORT_GAME,I18N_SHELL_ITEM_PRESET_IMPORT,I18N_SHELL_ITEM_PRESET_APPLY,I18N_SHELL_ITEM_PRESET_UPDATE,
        I18N_SHELL_ITEM_PRESET_RENAME,I18N_SHELL_ITEM_PRESET_EXPORT,I18N_SHELL_ITEM_PRESET_DELETE,NO_TEXT /* APP_ITEM_PRESET_TARGET: the drive */,
        NO_TEXT /* APP_ITEM_PRESET_FILE: the file */,NO_TEXT /* APP_ITEM_PRESET_FILES_STATUS */,
        I18N_RUNTIME_FETCH_ROW,I18N_APP_UPDATE_ROW,I18N_RUNTIME_FETCH_ITEM_DOWNLOAD,I18N_RUNTIME_FETCH_ITEM_REPAIR,I18N_RUNTIME_FETCH_ITEM_CANCEL,
        I18N_APP_UPDATE_ITEM_CHECK,NO_TEXT /* APP_ITEM_UPD_INSTALL: "Zainstaluj X" */,NO_TEXT /* APP_ITEM_UPD_ROLLBACK: "Przywróć X" */,
        I18N_APP_UPDATE_ITEM_CANCEL,I18N_APP_UPDATE_ITEM_RESTART,I18N_RUNTIME_FETCH_ITEM_DOWNLOAD,I18N_CDN_TITLE,
        I18N_OFFLINE_TITLE,I18N_OFFLINE_SCAN,NO_TEXT,NO_TEXT,
        I18N_FPS_ROW_DEFAULT,I18N_PERF_ROW_CORNER,I18N_PERF_ROW_SIZE,
        NO_TEXT /* APP_ITEM_SET_GROUP: the group's name */,I18N_SETTINGS_ROW_GAME_UPDATES,I18N_SETTINGS_ROW_SWITCH_KEYS,I18N_SETTINGS_ROW_CLOUD,I18N_CDN_TITLE,
        I18N_REPORT_PROBLEM,I18N_REPORT_WORKS,I18N_SHELL_RT_REFRESH,I18N_CRASH_MEMORY_FIX_YES,I18N_CRASH_MEMORY_FIX_NO,I18N_SETTINGS_LIGHTBAR,I18N_SETTINGS_ROW_LANWEB,I18N_SETTINGS_THEME,I18N_ONLINE_TITLE,I18N_ONLINE_WORKING,
        I18N_VALVE_ROW,I18N_VALVE_AUTO,I18N_VALVE_CHECK,I18N_VALVE_CANCEL,I18N_FAMILY_SHOW,
        I18N_BRANCH_TITLE,NO_TEXT,NO_TEXT};
    _Static_assert(sizeof(labels)/sizeof(labels[0])==APP_ITEM_COUNT,"one label per item");
    const char *label=it->item<APP_ITEM_COUNT?tx(labels[it->item]):"";
    if(m&&it->item==APP_ITEM_BRANCH&&m->detail.game.appid==s->game_appid&&m->detail.branch[0]){
        if(value&&capacity)snprintf(value,capacity,"%s",m->detail.branch);
        return label;
    }
    if(m&&it->item==APP_ITEM_BRANCH_STATUS)
        return tx(m->branches.appid==s->game_appid&&m->branches.state==BRANCH_LOADING?I18N_BRANCH_LOADING:I18N_BRANCH_FAILED);
    if(m&&it->item==APP_ITEM_BRANCH_ROW){
        const SteamBranchView *v=&m->branches;
        if(v->appid!=s->game_appid||it->index>=v->list.count||it->index>=STEAM_BRANCH_MAX)return tx(I18N_BRANCH_FAILED);
        const SteamBranch *row=&v->list.rows[it->index];
        if(value&&capacity&&row->updated){char date[32];if(!game_details_date(row->updated,date))snprintf(value,capacity,"%.10s",date);}
        return row->name;
    }
    if(m&&it->item==APP_ITEM_ONLINE_ROW){
        if(it->index>=ONLINE_ROWS)return tx(I18N_ONLINE_CANCEL);
        const UiOnlineRow *r=&m->steam_panel.rows[it->index];
        if(value&&capacity&&r->value)snprintf(value,capacity,"%s",tx(i18n_key_find(r->value)));
        return *r->title?r->title:r->label?tx(i18n_key_find(r->label)):tx(I18N_ONLINE_WORKING);
    }
    if(m&&it->item==APP_ITEM_LAUNCH_RETRY&&app_shell_launch_runtime(s,m)==APP_RT_LINE_READY)label=tx(I18N_RUNTIME_FETCH_ITEM_PLAY);
    if(m&&m->launch.state==UI_LAUNCH_RESULT&&m->launch.relaunch_changes) {
        if(it->item==APP_ITEM_LAUNCH_RETRY)label=tx(I18N_RELAUNCH_START);
        if(it->item==APP_ITEM_LAUNCH_CLOSE)label=tx(I18N_RELAUNCH_CLOSE);
    }
    if(m&&it->item==APP_ITEM_OFFLINE_STATUS)return tx(m->offline.scanning?I18N_OFFLINE_SCANNING:I18N_OFFLINE_EMPTY);
    if(it->item==APP_ITEM_SET_GROUP)return app_shell_settings_group_label(it->index);
    if(m&&it->item==APP_ITEM_OFFLINE_FILE&&it->index<m->offline.count&&it->index<OFFLINE_INSTALL_MAX){
        const OfflineRow *r=&m->offline.rows[it->index];unsigned status=I18N_OFFLINE_INVALID;
        switch(r->status){
        case INNO_VERSION:status=I18N_OFFLINE_VERSION;break;
        case INNO_CHECKSUM:status=I18N_OFFLINE_CHECKSUM;break;
        case INNO_ENCRYPTED:status=I18N_OFFLINE_ENCRYPTED;break;
        case INNO_BZIP2:status=I18N_OFFLINE_BZIP2;break;
        case INNO_LIMIT:status=I18N_OFFLINE_LIMIT;break;
        case OFFLINE_ZIP_INVALID:status=I18N_OFFLINE_ZIP_INVALID;break;
        case OFFLINE_ZIP_SPLIT:status=I18N_OFFLINE_ZIP_SPLIT;break;
        case OFFLINE_ZIP_METHOD:status=I18N_OFFLINE_ZIP_METHOD;break;
        case OFFLINE_ZIP_PATH:status=I18N_OFFLINE_ZIP_PATH;break;
        case OFFLINE_ZIP_LIMIT:status=I18N_OFFLINE_ZIP_LIMIT;break;
        case OFFLINE_ZIP_CRC:status=I18N_OFFLINE_ZIP_CRC;break;
        case OFFLINE_ZIP_NOT_GAME:status=I18N_OFFLINE_ZIP_NOT_GAME;break;
        case INNO_MEMORY:status=I18N_MOD_DOWNLOAD_ERROR_MEMORY;break;
        default:break;
        }
        if(value&&capacity)snprintf(value,capacity,"%s",r->status?tx(status):r->packed?tx(I18N_OFFLINE_ZIP):r->version);
        return r->name;
    }
    if(it->item==APP_ITEM_FAVORITE)label=i18n_text(game_favorite(m,s->game_appid)?I18N_SHELL_ITEM_FAVORITE_REMOVE:I18N_SHELL_ITEM_FAVORITE_ADD);
    if(it->item==APP_ITEM_CLOUD&&GAME_ID_PROVIDER(s->game_appid)!=PROVIDER_STEAM)label=ui_cloud_name(s->game_appid);   /* Epic / GOG Cloud of their games */
    if(it->item==APP_ITEM_CANCEL&&GAME_ID_PROVIDER(s->game_appid)==PROVIDER_LOCAL)label=i18n_text(I18N_SHELL_ITEM_CANCEL_OPERATION);   /* copy/move/removal */
    if(it->item==APP_ITEM_SET_COVERS&&m&&m->cover_bulk.state==UI_BULK_RUNNING)label=i18n_text(I18N_SHELL_ITEM_COVERS_STOP);
    if((it->item==APP_ITEM_UPD_INSTALL||it->item==APP_ITEM_UPD_ROLLBACK)&&m){   /* UI thread only */
        static char named[80];
        I18N_FORMAT(named,sizeof(named),it->item==APP_ITEM_UPD_INSTALL?I18N_APP_UPDATE_ITEM_INSTALL:I18N_APP_UPDATE_ITEM_ROLLBACK,
                    I18N_ARG_STR("version",it->item==APP_ITEM_UPD_INSTALL?m->system.up_version:m->system.up_prev));
        label=named;
    }
    /* L2 "DLC" menu (docs/STEAM_INSTALL_L2.md): the DLC's library name ("DLC <AppID>" when unknown) and its state, size. */
    const UiDlcEntry *dlc=it->item==APP_ITEM_DLC_ENTRY&&m&&m->dlc.appid==s->game_appid&&it->index<m->dlc.count&&it->index<UI_DLC_MAX?&m->dlc.entries[it->index]:NULL;
    if(it->item==APP_ITEM_DLC_ENTRY&&!dlc)label=i18n_text(I18N_SHELL_ITEM_DLC);   /* the list changed under the row */
    if(dlc&&dlc->name[0])label=dlc->name;
    else if(dlc){static char unnamed[48];I18N_FORMAT(unnamed,sizeof(unnamed),I18N_SHELL_ITEM_DLC_UNNAMED,I18N_ARG_UINT("id",dlc->appid));label=unnamed;}   /* UI thread only */
    if(it->item==APP_ITEM_DLC_STATUS&&m)label=i18n_text(m->dlc.appid==s->game_appid&&m->dlc.state==UI_DLC_FAILED?I18N_SHELL_ITEM_DLC_FAILED:
                                                       m->dlc.appid==s->game_appid&&m->dlc.state==UI_DLC_READY?I18N_SHELL_ITEM_DLC_NONE:I18N_SHELL_ITEM_DLC_LOADING);
    /* L3 "Moje presety": the preset's name, the drive's label, the file (preset name or "Ustawienia gry"), state rows. */
    const UiPresets *ps=m?&m->presets:NULL;
    if(it->item==APP_ITEM_PRESET_ENTRY)label=ps&&it->index<ps->count&&it->index<UI_PRESET_MAX?ps->entries[it->index].name:"?";
    if(it->item==APP_ITEM_PRESET_STATUS&&ps)label=i18n_text(ps->appid!=s->game_appid||ps->state==UI_PRESETS_LOADING||ps->state==UI_PRESETS_NONE?I18N_SHELL_ITEM_PRESET_LOADING:
                                                          ps->damaged?I18N_SHELL_ITEM_PRESET_DAMAGED:ps->state==UI_PRESETS_FAILED?I18N_SHELL_ITEM_PRESET_FAILED:I18N_SHELL_ITEM_PRESET_NONE);
    if(it->item==APP_ITEM_PRESET_TARGET)label=m&&it->index<m->target_count&&it->index<UI_TARGET_MAX?m->targets[it->index].label:"?";
    const UiPresetFile *pf=it->item==APP_ITEM_PRESET_FILE&&ps&&it->index<ps->file_count&&it->index<UI_PRESET_FILES?&ps->files[it->index]:NULL;
    if(it->item==APP_ITEM_PRESET_FILE)label=pf&&pf->kind==UI_PRESET_FILE_PRESET&&pf->name[0]?pf->name:i18n_text(I18N_SHELL_ITEM_PRESET_FILE_GAME);
    if(it->item==APP_ITEM_PRESET_FILES_STATUS&&ps)label=i18n_text(s->menu_kind==APP_MENU_PRESET_EXPORT?I18N_SHELL_ITEM_PRESET_NO_DRIVE:
                                                                 ps->files_state==UI_PRESETS_READY?I18N_SHELL_ITEM_PRESET_NO_FILES:I18N_SHELL_ITEM_PRESET_SCANNING);
    if(value&&capacity&&ps&&it->item==APP_ITEM_PRESET_ENTRY&&it->index<ps->count&&it->index<UI_PRESET_MAX){
        const UiPresetEntry *e=&ps->entries[it->index];
        if(ps->linked==e->id)put(value,capacity,I18N_SHELL_VALUE_PRESET_USED);
        else I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_PRESET_GAMES,I18N_ARG_UINT("count",e->games));
        return label;
    }
    if(value&&capacity&&pf){   /* file name and drive ("x.ps5pcgl · USB 1") */
        const char *leaf=strrchr(pf->path,'/');leaf=leaf?leaf+1:pf->path;const char *drive="";
        for(uint32_t i=0;m&&i<m->target_count&&i<UI_TARGET_MAX;++i)if(m->targets[i].id==pf->target)drive=m->targets[i].label;
        if(drive[0])I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_PRESET_FILE,I18N_ARG_STR("file",leaf),I18N_ARG_STR("drive",drive));
        else snprintf(value,capacity,"%s",leaf);
        return label;
    }
    if(value&&capacity&&it->item==APP_ITEM_PRESET_TARGET&&m&&it->index<m->target_count&&it->index<UI_TARGET_MAX){
        const UiTarget *t=&m->targets[it->index];
        if(t->status)put(value,capacity,t->access_denied?I18N_STATE_STORAGE_DENIED:I18N_COMMON_UNAVAILABLE);
        else{char size[32];app_shell_size_text(t->free_bytes,size);I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_PRESET_FREE,I18N_ARG_STR("size",size));}
        return label;
    }
    if(value&&capacity&&it->item==APP_ITEM_PRESET_APPLY&&ps&&s->preset_index<ps->count&&ps->linked==ps->entries[s->preset_index].id){
        put(value,capacity,I18N_SHELL_VALUE_PRESET_USED);return label;}
    if(value&&capacity){
        if(dlc){const char *state=tx(dlc->enabled?I18N_SHELL_VALUE_ON:I18N_SHELL_VALUE_OFF);char size[32]="";if(dlc->size)app_shell_size_text(dlc->size,size);
            if(size[0])I18N_FORMAT(value,capacity,m->dlc.pending?I18N_SHELL_VALUE_DLC_ROW_QUEUED:I18N_SHELL_VALUE_DLC_ROW,I18N_ARG_STR("state",state),I18N_ARG_STR("size",size));
            else if(m->dlc.pending)I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_DLC_QUEUED,I18N_ARG_STR("state",state));
            else snprintf(value,capacity,"%s",state);}
        else if(it->item==APP_ITEM_STEAM_PATH&&m)put(value,capacity,m->detail.steam_path==1?I18N_SHELL_VALUE_STEAM_PATH_ON:I18N_SHELL_VALUE_STEAM_PATH_OFF);
        else if(it->item==APP_ITEM_SORT&&m)snprintf(value,capacity,"%s",library_sort_label(m->sort));
        else if(it->item==APP_ITEM_TAB&&m)snprintf(value,capacity,"%s",app_shell_tab_label(m->tab));
        else if(it->item==APP_ITEM_INSTALL&&m&&m->detail.game.appid==s->game_appid&&m->detail.game.app_type==1)
            put(value,capacity,I18N_SHELL_VALUE_WITH_BASE_GAME);
        else if(it->item==APP_ITEM_INSTALL&&m&&m->detail.game.appid==s->game_appid&&m->detail.unsupported)
            put(value,capacity,I18N_SHELL_VALUE_UNSUPPORTED);
        else if(it->item==APP_ITEM_INSTALL&&!UI_GOG_INSTALL_READY&&GAME_ID_PROVIDER(s->game_appid)==PROVIDER_GOG)
            put(value,capacity,I18N_SHELL_VALUE_SOON);   /* part B (docs/GOG.md) */
        else if(it->item==APP_ITEM_SET_GOG&&m){   /* the GOG username is shown, never logged */
            const UiGog *g=&m->gog;
            if(g->feature!=UI_FEATURE_READY)put(value,capacity,I18N_COMMON_UNAVAILABLE);
            else if(g->phase==UI_GOG_PHASE_LOGOUT)put(value,capacity,I18N_SHELL_VALUE_SIGNING_OUT);
            else if(g->state==UI_EPIC_SIGNED_IN&&(g->sync==UI_GOG_SYNC_LOADING||g->sync==UI_GOG_SYNC_FAILED))   /* "Konta" after Options */
                put(value,capacity,g->sync==UI_GOG_SYNC_LOADING?I18N_SHELL_VALUE_SYNCING:I18N_SHELL_VALUE_SYNC_FAILED);
            else if(g->state==UI_EPIC_SIGNED_IN)snprintf(value,capacity,"%s",g->display_name[0]?g->display_name:i18n_text(I18N_SHELL_VALUE_CONNECTED));
            else if(g->state==UI_EPIC_RECONNECTING)put(value,capacity,I18N_SHELL_VALUE_RECONNECTING);
            else if(g->state==UI_EPIC_WAITING||g->state==UI_EPIC_CONNECTING||g->phase==UI_GOG_PHASE_RESTORE)put(value,capacity,I18N_SHELL_VALUE_SIGNING_IN);
            else put(value,capacity,I18N_SHELL_VALUE_NOT_CONNECTED);
        }
        else if(it->item==APP_ITEM_SET_EPIC&&m){   /* the account name is shown, never logged */
            const UiEpic *e=&m->epic;
            if(e->feature!=UI_FEATURE_READY)put(value,capacity,I18N_COMMON_UNAVAILABLE);
            else if(e->phase==UI_EPIC_PHASE_LOGOUT)put(value,capacity,I18N_SHELL_VALUE_SIGNING_OUT);
            else if(e->state==UI_EPIC_SIGNED_IN&&(e->sync==UI_EPIC_SYNC_LOADING||e->sync==UI_EPIC_SYNC_FAILED))
                put(value,capacity,e->sync==UI_EPIC_SYNC_LOADING?I18N_SHELL_VALUE_SYNCING:I18N_SHELL_VALUE_SYNC_FAILED);
            else if(e->state==UI_EPIC_SIGNED_IN)snprintf(value,capacity,"%s",e->display_name[0]?e->display_name:i18n_text(I18N_SHELL_VALUE_CONNECTED));
            else if(e->state==UI_EPIC_RECONNECTING)put(value,capacity,I18N_SHELL_VALUE_RECONNECTING);
            else if(e->state==UI_EPIC_WAITING||e->state==UI_EPIC_CONNECTING||e->phase==UI_EPIC_PHASE_RESTORE)put(value,capacity,I18N_SHELL_VALUE_SIGNING_IN);
            else put(value,capacity,I18N_SHELL_VALUE_NOT_CONNECTED);
        }
        else if(it->item==APP_ITEM_ACCOUNT_STEAM&&m){   /* Steam's account state (never the SteamID); the persona name is shown, never logged */
            static const unsigned short states[]={I18N_SHELL_VALUE_NOT_CONNECTED,I18N_SHELL_VALUE_SIGNING_IN,I18N_SHELL_VALUE_CONNECTED,
                                                  I18N_SHELL_VALUE_RECONNECTING,I18N_SHELL_VALUE_ERROR_SIGN_IN,I18N_SHELL_VALUE_SIGNING_OUT};
            const UiSteamSync *y=&m->steam_sync;
            if(m->account==UI_ACCOUNT_READY&&y->state==UI_STEAM_SYNC_LOADING)   /* docs/STEAM_LIBRARY_SYNC.md: step x/6 */
                I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_SYNC_STEP,I18N_ARG_UINT("step",y->step?y->step:1),I18N_ARG_UINT("total",UI_STEAM_STEP_COUNT-1));
            else if(m->account==UI_ACCOUNT_READY&&y->state==UI_STEAM_SYNC_FAILED)put(value,capacity,I18N_SHELL_VALUE_SYNC_FAILED);
            else if(m->account==UI_ACCOUNT_READY&&m->steam_name[0])snprintf(value,capacity,"%s",m->steam_name);   /* B1, like Epic */
            else put(value,capacity,m->account>=0&&m->account<=UI_ACCOUNT_LOGOUT_PENDING?states[m->account]:states[0]);
        }
        else if(it->item==APP_ITEM_SET_TARGET&&m&&m->prefs.state!=UI_PREFS_LOADING){
            const char *where=i18n_text(m->prefs.default_target?I18N_SHELL_VALUE_TARGET_MISSING:I18N_SHELL_AUTO);
            for(uint32_t i=0;m->prefs.default_target&&i<m->target_count&&i<UI_TARGET_MAX;++i)
                if(m->targets[i].id==m->prefs.default_target)where=m->targets[i].label;
            snprintf(value,capacity,"%s",where);
        }else if(it->item==APP_ITEM_SET_RENDERER&&m&&m->prefs.state!=UI_PREFS_LOADING)
            put(value,capacity,m->prefs.renderer==UI_RENDERER_CPU?I18N_SHELL_VALUE_RENDERER_CPU:I18N_SHELL_AUTO);
        else if(it->item==APP_ITEM_SET_TILES&&m&&m->prefs.state!=UI_PREFS_LOADING)
            put(value,capacity,m->prefs.tiles==UI_TILES_AFTER_INSTALL?I18N_COMMON_YES:I18N_COMMON_NO);
        else if(it->item==APP_ITEM_SET_SYNC&&m&&m->prefs.state!=UI_PREFS_LOADING)
            put(value,capacity,m->prefs.sync_start?I18N_COMMON_YES:I18N_COMMON_NO);
        else if(it->item==APP_ITEM_SET_SGDB_AUTO&&m&&m->prefs.state!=UI_PREFS_LOADING)   /* new searches need the key */
            put(value,capacity,!m->prefs.sgdb_covers?I18N_COMMON_NO:m->sgdb_key==UI_SGDB_KEY_NONE?I18N_SHELL_VALUE_YES_NO_KEY:I18N_COMMON_YES);
        else if(it->item==APP_ITEM_SET_FAMILY&&m&&m->prefs.state!=UI_PREFS_LOADING)
            put(value,capacity,m->prefs.ext_flags&UI_EXT_HIDE_FAMILY?I18N_COMMON_NO:I18N_COMMON_YES);
        else if(it->item==APP_ITEM_SET_DLC_TAB&&m&&m->prefs.state!=UI_PREFS_LOADING)
            put(value,capacity,m->prefs.show_dlc_tab?I18N_COMMON_YES:I18N_COMMON_NO);
        else if(it->item==APP_ITEM_SET_APP_LANGUAGE)app_shell_app_language_text(i18n_preference(),value,capacity);
        else if(it->item==APP_ITEM_SET_SOUNDS&&m&&m->prefs.state!=UI_PREFS_LOADING)
            put(value,capacity,m->prefs.sounds_off?I18N_SHELL_VALUE_OFF:I18N_SHELL_VALUE_ON);
        else if(it->item==APP_ITEM_SET_FPS_LIMIT&&m&&m->prefs.state!=UI_PREFS_LOADING){
            static const unsigned short t[UI_FPS_LIMIT_PREF_COUNT]={I18N_FPS_VALUE_OFF,I18N_FPS_VALUE_30,I18N_FPS_VALUE_40,I18N_FPS_VALUE_60};
            put(value,capacity,t[m->prefs.fps_limit<UI_FPS_LIMIT_PREF_COUNT?m->prefs.fps_limit:0]);
        }else if(it->item==APP_ITEM_SET_HUD_CORNER&&m&&m->prefs.state!=UI_PREFS_LOADING){
            static const unsigned short t[UI_HUD_PREF_COUNT]={I18N_PERF_CORNER_TOP_LEFT,I18N_PERF_CORNER_TOP_RIGHT,I18N_PERF_CORNER_BOTTOM_LEFT,
                                                             I18N_PERF_CORNER_BOTTOM_RIGHT};
            put(value,capacity,t[m->prefs.hud_corner<UI_HUD_PREF_COUNT?m->prefs.hud_corner:0]);
        }else if(it->item==APP_ITEM_SET_HUD_SIZE&&m&&m->prefs.state!=UI_PREFS_LOADING)
            put(value,capacity,m->prefs.ext_flags&UI_EXT_HUD_XL?I18N_PERF_SIZE_XL:m->prefs.hud_small?I18N_PERF_SIZE_SMALL:I18N_PERF_SIZE_LARGE);
        else if(it->item==APP_ITEM_SET_SWITCH_KEYS&&m&&m->prefs.state!=UI_PREFS_LOADING){   /* 1.4.3 UX round (ui-perf.bin v2) */
            static const unsigned short t[UI_SWITCH_KEYS_COUNT]={I18N_SHELL_CONTROLS_SWITCH_PROFILE,I18N_SHELL_CONTROLS_PRESET_ARROWS,I18N_SHELL_CONTROLS_PRESET_WASD};
            put(value,capacity,t[m->prefs.switch_keys<UI_SWITCH_KEYS_COUNT?m->prefs.switch_keys:0]);
        }else if(it->item==APP_ITEM_SET_HZ&&m&&m->prefs.state!=UI_PREFS_LOADING)   /* 1.4.4 (ui-hz.bin) */
            put(value,capacity,m->prefs.refresh_120?I18N_SHELL_VALUE_ON:I18N_SHELL_VALUE_OFF);
        else if(it->item==APP_ITEM_SET_THEME&&m&&m->prefs.state!=UI_PREFS_LOADING){
            static const unsigned names[UI_THEME_COUNT]={I18N_SETTINGS_THEME_STEAM,I18N_SETTINGS_THEME_EPIC,I18N_SETTINGS_THEME_GOG,I18N_SETTINGS_THEME_CHRISTMAS};
            put(value,capacity,names[ui_prefs_theme(&m->prefs)]);
        }
        else if(it->item==APP_ITEM_SET_LIGHTBAR&&m&&m->prefs.state!=UI_PREFS_LOADING)   /* 1.4.5 (ui-ext.bin) */
            put(value,capacity,m->prefs.ext_flags&UI_EXT_LIGHTBAR_OFF?I18N_SHELL_VALUE_OFF:I18N_SHELL_VALUE_ON);
        else if(it->item==APP_ITEM_SET_LAN_WEB&&m)   /* 1.4.5: the server of this run */
            put(value,capacity,m->lan_web.state==UI_LAN_WEB_STOPPING?I18N_SETTINGS_LANWEB_STOPPING:m->lan_web.state==UI_LAN_WEB_ON?I18N_SHELL_VALUE_ON:I18N_SHELL_VALUE_OFF);
        else if(it->item==APP_ITEM_SET_CLOUD&&m&&m->prefs.state!=UI_PREFS_LOADING)
            put(value,capacity,m->prefs.cloud_unknown?I18N_SETTINGS_CLOUD_PAUSED:m->prefs.cloud_off?I18N_SHELL_VALUE_OFF:I18N_SHELL_VALUE_ON);   /* paused: unreadable */
        else if(it->item==APP_ITEM_SET_VERSION)
            I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_VERSION,I18N_ARG_STR("version",PS5PCGL_VERSION),I18N_ARG_STR("build",PS5PCGL_BUILD_ID));
        else if(it->item==APP_ITEM_SET_RUNTIME&&m)app_shell_runtime_text(m,value,capacity);
        else if(it->item==APP_ITEM_PLAY&&m&&play_runtime(s,m,value,capacity)){}   /* 1.4.3: the runtime job a start waits for */
        else if(it->item==APP_ITEM_VALVE_AUTO&&m)put(value,capacity,m->system.valve.off?I18N_SHELL_VALUE_OFF:I18N_SHELL_VALUE_ON);
        else if(it->item==APP_ITEM_VALVE_ROW&&m){
            const UiValveUpdate *v=&m->system.valve;
            if(m->system.job==UI_SYS_CMD_VALVE_INSTALL&&v->size)snprintf(value,capacity,"%u%%",(unsigned)(v->done*100/v->size));
            else if(*v->installed)snprintf(value,capacity,"%s",v->installed);
            else put(value,capacity,I18N_VALVE_NONE);
        }
        else if(it->item==APP_ITEM_VALVE_CHECK&&m&&m->system.job==UI_SYS_CMD_VALVE_CHECK)put(value,capacity,I18N_APP_UPDATE_VALUE_CHECKING);
        else if(it->item==APP_ITEM_SET_UPDATE&&m)app_shell_update_text(m,value,capacity);
        else if((it->item==APP_ITEM_RT_DOWNLOAD||it->item==APP_ITEM_LAUNCH_RUNTIME)&&m&&m->system.rt_zip){
            char size[32];app_shell_size_text(m->system.rt_zip,size);snprintf(value,capacity,"%s",size);}
        else if(it->item==APP_ITEM_SET_LANGUAGE&&m&&m->prefs.state!=UI_PREFS_LOADING)
            snprintf(value,capacity,"%s",m->language_label[0]?m->language_label:i18n_text(I18N_SHELL_AUTO));
        else if((it->item==APP_ITEM_TILE||it->item==APP_ITEM_TILE_REMOVE)&&m&&m->detail.game.appid==s->game_appid&&m->detail.tile)
            snprintf(value,capacity,"%s",m->detail.tile_busy?"…":app_shell_tile_text(m->detail.tile));
        else if(it->item==APP_ITEM_SET_COVERS&&m){
            const UiCoverBulk *c=&m->cover_bulk;uint32_t seen=c->done+c->failed;
            if(c->state==UI_BULK_RUNNING&&c->total)snprintf(value,capacity,"%u%% (%u/%u)",(unsigned)((uint64_t)(seen<c->total?seen:c->total)*100u/c->total),(unsigned)seen,(unsigned)c->total);
            else if(c->state==UI_BULK_RUNNING)put(value,capacity,I18N_SHELL_VALUE_PREPARING);
            else if(c->state==UI_BULK_DONE&&c->failed)I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_DONE_FAILED,I18N_ARG_UINT("count",c->failed));
            else if(c->state==UI_BULK_DONE)put(value,capacity,I18N_SHELL_VALUE_DONE);
            else if(c->state==UI_BULK_CANCELLED)I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_STOPPED,I18N_ARG_UINT("done",seen),I18N_ARG_UINT("total",c->total));
            else if(!it->enabled)put(value,capacity,I18N_COMMON_UNAVAILABLE);
        }
        else if(it->item==APP_ITEM_SET_CACHE&&m)
            put(value,capacity,m->cache_clear==UI_CLEAR_RUNNING?I18N_SHELL_VALUE_CLEARING:m->cache_clear==UI_CLEAR_DONE?I18N_SHELL_VALUE_CLEARED:
                m->cache_clear==UI_CLEAR_FAILED?I18N_SHELL_VALUE_NOT_ALL_REMOVED:!it->enabled?I18N_COMMON_UNAVAILABLE:NO_TEXT);
        else if(it->item==APP_ITEM_SET_DATA&&m){   /* docs/GAME_DATA_CLEANUP.md */
            const UiDataClean *d=&m->data_clean;char size[32];app_shell_size_text(d->freed,size);
            if(d->state==UI_DATA_CLEANING)I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_REMOVING,I18N_ARG_UINT("done",d->done<d->games?d->done:d->games),I18N_ARG_UINT("total",d->games));
            else if(d->state==UI_DATA_SCANNING)put(value,capacity,I18N_SHELL_VALUE_CHECKING);
            else if(d->state==UI_DATA_DONE&&d->failed)I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_FREED_PARTIAL,I18N_ARG_STR("size",size));
            else if(d->state==UI_DATA_DONE)I18N_FORMAT(value,capacity,I18N_SHELL_VALUE_FREED,I18N_ARG_STR("size",size));
            else if(!it->enabled)put(value,capacity,I18N_COMMON_UNAVAILABLE);
        }
        else if(it->item==APP_ITEM_SET_SGDB&&m)   /* never the key itself */
            put(value,capacity,m->sgdb_key==UI_SGDB_KEY_SAVED?I18N_SHELL_VALUE_KEY_SAVED:m->sgdb_key==UI_SGDB_KEY_NONE?I18N_SHELL_VALUE_KEY_NONE:
                m->sgdb_key==UI_SGDB_KEY_BUSY?I18N_SHELL_VALUE_SAVING:I18N_SHELL_VALUE_UNKNOWN);
        else if(!it->enabled&&it->item!=APP_ITEM_DLC_STATUS&&it->item!=APP_ITEM_PRESET_STATUS&&it->item!=APP_ITEM_PRESET_FILES_STATUS)
            put(value,capacity,I18N_COMMON_UNAVAILABLE);   /* the L2 / L3 state rows say it all */
    }
    return label;
}
int app_shell_updates_enabled(const UiModel *m,unsigned row)
{
    if(row==0)return m->updates.checking||m->updates.ready;
    if(row==2)return m->updates.count!=0;
    for(unsigned i=0;i<m->updates.count;++i)if(m->updates.games[i].selected)return 1;
    return 0;
}
unsigned app_shell_list_count(const AppShell *s,const Navigation *n,const UiModel *m)
{
    if(!s||!n||!n->ui2)return 0;
    if(n->view==NAV_GAME&&s->desc_open)return APP_DESC_ROWS;   /* tab "Opis": a scroll wheel, not the menu */
    if(n->view==NAV_GAME||n->view==NAV_CONTEXT||n->view==NAV_SETTINGS||n->view==NAV_SETTINGS_GROUP||n->view==NAV_CLOUD||n->view==NAV_LAUNCH||
       n->view==NAV_EPIC||n->view==NAV_ACCOUNTS||n->view==NAV_GOG)return s->item_count;
    if(n->view==NAV_DETAIL)return APP_HELP_ROWS;
    if(n->view==NAV_HELP_PAGE){const char *p[APP_HELP_PARAGRAPHS];unsigned c=app_shell_help_paragraphs(s->help_topic,p);return c?c:1u;}
    int edit=m&&(m->profile.state==UI_PROFILE_READY||m->profile.state==UI_PROFILE_SAVING);
    if(n->view==NAV_PROFILE)return edit?app_shell_profile_rows(m):0;
    if(n->view==NAV_GAME_PROFILE)return edit?app_shell_game_profile_rows(m):0;
    if(n->view==NAV_RUNTIME)return edit?app_shell_runtime_rows(m):0;
    if(n->view==NAV_CONFIG_FILES)return m?m->config_files:0;
    if(n->view==NAV_CONFIG_LINES)return m?m->config_lines:0;
    if(n->view==NAV_PICK)return edit?app_shell_pick_count(m,s->pick_kind):0;
    if(n->view==NAV_COVER)return app_shell_cover_rows(m);
    if(n->view==NAV_META)return app_shell_meta_rows(s,m);
    if(n->view==NAV_MAIN_MENU)return NAV_MAIN_COUNT;
    if(n->view==NAV_INSTALL)return m?m->target_count:0;
    if(n->view==NAV_DOWNLOADS)return m?(m->download_count<UI_DOWNLOAD_MAX?m->download_count:UI_DOWNLOAD_MAX)+(m->updates_feature==UI_FEATURE_READY):0;
    if(n->view==NAV_UPDATES)return UI_UPDATES_ACTIONS+(m?m->updates.count:0);
    if(n->view==NAV_CDN)return UI_CDN_ACTIONS+(m&&m->cdn_provider==s->cdn_provider+1?m->cdn.count:0);
    if(n->view==NAV_CONFIRM)return app_shell_confirm_choices(s->confirm_kind);
    if(n->view==NAV_LOGIN)return app_shell_steam_sync_row(m)?APP_LOGIN_BUTTONS:APP_LOGIN_SYNC;
    return 0;
}
void app_shell_refresh_ui(AppShell *s,Navigation *n,const UiModel *m)
{
    unsigned focus=n->exit_choice;
    AppMenuItem old={0};
    if(s->items_view==n->view&&focus<s->item_count)old=s->items[focus];
    build_items(s,n,m);
    nav_list(n,app_shell_list_count(s,n,m));
    if(old.item&&!(n->view==NAV_GAME&&s->desc_open))
        for(unsigned i=0;i<s->item_count;++i)if(s->items[i].item==old.item&&s->items[i].index==old.index){nav_focus(n,i);break;}
}
unsigned app_shell_confirm_choices(int kind){return kind==APP_CONFIRM_VALVE?3u:kind==APP_CONFIRM_UNINSTALL||kind==APP_CONFIRM_LOCAL_DELETE?APP_CONFIRM_REMOVE_CHOICES:2u;}
/* "2,4 GB" / "512 MB" (i18n_bytes: 1024-based, rounded, decimal separator of the language; app_shell links no widgets). */
void app_shell_size_text(uint64_t bytes,char out[32]){(void)i18n_bytes(bytes,out,32);}
/* ---- 2026-12-13: "Runtime" / "Aktualizacja aplikacji" (UiModel.system, system_update.c) ---- */
void app_shell_system_error(int error_class,int code,char *out,size_t capacity)
{
    static const unsigned short keys[UI_SYSERR_OTHER]={NO_TEXT,I18N_APP_UPDATE_ERROR_NETWORK,I18N_APP_UPDATE_ERROR_SPACE,I18N_APP_UPDATE_ERROR_CHECKSUM,
        I18N_APP_UPDATE_ERROR_LIMIT,I18N_APP_UPDATE_ERROR_CANCELLED,I18N_APP_UPDATE_ERROR_BUSY};
    if(!out||!capacity)return;
    if(error_class>UI_SYSERR_NONE&&error_class<UI_SYSERR_OTHER)put(out,capacity,keys[error_class]);
    else I18N_FORMAT(out,capacity,I18N_APP_UPDATE_ERROR_OTHER,I18N_ARG_INT("code",code));
}
static unsigned percent_of(uint64_t done,uint64_t total){return total?(unsigned)((done<total?done:total)*100u/total):0u;}
void app_shell_runtime_text(const UiModel *m,char *out,size_t capacity)
{
    if(!out||!capacity)return;
    out[0]=0;if(!m)return;
    const UiSysUpdate *y=&m->system;char size[32],reason[48];
    if(y->rt_state==UI_RTF_OK&&(y->restart_pending&UI_RESTART_RUNTIME)){put(out,capacity,I18N_RUNTIME_FETCH_VALUE_RESTART);return;}   /* used after it */
    switch(y->rt_state){
    case UI_RTF_OK:I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_VALUE_READY,I18N_ARG_STR("version",y->rt_version));break;
    case UI_RTF_MISSING:app_shell_size_text(y->rt_zip,size);I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_VALUE_MISSING,I18N_ARG_STR("size",size));break;
    case UI_RTF_CORRUPT:put(out,capacity,I18N_RUNTIME_FETCH_VALUE_CORRUPT);break;
    case UI_RTF_OTHER:put(out,capacity,I18N_RUNTIME_FETCH_VALUE_OTHER);break;
    case UI_RTF_UNAVAILABLE:put(out,capacity,y->data_access.stage?I18N_STATE_STORAGE_NO_DATA:I18N_RUNTIME_FETCH_VALUE_UNAVAILABLE);break;
    case UI_RTF_CANCELLED:put(out,capacity,I18N_RUNTIME_FETCH_VALUE_CANCELLED);break;
    case UI_RTF_FAILED:app_shell_system_error(y->rt_error_class,y->rt_error,reason,sizeof(reason));
        I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_VALUE_FAILED,I18N_ARG_STR("reason",reason));break;
    case UI_RTF_RUNNING:{   /* stages of runtime_fetch_run (RUNTIME_FETCH_STAGE_*: 2 space, 3 download, 4 extract, 5 verify, 6.. commit) */
        unsigned pct=percent_of(y->rt_done,y->rt_total);
        if(y->rt_stage==2)put(out,capacity,I18N_RUNTIME_FETCH_VALUE_SPACE);
        else if(y->rt_stage==3)I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_VALUE_DOWNLOAD,I18N_ARG_UINT("percent",pct));
        else if(y->rt_stage==4)I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_VALUE_EXTRACT,I18N_ARG_UINT("percent",pct));
        else if(y->rt_stage==5)I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_VALUE_VERIFY,I18N_ARG_UINT("percent",pct));
        else if(y->rt_stage>=6)put(out,capacity,I18N_RUNTIME_FETCH_VALUE_FINISH);
        else put(out,capacity,I18N_RUNTIME_FETCH_VALUE_CHECKING);
        break;}
    default:put(out,capacity,I18N_RUNTIME_FETCH_VALUE_CHECKING);break;   /* UNKNOWN (start-up check pending), CHECKING */
    }
}
/* 1.4.3: the runtime job on every screen (top bar, Play row, launch screen). Stages of runtime_fetch_run (RUNTIME_FETCH_STAGE_*:
 * 1 check, 2 space, 3 download, 4 extract, 5 verify, 6.. commit and cleanup); rt_part 2 = the Windows template's bytes. */
int app_shell_runtime_line(const UiModel *m,int compact,char *out,size_t capacity,float *fraction)
{
    if(fraction)*fraction=-1.0f;
    if(!out||!capacity)return APP_RT_LINE_NONE;
    out[0]=0;
    if(!m||m->system.feature!=UI_FEATURE_READY)return APP_RT_LINE_NONE;
    const UiSysUpdate *y=&m->system;
    if(y->rt_state==UI_RTF_RUNNING){
        int stage=y->rt_stage,bytes=y->rt_total&&(stage==1||stage==3||stage==4||stage==5);
        unsigned pct=percent_of(y->rt_done,y->rt_total);
        if(bytes&&fraction)*fraction=(float)pct/100.0f;
        char done[32],total[32];
        if(stage==3&&y->rt_total&&compact<2){app_shell_size_text(y->rt_done<y->rt_total?y->rt_done:y->rt_total,done);app_shell_size_text(y->rt_total,total);}
        if(compact){
            if(stage==3&&y->rt_total&&compact<2)I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_BAR_SHORT_BYTES,I18N_ARG_UINT("percent",pct),I18N_ARG_STR("done",done),I18N_ARG_STR("total",total));
            else if(bytes)I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_BAR_SHORT,I18N_ARG_UINT("percent",pct));
            else put(out,capacity,I18N_RUNTIME_FETCH_BAR_SHORT_BUSY);
        }else if(stage==3&&y->rt_total)
            I18N_FORMAT(out,capacity,y->rt_part==2?I18N_RUNTIME_FETCH_BAR_TEMPLATE:I18N_RUNTIME_FETCH_BAR_DOWNLOAD,I18N_ARG_UINT("percent",pct),
                        I18N_ARG_STR("done",done),I18N_ARG_STR("total",total));
        else if(bytes)I18N_FORMAT(out,capacity,stage==1?I18N_RUNTIME_FETCH_BAR_CHECK:stage==4?I18N_RUNTIME_FETCH_BAR_INSTALL:I18N_RUNTIME_FETCH_BAR_VERIFY,
                                   I18N_ARG_UINT("percent",pct));
        else put(out,capacity,stage>=6?I18N_RUNTIME_FETCH_BAR_FINISH:I18N_RUNTIME_FETCH_BAR_PREPARE);
        return APP_RT_LINE_RUNNING;
    }
    char reason[48];
    if((y->restart_pending&UI_RESTART_RUNTIME)&&!y->restart_requested){
        /* 1.4.3 review: an install that failed after its commit also asks for the restart (its recovery) - never "to finish" */
        if(app_shell_runtime_recover(m)){
            if(compact)put(out,capacity,compact>=2?I18N_RUNTIME_FETCH_BAR_SHORT_FAILED:I18N_RUNTIME_FETCH_BAR_SHORT_RECOVER);   /* 2: the shortest */
            else{app_shell_system_error(y->rt_end_class,y->rt_end_error,reason,sizeof(reason));
                 I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_BAR_RECOVER,I18N_ARG_STR("reason",reason));}
            return APP_RT_LINE_RECOVER;
        }
        put(out,capacity,compact?I18N_RUNTIME_FETCH_BAR_SHORT_RESTART:I18N_RUNTIME_FETCH_BAR_RESTART);return APP_RT_LINE_RESTART;}
    if(m->system_rt_ended==UI_RT_ENDED_READY){put(out,capacity,compact?I18N_RUNTIME_FETCH_BAR_SHORT_READY:I18N_RUNTIME_FETCH_BAR_READY);return APP_RT_LINE_READY;}
    if(m->system_rt_ended==UI_RT_ENDED_FAILED){
        if(compact)put(out,capacity,I18N_RUNTIME_FETCH_BAR_SHORT_FAILED);
        else{app_shell_system_error(y->rt_end_class,y->rt_end_error,reason,sizeof(reason));
             I18N_FORMAT(out,capacity,I18N_RUNTIME_FETCH_BAR_FAILED,I18N_ARG_STR("reason",reason));}
        return APP_RT_LINE_FAILED;
    }
    return APP_RT_LINE_NONE;
}
/* The Play row's value: the runtime job (any game waits for it) or the restart it needs; how it ended only for the game that asked. */
static int play_runtime(const AppShell *s,const UiModel *m,char *value,size_t capacity)
{
    int k=app_shell_runtime_line(m,1,value,capacity,NULL);
    if((k==APP_RT_LINE_READY||k==APP_RT_LINE_FAILED)&&s->runtime_for!=s->game_appid){value[0]=0;k=APP_RT_LINE_NONE;}
    return k!=APP_RT_LINE_NONE;
}
int app_shell_runtime_recover(const UiModel *m)
{
    const UiSysUpdate *y=&m->system;
    return (y->restart_pending&UI_RESTART_RUNTIME)&&y->rt_end_state==UI_RTF_FAILED&&y->rt_end_recover;
}
int app_shell_launch_runtime(const AppShell *s,const UiModel *m)
{
    if(!s||!m||m->system.feature!=UI_FEATURE_READY)return APP_RT_LINE_NONE;
    const UiLaunch *l=&m->launch;const UiSysUpdate *y=&m->system;
    if(l->state!=UI_LAUNCH_FAILED||(l->error!=UI_LAUNCH_E_RUNTIME_MISSING&&l->error!=UI_LAUNCH_E_RUNTIME_DAMAGED))return APP_RT_LINE_NONE;
    if(y->rt_state==UI_RTF_RUNNING)return APP_RT_LINE_RUNNING;   /* whoever started it: this game waits for it */
    if(!s->runtime_for||s->runtime_for!=l->appid)return APP_RT_LINE_NONE;
    if(y->restart_pending&UI_RESTART_RUNTIME)return app_shell_runtime_recover(m)?APP_RT_LINE_RECOVER:APP_RT_LINE_RESTART;
    /* 1.4.3 review: the end of the job asked here (rt_end_*: a state check afterwards keeps it), not of an older one */
    if(y->rt_end_seq==s->runtime_seq)return APP_RT_LINE_NONE;
    if(y->rt_end_state==UI_RTF_OK)return APP_RT_LINE_READY;       /* stays until the screen closes or the game starts again */
    if(y->rt_end_state==UI_RTF_FAILED)return APP_RT_LINE_FAILED;
    return APP_RT_LINE_NONE;                                      /* cancelled: the plain failure with "Pobierz runtime" again */
}
void app_shell_update_text(const UiModel *m,char *out,size_t capacity)
{
    if(!out||!capacity)return;
    out[0]=0;if(!m)return;
    const UiSysUpdate *y=&m->system;char reason[48];
    if(y->resume_error&&!y->busy){put(out,capacity,I18N_APP_UPDATE_VALUE_RESUME_FAILED);return;}   /* the swap of the last start */
    /* the version left on the disk waits for the restart: kept over later checks (its own field) */
    if(((y->restart_pending&UI_RESTART_APP)||y->version_mismatch)&&y->up_installed[0]&&!y->busy&&y->up_state!=UI_UPD_AVAILABLE){
        I18N_FORMAT(out,capacity,I18N_APP_UPDATE_VALUE_RESTART,I18N_ARG_STR("version",y->up_installed));return;}
    switch(y->up_state){
    case UI_UPD_UNAVAILABLE:put(out,capacity,y->data_access.stage?I18N_STATE_STORAGE_NO_DATA:I18N_APP_UPDATE_VALUE_UNAVAILABLE);break;
    case UI_UPD_CHECKING:put(out,capacity,I18N_APP_UPDATE_VALUE_CHECKING);break;
    case UI_UPD_CURRENT:I18N_FORMAT(out,capacity,I18N_APP_UPDATE_VALUE_CURRENT,I18N_ARG_STR("version",y->up_current[0]?y->up_current:PS5PCGL_VERSION));break;
    case UI_UPD_AVAILABLE:I18N_FORMAT(out,capacity,I18N_APP_UPDATE_VALUE_AVAILABLE,I18N_ARG_STR("version",y->up_version));break;
    case UI_UPD_FAILED:case UI_UPD_JOB_FAILED:app_shell_system_error(y->up_error_class,y->up_error,reason,sizeof(reason));
        I18N_FORMAT(out,capacity,I18N_APP_UPDATE_VALUE_FAILED,I18N_ARG_STR("reason",reason));break;
    case UI_UPD_INSTALLING:   /* APP_UPDATE_STAGE_DOWNLOAD (2) / UNPACK (3) with bytes; backup and swap without */
        if(y->up_total&&(y->up_stage==2||y->up_stage==3))I18N_FORMAT(out,capacity,I18N_APP_UPDATE_VALUE_INSTALLING,I18N_ARG_UINT("percent",percent_of(y->up_done,y->up_total)));
        else put(out,capacity,I18N_APP_UPDATE_VALUE_WORKING);
        break;
    case UI_UPD_ROLLING_BACK:put(out,capacity,I18N_APP_UPDATE_VALUE_ROLLING_BACK);break;
    case UI_UPD_INSTALLED:case UI_UPD_ROLLED_BACK:I18N_FORMAT(out,capacity,I18N_APP_UPDATE_VALUE_RESTART,I18N_ARG_STR("version",y->up_installed));break;
    default:put(out,capacity,I18N_APP_UPDATE_VALUE_IDLE);break;
    }
}
int app_shell_runtime_needed(const UiModel *m)
{
    if(!m||m->system.feature!=UI_FEATURE_READY||(m->runtime!=UI_RUNTIME_MISSING&&m->runtime!=UI_RUNTIME_OUTDATED))return 0;
    int st=m->system.rt_state;   /* OK / OTHER: the pinned runtime is there (a download would not help); UNAVAILABLE: no /data */
    if(m->system.restart_pending&UI_RESTART_RUNTIME)return 0;   /* installed: the restart selects it */
    return st!=UI_RTF_OK&&st!=UI_RTF_OTHER&&st!=UI_RTF_UNAVAILABLE;
}
int app_shell_runtime_reminder(const AppShell *s,const UiModel *m)
{
    if(!s||!app_shell_runtime_needed(m))return 0;
    const UiSysUpdate *y=&m->system;
    return (s->runtime_attempted||y->rt_end_state==UI_RTF_CANCELLED||y->rt_end_state==UI_RTF_FAILED)&&
           y->rt_state!=UI_RTF_RUNNING&&!y->restart_pending&&!y->restart_requested;
}
/* Steam's online bit is provider-specific. Epic/GOG publish a live session after login or refresh;
 * synchronized_at is set only by a successful library request in this run, never by loading the cache. */
static int runtime_online(const UiModel *m)
{
    const UiEpic *e=&m->epic;const UiGog *g=&m->gog;
    if(m->online&&m->account!=UI_ACCOUNT_LOGOUT_PENDING)return 1;
    if(e->feature==UI_FEATURE_READY&&e->state==UI_EPIC_SIGNED_IN&&e->phase!=UI_EPIC_PHASE_LOGOUT&&
       !e->error&&e->sync!=UI_EPIC_SYNC_FAILED&&(e->session_ready||(e->sync==UI_EPIC_SYNC_READY&&e->synchronized_at)))return 1;
    if(g->feature==UI_FEATURE_READY&&g->state==UI_EPIC_SIGNED_IN&&g->phase!=UI_GOG_PHASE_LOGOUT&&
       !g->error&&g->sync!=UI_GOG_SYNC_FAILED&&(g->session_ready||(g->sync==UI_GOG_SYNC_READY&&g->synchronized_at)))return 1;
    /* Local games only: reuse the GitHub check. A reconnecting or cached account is not a local-only setup. */
    if((m->providers&~(1u<<PROVIDER_LOCAL))||(!m->providers&&!m->local.ready))return 0;
    if((m->account!=UI_ACCOUNT_SIGNED_OUT&&m->account!=UI_ACCOUNT_ERROR)||
       (e->feature==UI_FEATURE_READY&&ui_epic_known(e))||(g->feature==UI_FEATURE_READY&&ui_gog_known(g)))return 0;
    return m->system.up_state==UI_UPD_CURRENT||m->system.up_state==UI_UPD_AVAILABLE;
}
/* Start also shows the library. A refusal, manual job or space warning spends this start's attempt. */
static void runtime_auto(AppShell *s,Navigation *n,const UiModel *m,AppActions *a)
{
    const UiSysUpdate *y=&m->system;
    int running=y->job==UI_SYS_CMD_RUNTIME_AUTO&&y->rt_state==UI_RTF_RUNNING&&y->can_cancel;
    if(n->view==NAV_CONFIRM&&s->confirm_kind==APP_CONFIRM_RUNTIME_AUTO&&!running){
        nav_back(n);s->confirm_kind=APP_CONFIRM_NONE;
    }
    if(!may_interrupt(n->view)||n->view==NAV_LAUNCH||m->launch.state!=UI_LAUNCH_IDLE||a->intent_count||a->text_field||a->logout)return;
    if(running&&!s->runtime_informed&&y->rt_stage>=3){   /* download: worker's space check passed */
        nav_open(n,NAV_CONFIRM);
        if(n->view==NAV_CONFIRM){s->confirm_kind=APP_CONFIRM_RUNTIME_AUTO;s->confirm_appid=0;s->runtime_informed=1;}
        return;
    }
    if(s->runtime_attempted||y->rt_end_seq||ui_system_blocks_launch(y)||!app_shell_runtime_needed(m)||
       (y->rt_state!=UI_RTF_MISSING&&y->rt_state!=UI_RTF_CORRUPT)||
       (m->library!=UI_LIBRARY_READY&&m->library!=UI_LIBRARY_EMPTY))return;
    if(!runtime_online(m))return;
    if(y->rt_auto_error&&y->rt_auto_error!=UI_SYSERR_SPACE)return;
    s->runtime_attempted=1;
    if(y->rt_auto_error==UI_SYSERR_SPACE)a->notice=UI_NOTICE_NO_SPACE;
    else add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD_RUNTIME_AUTO);
}
uint32_t app_shell_game(const AppShell *s,const Navigation *n)
{
    if(!s||!n||!n->ui2)return 0;
    if(n->view==NAV_GAME||n->view==NAV_INSTALL)return s->offline_pick.id&&n->view==NAV_INSTALL?0:s->game_appid;
    if(n->view==NAV_REPORT)return s->report_mode==ISSUE_REPORT_BUG?0:s->game_appid;
    if(n->view==NAV_CONFIRM&&(s->confirm_kind==APP_CONFIRM_UNINSTALL||s->confirm_kind==APP_CONFIRM_TILE_REMOVE||s->confirm_kind==APP_CONFIRM_SIGN_IN||
                              s->confirm_kind==APP_CONFIRM_WINDOWS_RESET||s->confirm_kind==APP_CONFIRM_BRANCH))
        return s->confirm_appid?s->confirm_appid:s->game_appid;
    if(n->view==NAV_CONTEXT&&(s->menu_kind==APP_MENU_MANAGE||s->menu_kind==APP_MENU_LIBRARY||s->menu_kind==APP_MENU_DLC||s->menu_kind==APP_MENU_BRANCH||s->menu_kind==APP_MENU_ONLINE||APP_MENU_IS_PRESET(s->menu_kind)))
        return s->game_appid;
    if(profile_view(n->view)||n->view==NAV_COVER||n->view==NAV_META)return s->game_appid;
    /* Any other dialog over a game's screen (Options menu, a confirmation): the screen under it still shows that game -
     * without it the bridge dropped the details and "Wczytywanie…" spun under the menu (PS5 trial 2026-10-29). */
    if(nav_view_is_overlay(n->view)&&n->depth){unsigned under=n->history[n->depth-1].view;
        if(under==NAV_GAME||under==NAV_INSTALL||profile_view(under)||under==NAV_COVER||under==NAV_META)return s->game_appid;}
    return 0;
}
unsigned app_shell_meta_rows(const AppShell *s,const UiModel *m)
{
    if(!s||!m||m->meta.appid!=s->game_appid||m->meta.state!=UI_META_READY)return 0;
    return m->meta.count<UI_META_RESULTS?m->meta.count:UI_META_RESULTS;
}
unsigned app_shell_cover_rows(const UiModel *m)
{
    if(!m||!m->cover_pick.appid)return 0;
    unsigned count=m->cover_pick.count<UI_PICK_COVERS?m->cover_pick.count:UI_PICK_COVERS;
    int ended=m->cover_pick.state==UI_PICK_READY||m->cover_pick.state==UI_PICK_FAILED;
    return (ended||m->cover_pick.custom?count+1u:count)+(app_shell_cover_search_row(m)>=0);
}
int app_shell_cover_search_row(const UiModel *m)
{
    if(!m||!m->cover_pick.appid||GAME_ID_IS_STEAM(m->cover_pick.appid)||m->sgdb_key!=UI_SGDB_KEY_SAVED||
       !(m->cover_pick.state==UI_PICK_READY||m->cover_pick.state==UI_PICK_FAILED))return -1;
    unsigned count=m->cover_pick.count<UI_PICK_COVERS?m->cover_pick.count:UI_PICK_COVERS;
    return (int)count+1;   /* after "Przywróć okładkę" (always there once the listing ended) */
}
const char *app_shell_cover_kind_label(int kind)
{
    static const unsigned short labels[UI_PICK_KIND_COUNT]={I18N_SHELL_COVER_KIND_COVER_2X,I18N_SHELL_COVER_KIND_COVER,I18N_SHELL_COVER_KIND_STORE,
        I18N_SHELL_COVER_KIND_HEADER,I18N_SHELL_COVER_KIND_CAPSULE,I18N_SHELL_COVER_KIND_BACKGROUND,I18N_SHELL_COVER_KIND_SGDB};
    return kind>=0&&kind<UI_PICK_KIND_COUNT?tx(labels[kind]):"";
}
static int key_chars_valid(const char *t)
{
    size_t n=strlen(t);if(n<UI_SGDB_KEY_MIN_CHARS||n>UI_SGDB_KEY_MAX_CHARS)return 0;
    for(size_t i=0;i<n;++i){char c=t[i];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')))return 0;}
    return 1;
}

/* ---------- key picker and profile rows (pure tables) ---------- */
/* label NULL: catalogue text (key_text: named keys, mouse buttons); else the key's own name (letters, F1, Enter). */
static const struct { uint16_t binding; const char *label; } keys[NAV_KEY_MAX]={
    {'A',"A"},{'B',"B"},{'C',"C"},{'D',"D"},{'E',"E"},{'F',"F"},{'G',"G"},{'H',"H"},{'I',"I"},{'J',"J"},{'K',"K"},
    {'L',"L"},{'M',"M"},{'N',"N"},{'O',"O"},{'P',"P"},{'Q',"Q"},{'R',"R"},{'S',"S"},{'T',"T"},{'U',"U"},{'V',"V"},
    {'W',"W"},{'X',"X"},{'Y',"Y"},{'Z',"Z"},{'0',"0"},{'1',"1"},{'2',"2"},{'3',"3"},{'4',"4"},{'5',"5"},{'6',"6"},
    {'7',"7"},{'8',"8"},{'9',"9"},{0x70,"F1"},{0x71,"F2"},{0x72,"F3"},{0x73,"F4"},{0x74,"F5"},{0x75,"F6"},{0x76,"F7"},
    {0x77,"F8"},{0x78,"F9"},{0x79,"F10"},{0x7a,"F11"},{0x7b,"F12"},{0x20,NULL},{0x0d,"Enter"},{0x1b,"Esc"},
    {0x09,"Tab"},{0x10,"Shift"},{0x11,"Ctrl"},{0x12,"Alt"},{0x08,"Backspace"},{0x26,NULL},{0x28,NULL},
    {0x25,NULL},{0x27,NULL},{0x21,"PgUp"},{0x22,"PgDn"},{GAME_BIND_MOUSE_LEFT,NULL},
    {GAME_BIND_MOUSE_RIGHT,NULL},{GAME_BIND_MOUSE_MIDDLE,NULL},{GAME_BIND_NONE,NULL},
    /* Runtime .6 (mouse_wheel): its own last row, shown only when the installed runtime declares it (app_shell_key_count).
     * Short like "Mysz L": G/D/L/P = góra, dół, lewo, prawo (the row value says it in full, app_shell_binding_label). */
    {GAME_BIND_MOUSE_X1,NULL},{GAME_BIND_MOUSE_X2,NULL},{GAME_BIND_MOUSE_WHEEL_UP,NULL},
    {GAME_BIND_MOUSE_WHEEL_DOWN,NULL},{GAME_BIND_MOUSE_WHEEL_LEFT,NULL},
    {GAME_BIND_MOUSE_WHEEL_RIGHT,NULL}};
uint16_t app_shell_key_binding(unsigned i){return i<NAV_KEY_MAX?keys[i].binding:GAME_BIND_NONE;}
static unsigned key_text(uint16_t binding)
{
    switch(binding){
    case 0x20:return I18N_SHELL_KEY_SPACE;case 0x26:return I18N_SHELL_KEY_UP;case 0x28:return I18N_SHELL_KEY_DOWN;
    case 0x25:return I18N_SHELL_KEY_LEFT;case 0x27:return I18N_SHELL_KEY_RIGHT;
    case GAME_BIND_MOUSE_LEFT:return I18N_SHELL_KEY_MOUSE_LEFT;case GAME_BIND_MOUSE_RIGHT:return I18N_SHELL_KEY_MOUSE_RIGHT;
    case GAME_BIND_MOUSE_MIDDLE:return I18N_SHELL_KEY_MOUSE_MIDDLE;case GAME_BIND_NONE:return I18N_SHELL_KEY_NONE;
    case GAME_BIND_MOUSE_X1:return I18N_SHELL_KEY_MOUSE_X1;case GAME_BIND_MOUSE_X2:return I18N_SHELL_KEY_MOUSE_X2;
    case GAME_BIND_MOUSE_WHEEL_UP:return I18N_SHELL_KEY_WHEEL_UP;case GAME_BIND_MOUSE_WHEEL_DOWN:return I18N_SHELL_KEY_WHEEL_DOWN;
    case GAME_BIND_MOUSE_WHEEL_LEFT:return I18N_SHELL_KEY_WHEEL_LEFT;case GAME_BIND_MOUSE_WHEEL_RIGHT:return I18N_SHELL_KEY_WHEEL_RIGHT;
    default:return NO_TEXT;
    }
}
const char *app_shell_key_label(unsigned i){return i>=NAV_KEY_MAX?"":keys[i].label?keys[i].label:tx(key_text(keys[i].binding));}
int app_shell_key_index(uint16_t binding)
{
    for(unsigned i=0;i<NAV_KEY_MAX;++i)if(keys[i].binding==binding)return (int)i;
    return -1;
}
unsigned app_shell_key_count(const UiModel *m)
{
    return m&&m->runtime_caps_known&&(m->runtime_caps&UI_RUNTIME_CAP_MOUSE_WHEEL)?NAV_KEY_MAX:NAV_KEY_COUNT;
}
void app_shell_binding_label(uint16_t binding,char *out,size_t capacity)
{
    if(!out||!capacity)return;
    if(binding==GAME_BIND_NONE){snprintf(out,capacity,"—");return;}
    if(binding==GAME_BIND_MOUSE_LEFT){put(out,capacity,I18N_SHELL_BINDING_MOUSE_LEFT);return;}
    if(binding==GAME_BIND_MOUSE_RIGHT){put(out,capacity,I18N_SHELL_BINDING_MOUSE_RIGHT);return;}
    if(binding==GAME_BIND_MOUSE_MIDDLE){put(out,capacity,I18N_SHELL_BINDING_MOUSE_MIDDLE);return;}
    if(game_binding_mouse_wheel(binding)){
        static const unsigned short more[]={I18N_SHELL_BINDING_MOUSE_X1,I18N_SHELL_BINDING_MOUSE_X2,I18N_SHELL_BINDING_WHEEL_UP,I18N_SHELL_BINDING_WHEEL_DOWN,
            I18N_SHELL_BINDING_WHEEL_LEFT,I18N_SHELL_BINDING_WHEEL_RIGHT};
        put(out,capacity,more[binding-GAME_BIND_MOUSE_X1]);return;
    }
    int i=app_shell_key_index(binding);
    if(i>=0)snprintf(out,capacity,"%s",app_shell_key_label((unsigned)i));
    else snprintf(out,capacity,"VK 0x%02X",(unsigned)binding);
}
const char *app_shell_profile_row(const UiModel *m,unsigned row,char *value,size_t capacity)
{
    static const unsigned short fixed[APP_PROFILE_FIXED]={I18N_SHELL_CONTROLS_MODE,I18N_SHELL_CONTROLS_PRESET,I18N_SHELL_CONTROLS_MOUSE,
        I18N_SHELL_CONTROLS_SPEED,I18N_SHELL_CONTROLS_DEADZONE,I18N_SHELL_CONTROLS_TRIGGER_DEADZONE,I18N_SHELL_CONTROLS_RUMBLE};
    static const unsigned short binds[UI_BIND_COUNT]={I18N_SHELL_BUTTON_CROSS,I18N_SHELL_BUTTON_CIRCLE,I18N_SHELL_BUTTON_SQUARE,I18N_SHELL_BUTTON_TRIANGLE,
        I18N_SHELL_BUTTON_L1,I18N_SHELL_BUTTON_R1,I18N_SHELL_BUTTON_L2,I18N_SHELL_BUTTON_R2,I18N_SHELL_BUTTON_L3,I18N_SHELL_BUTTON_R3,
        I18N_SHELL_BUTTON_DPAD_UP,I18N_SHELL_BUTTON_DPAD_DOWN,I18N_SHELL_BUTTON_DPAD_LEFT,I18N_SHELL_BUTTON_DPAD_RIGHT,I18N_SHELL_BUTTON_OPTIONS,
        I18N_SHELL_BUTTON_CREATE,I18N_SHELL_BUTTON_TOUCHPAD,
        I18N_SHELL_BUTTON_LSTICK_UP,I18N_SHELL_BUTTON_LSTICK_DOWN,I18N_SHELL_BUTTON_LSTICK_LEFT,I18N_SHELL_BUTTON_LSTICK_RIGHT,
        I18N_SHELL_BUTTON_RSTICK_UP,I18N_SHELL_BUTTON_RSTICK_DOWN,I18N_SHELL_BUTTON_RSTICK_LEFT,I18N_SHELL_BUTTON_RSTICK_RIGHT};
    static const unsigned short modes[]={I18N_SHELL_CONTROLS_MODE_XBOX,I18N_SHELL_CONTROLS_MODE_DUALSENSE,I18N_SHELL_CONTROLS_MODE_KEYBOARD,I18N_SHELL_CONTROLS_MODE_MIXED,
        I18N_SHELL_CONTROLS_MODE_PLAYSTATION};
    static const unsigned short presets[]={I18N_SHELL_CONTROLS_PRESET_CUSTOM,I18N_SHELL_CONTROLS_MODE_XBOX,I18N_SHELL_CONTROLS_PRESET_WASD,I18N_SHELL_CONTROLS_PRESET_ARROWS};
    static const unsigned short mice[]={I18N_SHELL_CONTROLS_MOUSE_OFF,I18N_SHELL_CONTROLS_MOUSE_LEFT,I18N_SHELL_CONTROLS_MOUSE_RIGHT};
    static const unsigned short extra[APP_PROFILE_ALL_ROWS-APP_PROFILE_ROWS]={I18N_SHELL_CONTROLS_TRIGGER_RUMBLE,I18N_SHELL_CONTROLS_TRIGGER_RESISTANCE,
        I18N_SHELL_CONTROLS_LIGHT_BAR,I18N_SHELL_CONTROLS_SWITCH_KEYS,I18N_SHELL_CONTROLS_PLAYERS,I18N_PAD_SWITCH_ROW};
    if(value&&capacity)value[0]=0;
    if(row>=APP_PROFILE_ALL_ROWS)return "";
    const char *label=tx(row<APP_PROFILE_FIXED?fixed[row]:row<APP_PROFILE_ROWS?binds[row-APP_PROFILE_FIXED]:extra[row-APP_PROFILE_ROWS]);
    if(!m||!value||!capacity)return label;
    const UiProfileEdit *p=&m->profile;
    if(row==APP_PROFILE_MODE){
        /* No player's choice: the per-game default (DualSense only for games with native support on a DualSense runtime). */
        static const unsigned short automatic[]={I18N_SHELL_CONTROLS_AUTO_XBOX,I18N_SHELL_CONTROLS_AUTO_DUALSENSE,I18N_SHELL_CONTROLS_AUTO_KEYBOARD,
            I18N_SHELL_CONTROLS_AUTO_MIXED};
        if(p->input_auto)put(value,capacity,p->auto_mode<4?automatic[p->auto_mode]:I18N_SHELL_AUTO);
        else snprintf(value,capacity,"%s",p->mode<5?tx(modes[p->mode]):"?");
    }
    else if(row==APP_PROFILE_PRESET)snprintf(value,capacity,"%s",p->preset<4?tx(presets[p->preset]):"?");
    else if(row==APP_PROFILE_MOUSE)snprintf(value,capacity,"%s",p->mouse_stick<3?tx(mice[p->mouse_stick]):"?");
    else if(row==APP_PROFILE_SPEED)snprintf(value,capacity,"%u px/s",(unsigned)p->mouse_speed);
    else if(row==APP_PROFILE_DEADZONE||row==APP_PROFILE_TRIGGER){
        unsigned v=row==APP_PROFILE_DEADZONE?p->deadzone:p->trigger_deadzone;
        if(v)snprintf(value,capacity,"%u%%",v);else put(value,capacity,I18N_SHELL_CONTROLS_AS_GAME);
    }
    else if(row==APP_PROFILE_RUMBLE){
        if(p->rumble>=100u)put(value,capacity,I18N_SHELL_CONTROLS_AS_GAME);else if(!p->rumble)put(value,capacity,I18N_SHELL_CONTROLS_OFF);
        else snprintf(value,capacity,"%u%%",(unsigned)p->rumble);
    }
    else if(row==APP_PROFILE_TRIGGER_RUMBLE||row==APP_PROFILE_TRIGGER_RESISTANCE){
        unsigned v=row==APP_PROFILE_TRIGGER_RUMBLE?p->trigger_rumble:p->trigger_resistance;
        if(v)snprintf(value,capacity,"%u%%",v);else put(value,capacity,I18N_SHELL_CONTROLS_OFF);
    }
    else if(row==APP_PROFILE_LIGHT_BAR){   /* game_light_bar_label (game_profile.c is not linked into the UI tests) */
        static const unsigned short t[GAME_LIGHT_COUNT]={I18N_SHELL_CONTROLS_LIGHT_CONSOLE,I18N_SHELL_CONTROLS_LIGHT_BLUE,I18N_SHELL_CONTROLS_LIGHT_RED,
            I18N_SHELL_CONTROLS_LIGHT_GREEN,I18N_SHELL_CONTROLS_LIGHT_ORANGE,I18N_SHELL_CONTROLS_LIGHT_PINK,I18N_SHELL_CONTROLS_LIGHT_TURQUOISE,I18N_SHELL_CONTROLS_LIGHT_OFF};
        snprintf(value,capacity,"%s",p->light_bar<GAME_LIGHT_COUNT?tx(t[p->light_bar]):"?");}
    else if(row==APP_PROFILE_SWITCH_PRESET){static const unsigned short t[]={I18N_SHELL_CONTROLS_SWITCH_PROFILE,I18N_SHELL_CONTROLS_PRESET_ARROWS,I18N_SHELL_CONTROLS_PRESET_WASD};
        /* 1.4.3: "Z profilu" follows Ustawienia's "Klawisze po Create + trójkąt" when that one names keys */
        unsigned global=m->prefs.switch_keys<UI_SWITCH_KEYS_COUNT?m->prefs.switch_keys:0u;
        if(!p->switch_preset&&global)I18N_FORMAT(value,capacity,I18N_SETTINGS_SWITCH_KEYS_DEFAULT,I18N_ARG_STR("value",tx(t[global])));
        else snprintf(value,capacity,"%s",p->switch_preset<3?tx(t[p->switch_preset]):"?");}
    else if(row==APP_PROFILE_PAD_SWITCH)put(value,capacity,p->pad_switch?I18N_SHELL_VALUE_ON:I18N_SHELL_VALUE_OFF);
    else if(row==APP_PROFILE_PLAYERS)snprintf(value,capacity,"%u",p->players>1&&p->players<=GAME_PLAYERS_MAX?(unsigned)p->players:1u);
    else app_shell_binding_label(p->bindings[row-APP_PROFILE_FIXED],value,capacity);
    return label;
}
/* Every visible "Sterowanie" row must stay reachable by the list focus (nav_list clamps to NAV_LIST_LIMIT). */
_Static_assert(APP_PROFILE_ALL_ROWS<=NAV_LIST_LIMIT,"controls editor rows exceed NAV_LIST_LIMIT");
/* Visible order: the fixed rows up to "Siła wibracji", the runtime .5 rows the installed runtime declares, the bindings. */
static unsigned profile_extra_rows(const UiModel *m,unsigned rows[APP_PROFILE_ALL_ROWS-APP_PROFILE_ROWS])
{
    unsigned n=0;
    if(!m||!m->runtime_caps_known)return 0;
    if(m->runtime_caps&UI_RUNTIME_CAP_DS_EXTRAS){rows[n++]=APP_PROFILE_TRIGGER_RUMBLE;rows[n++]=APP_PROFILE_TRIGGER_RESISTANCE;rows[n++]=APP_PROFILE_LIGHT_BAR;}
    if(m->runtime_caps&UI_RUNTIME_CAP_INPUT_SWITCH)rows[n++]=APP_PROFILE_SWITCH_PRESET;
    if(m->runtime_pad_switch&&(m->runtime_caps&UI_RUNTIME_CAP_OVERLAY))rows[n++]=APP_PROFILE_PAD_SWITCH;
    if(m->runtime_caps&UI_RUNTIME_CAP_PLAYERS4)rows[n++]=APP_PROFILE_PLAYERS;               /* runtime .19 */
    return n;
}
unsigned app_shell_profile_rows(const UiModel *m)
{
    unsigned extra[APP_PROFILE_ALL_ROWS-APP_PROFILE_ROWS];return APP_PROFILE_ROWS+profile_extra_rows(m,extra);
}
unsigned app_shell_profile_logical(const UiModel *m,unsigned visible)
{
    unsigned extra[APP_PROFILE_ALL_ROWS-APP_PROFILE_ROWS],n=profile_extra_rows(m,extra);
    if(visible<APP_PROFILE_FIXED)return visible;
    if(visible<APP_PROFILE_FIXED+n)return extra[visible-APP_PROFILE_FIXED];
    return visible-n<APP_PROFILE_ROWS?visible-n:APP_PROFILE_ALL_ROWS;
}
/* ---------- "Profil gry" rows ---------- */
static const char *leaf_name(const char *path){const char *s=strrchr(path,'/');return s?s+1:path;}
unsigned app_shell_profile_provider(const UiProfileEdit *p)
{
    unsigned v=p&&game_id_valid(p->appid)?GAME_ID_PROVIDER(p->appid):PROVIDER_LOCAL;
    if(p&&!p->appid)v=PROVIDER_STEAM;   /* the editor before the record names its game: Steam's old default */
    return v<PROVIDER_COUNT?v:PROVIDER_LOCAL;
}
int app_shell_args_restorable(const UiProfileEdit *p)
{
    return p&&(app_shell_profile_provider(p)==PROVIDER_STEAM||p->detected_arguments[0]);
}
int app_shell_game_profile_shown(const UiModel *m,unsigned row)
{
    if(!m||row>=APP_GP_ROWS)return 0;
    const UiProfileEdit *p=&m->profile;unsigned provider=app_shell_profile_provider(p);
    switch(row){
    case APP_GP_STEAM:return provider==PROVIDER_STEAM||(provider==PROVIDER_LOCAL&&(p->steam_api||p->steam_mode));   /* gbe: Steam copies */
    case APP_GP_CLOUD:return provider!=PROVIDER_LOCAL;   /* local games have no cloud (the launch skips it) */
    case APP_GP_WINDOWS_LANGUAGE:return m->runtime_caps_known&&(m->runtime_caps&UI_RUNTIME_CAP_GAME_LOCALE);
    case APP_GP_PRESETS:return m->preset_feature==UI_FEATURE_READY;
    case APP_GP_CONFIG:return m->config_feature==UI_FEATURE_READY;
    default:return 1;
    }
}
unsigned app_shell_game_profile_rows(const UiModel *m)
{
    unsigned n=0;for(unsigned r=0;r<APP_GP_ROWS;++r)n+=(unsigned)app_shell_game_profile_shown(m,r);return n;
}
unsigned app_shell_game_profile_logical(const UiModel *m,unsigned visible)
{
    for(unsigned r=0;r<APP_GP_ROWS;++r)if(app_shell_game_profile_shown(m,r)&&!visible--)return r;
    return APP_GP_ROWS;
}
unsigned app_shell_game_profile_visible(const UiModel *m,unsigned row)
{
    if(!app_shell_game_profile_shown(m,row))return APP_GP_ROWS;
    unsigned n=0;for(unsigned r=0;r<row;++r)n+=(unsigned)app_shell_game_profile_shown(m,r);return n;
}
const char *app_shell_game_profile_row(const UiModel *m,unsigned row,char *value,size_t capacity)
{
    static const unsigned short labels[APP_GP_ROWS]={I18N_SHELL_GP_EXECUTABLE,I18N_SHELL_GP_ARGUMENTS,I18N_SHELL_GP_WORKDIR,I18N_SHELL_GP_GRAPHICS,
        I18N_SHELL_GP_DDRAW,I18N_SHELL_GP_CONTROLS,I18N_SHELL_GP_RUNTIME,I18N_SHELL_GP_CLOUD,I18N_SHELL_GP_STEAM,I18N_SHELL_GP_LANGUAGE,I18N_SHELL_GP_WINDOWS_LANGUAGE,I18N_SHELL_GP_PRESETS,
        I18N_SYS_CONFIG_TITLE};
    if(value&&capacity)value[0]=0;
    if(row>=APP_GP_ROWS)return "";
    if(!m||!value||!capacity)return tx(labels[row]);
    const UiProfileEdit *p=&m->profile;
    switch(row){
    case APP_GP_EXECUTABLE:
        if(!p->exe_auto)snprintf(value,capacity,"%s",p->executable);
        else if(p->detected_executable[0])I18N_FORMAT(value,capacity,I18N_SHELL_GP_EXE_DETECTED,I18N_ARG_STR("file",leaf_name(p->detected_executable)));
        else put(value,capacity,I18N_SHELL_AUTO);
        break;
    case APP_GP_ARGUMENTS:{   /* automatic: the platform's own (Steam launch options; Epic / GOG add theirs at launch anyway) */
        static const unsigned short from[PROVIDER_COUNT]={I18N_SHELL_GP_ARGS_STEAM,I18N_SHELL_GP_ARGS_EPIC,I18N_SHELL_GP_ARGS_GOG,I18N_SHELL_GP_ARGS_DETECTED},
            none[PROVIDER_COUNT]={I18N_SHELL_GP_ARGS_STEAM_NONE,I18N_SHELL_GP_ARGS_EPIC_NONE,I18N_SHELL_GP_ARGS_GOG_NONE,I18N_SHELL_GP_NONE};
        unsigned provider=app_shell_profile_provider(p);
        if(p->arguments[0]&&p->args_auto)I18N_FORMAT(value,capacity,from[provider],I18N_ARG_STR("arguments",p->arguments));
        else if(p->arguments[0])snprintf(value,capacity,"%s",p->arguments);
        else put(value,capacity,p->args_auto?none[provider]:I18N_SHELL_GP_NONE);
        break;
    }
    case APP_GP_WORKDIR:
        if(!p->dir_auto)snprintf(value,capacity,"%s",p->working_dir[0]?p->working_dir:i18n_text(I18N_SHELL_GP_GAME_FOLDER));
        else I18N_FORMAT(value,capacity,I18N_SHELL_AUTO_VALUE,I18N_ARG_STR("value",p->working_dir[0]?p->working_dir:p->exe_auto&&p->detected_dir[0]?p->detected_dir:
                                                                              i18n_text(I18N_SHELL_GP_FILE_FOLDER)));
        break;
    case APP_GP_GRAPHICS:{
        static const char *const chosen[]={"","DXVK (Direct3D 8–11)","OpenGL (Zink)","GDI","Direct3D 12"};   /* [0]: automatic (below) */
        static const char *const found[]={"","DXVK","OpenGL","GDI","Direct3D 12"};
        char detected[48];
        if(p->detected_graphics&&p->detected_graphics<5)I18N_FORMAT(detected,sizeof(detected),I18N_SHELL_GP_DETECTED,I18N_ARG_STR("name",found[p->detected_graphics]));
        else snprintf(detected,sizeof(detected),"%s",p->detected_graphics<5?i18n_text(I18N_SHELL_GP_RUNTIME_CHOOSES):"?");
        /* runtime .23 (B27): WineD3D na Vulkanie, Tylko 2D - player's choices only, never detected */
        if(p->graphics==GAME_GRAPHICS_WINED3D)put(value,capacity,I18N_SHELL_GP_GRAPHICS_WINED3D);
        else if(p->graphics==GAME_GRAPHICS_2D)put(value,capacity,I18N_SHELL_GP_GRAPHICS_2D);
        else if(p->graphics)snprintf(value,capacity,"%s",p->graphics<5?chosen[p->graphics]:"?");
        else if(p->detected)I18N_FORMAT(value,capacity,I18N_SHELL_AUTO_VALUE,I18N_ARG_STR("value",detected));
        else put(value,capacity,I18N_SHELL_AUTO);
        break;
    }
    case APP_GP_DDRAW:put(value,capacity,p->ddraw?I18N_SHELL_GP_DDRAW_WINE:I18N_SHELL_GP_DDRAW_GAME);break;
    case APP_GP_CLOUD:   /* 1.4.3: Domyślnie (Ustawienia's "Zapisy w chmurze") / the game's Włączona / Wyłączona */
        if(p->cloud_off||p->cloud_on)put(value,capacity,p->cloud_off?I18N_SHELL_GP_CLOUD_OFF:I18N_SHELL_GP_CLOUD_ON);
        else I18N_FORMAT(value,capacity,I18N_SHELL_GP_CLOUD_DEFAULT,I18N_ARG_STR("value",tx(m->prefs.cloud_off?I18N_SHELL_GP_CLOUD_OFF:I18N_SHELL_GP_CLOUD_ON)));
        break;
    case APP_GP_STEAM:
        if(p->steam_mode)put(value,capacity,p->steam_mode==GAME_STEAM_CLIENT?I18N_SHELL_GP_STEAM_CLIENT:I18N_SHELL_GP_STEAM_API);
        else I18N_FORMAT(value,capacity,I18N_SHELL_AUTO_VALUE,I18N_ARG_STR("value",i18n_text(p->steam_detected?I18N_SHELL_GP_STEAM_CLIENT_LOWER:I18N_SHELL_GP_STEAM_API_LOWER)));
        break;
    case APP_GP_CONTROLS:(void)app_shell_profile_row(m,APP_PROFILE_MODE,value,capacity);break;
    case APP_GP_CONFIG:put(value,capacity,I18N_SYS_CONFIG_FORMATS);break;
    case APP_GP_PRESETS:{   /* the preset the game uses (known once the menu listed them), else "Własne ustawienia" */
        const UiPresets *ps=&m->presets;const char *used="";
        for(uint32_t i=0;ps->appid==p->appid&&ps->linked&&i<ps->count&&i<UI_PRESET_MAX;++i)if(ps->entries[i].id==ps->linked)used=ps->entries[i].name;
        if(used[0])snprintf(value,capacity,"%s",used);else put(value,capacity,I18N_SHELL_GP_PRESET_OWN);
        break;
    }
    case APP_GP_WINDOWS_LANGUAGE:snprintf(value,capacity,"%s",app_shell_windows_language(m,p->windows_language));break;
    case APP_GP_LANGUAGE:{   /* the choice and what a launch uses ("angielski (wybrano: polski)": the game lacks Polish) */
        const char *chosen=p->language<UI_LANGUAGE_CHOICES?m->language_names[p->language]:"",
                   *used=p->language_effective<UI_LANGUAGE_CHOICES?m->language_names[p->language_effective]:"";
        if(!p->language)I18N_FORMAT(value,capacity,I18N_SHELL_AUTO_VALUE,I18N_ARG_STR("value",p->language_state==UI_GAME_LANG_LOADING&&!used[0]?
            i18n_text(I18N_SHELL_GP_LANG_CHECKING):used[0]?used:i18n_text(I18N_SHELL_GP_LANG_CONSOLE)));
        else if(used[0]&&p->language_effective!=p->language)I18N_FORMAT(value,capacity,I18N_SHELL_GP_LANG_FALLBACK,I18N_ARG_STR("used",used),I18N_ARG_STR("chosen",chosen));
        else snprintf(value,capacity,"%s",chosen[0]?chosen:"?");
        break;
    }
    case APP_GP_RUNTIME:{   /* "1920×1080, dopasuj, nakładka, zmienne, log Wine" */
        static const unsigned short scaling[]={I18N_SHELL_GP_SCALING_FIT,I18N_SHELL_GP_SCALING_INTEGER,I18N_SHELL_GP_SCALING_STRETCH};
        unsigned w=p->desktop_width?p->desktop_width:1920,h=p->desktop_height?p->desktop_height:1080;
        unsigned short more[3];unsigned n=0;
        if(p->show_fps)more[n++]=p->show_fps==GAME_FPS_EXTENDED?I18N_SHELL_GP_SUMMARY_OVERLAY:I18N_SHELL_GP_SUMMARY_FPS;
        if(p->env_count)more[n++]=I18N_SHELL_GP_SUMMARY_ENV;
        if(p->wine_debug||p->wine_channels[0])more[n++]=I18N_SHELL_GP_SUMMARY_WINE_LOG;
        int at=I18N_FORMAT(value,capacity,I18N_SHELL_GP_RUNTIME_SUMMARY,I18N_ARG_UINT("width",w),I18N_ARG_UINT("height",h),
                           I18N_ARG_STR("scaling",p->scaling<3?tx(scaling[p->scaling]):"?"));
        for(unsigned i=0;i<n&&at>=0&&(size_t)at<capacity;++i){
            int k=I18N_FORMAT(value+at,capacity-(size_t)at,I18N_SHELL_GP_LIST_NEXT,I18N_ARG_STR("item",tx(more[i])));if(k<0)break;at+=k;}
        break;
    }
    default:break;
    }
    return tx(labels[row]);
}
static unsigned desktop_choice(const UiProfileEdit *p)
{
    for(unsigned i=1;i<UI_DESKTOP_CHOICES;++i){unsigned w,h;ui_desktop_size(i,&w,&h);if(w==p->desktop_width&&h==p->desktop_height)return i;}
    return 0;
}
void app_shell_fps_limit_text(const UiModel *m,unsigned limit,char *value,size_t capacity)
{
    static const unsigned short own[GAME_FPS_LIMIT_COUNT]={I18N_FPS_VALUE_OFF,I18N_FPS_VALUE_OFF,I18N_FPS_VALUE_30,I18N_FPS_VALUE_40,I18N_FPS_VALUE_60};
    static const unsigned short global[UI_FPS_LIMIT_PREF_COUNT]={I18N_FPS_VALUE_OFF,I18N_FPS_VALUE_30,I18N_FPS_VALUE_40,I18N_FPS_VALUE_60};
    if(!value||!capacity)return;
    if(limit!=GAME_FPS_LIMIT_GLOBAL){put(value,capacity,own[limit<GAME_FPS_LIMIT_COUNT?limit:GAME_FPS_LIMIT_OFF]);return;}
    unsigned g=m&&m->prefs.fps_limit<UI_FPS_LIMIT_PREF_COUNT?m->prefs.fps_limit:0u;
    I18N_FORMAT(value,capacity,I18N_FPS_VALUE_GLOBAL,I18N_ARG_STR("value",i18n_text(global[g])));
}
int app_shell_profile_120(const UiModel *m)
{
    return m&&m->runtime_caps_known&&(m->runtime_caps&UI_RUNTIME_CAP_REFRESH_120)&&game_refresh_effective_120(m->profile.refresh,m->prefs.refresh_120);
}
unsigned app_shell_fps_limit_next(unsigned limit,int refresh_120,unsigned step)
{
    unsigned v=limit<GAME_FPS_LIMIT_COUNT?limit:GAME_FPS_LIMIT_GLOBAL;
    do v=(v+(step?GAME_FPS_LIMIT_COUNT-1u:1u))%GAME_FPS_LIMIT_COUNT;while(v==GAME_FPS_LIMIT_40&&!refresh_120);
    return v;
}
int app_shell_runtime_row_enabled(const UiModel *m,unsigned row)
{
    return m&&row<APP_RT_ALL_ROWS&&(row!=APP_RT_CPU||m->profile.arch!=64);
}
/* Visible order: the rows up to "Szybki zegar (TSC)", the runtime .19 rows the installed runtime declares, the rest. */
static unsigned runtime_extra_rows(const UiModel *m,unsigned rows[APP_RT_ALL_ROWS-APP_RT_ROWS])
{
    unsigned n=0;
    if(!m||!m->runtime_caps_known)return 0;
    if(m->runtime_caps&UI_RUNTIME_CAP_AUDIO_SURROUND)rows[n++]=APP_RT_AUDIO;
    if(m->runtime_caps&UI_RUNTIME_CAP_REFRESH_120)rows[n++]=APP_RT_REFRESH;
    if(m->runtime_caps&UI_RUNTIME_CAP_HUD)rows[n++]=APP_RT_FPS_LIMIT;   /* runtime .37: next to the 120 Hz output it depends on (40) */
    if(m->runtime_caps&UI_RUNTIME_CAP_OVERLAY)rows[n++]=APP_RT_OVERLAY;
    if(m->runtime_caps&UI_RUNTIME_CAP_MEMORY_GUARD){rows[n++]=APP_RT_GUARD;rows[n++]=APP_RT_NO_FRAME;}
    if(m->runtime_caps&UI_RUNTIME_CAP_CHILD_PROCESSES)rows[n++]=APP_RT_CHILDREN;   /* runtime .23 (C39) */
    if(m->runtime_caps&UI_RUNTIME_CAP_DXVK3)rows[n++]=APP_RT_DXVK;   /* runtime .23 (C37) */
    return n;
}
_Static_assert(APP_RT_ALL_ROWS<=NAV_LIST_LIMIT,"runtime option rows exceed NAV_LIST_LIMIT");
unsigned app_shell_runtime_rows(const UiModel *m)
{
    unsigned extra[APP_RT_ALL_ROWS-APP_RT_ROWS];return APP_RT_ROWS+runtime_extra_rows(m,extra)+3u;   /* + "Natywny D3DX", 1.4.5's two, last */
}
unsigned app_shell_runtime_logical(const UiModel *m,unsigned visible)
{
    unsigned extra[APP_RT_ALL_ROWS-APP_RT_ROWS],n=runtime_extra_rows(m,extra),split=APP_RT_FAST_CLOCK+1u;
    if(visible<split)return visible;
    if(visible<split+n)return extra[visible-split];
    if(visible-n<APP_RT_ROWS)return visible-n;
    /* 1.2.8: "Natywny D3DX" after the environment rows, every runtime; 1.4.5: "Denuvo: bezpośrednie wywołania", "Rdzenie CPU" */
    return visible-n==APP_RT_ROWS?APP_RT_D3DX:visible-n==APP_RT_ROWS+1u?APP_RT_SUD:visible-n==APP_RT_ROWS+2u?APP_RT_CPU_CORES:APP_RT_ALL_ROWS;
}
const char *app_shell_runtime_row(const UiModel *m,unsigned row,char *value,size_t capacity)
{
    static const unsigned short labels[APP_RT_ENV]={I18N_SHELL_RT_DESKTOP,I18N_SHELL_RT_SCALING,I18N_SHELL_RT_VIEW,I18N_SHELL_RT_FPS,I18N_SHELL_RT_CPU,
        I18N_SHELL_RT_THREADS,I18N_SHELL_RT_SHARED_INPUT,I18N_SHELL_RT_FAST_CLOCK,I18N_SHELL_RT_WINE_DEBUG,I18N_SHELL_RT_WINE_CHANNELS};
    static const unsigned short labels19[APP_RT_ALL_ROWS-APP_RT_ROWS]={I18N_SHELL_RT_AUDIO,I18N_SHELL_RT_REFRESH,I18N_SHELL_RT_OVERLAY,I18N_SHELL_RT_GUARD,
        I18N_SHELL_RT_NO_FRAME,I18N_SHELL_RT_CHILDREN,I18N_SHELL_RT_DXVK,I18N_FPS_ROW_LIMIT,I18N_SHELL_RT_D3DX,I18N_PROFILE_DENUVO_ROW,I18N_PROFILE_CPU_ROW};
    static char env_labels[UI_ENV_MAX][64];   /* "Zmienna środowiska N" (UI thread; formatted per call, valid until the next) */
    if(value&&capacity)value[0]=0;
    if(row>=APP_RT_ALL_ROWS)return "";
    const char *label;
    if(row>=APP_RT_ROWS)label=tx(labels19[row-APP_RT_ROWS]);
    else if(row<APP_RT_ENV)label=tx(labels[row]);
    else{char *t=env_labels[row-APP_RT_ENV];I18N_FORMAT(t,sizeof(env_labels[0]),I18N_SHELL_RT_ENV,I18N_ARG_UINT("number",row-APP_RT_ENV+1u));label=t;}
    if(!m||!value||!capacity)return label;
    const UiProfileEdit *p=&m->profile;
    switch(row){
    case APP_RT_DESKTOP:{
        unsigned c=desktop_choice(p),w,h;ui_desktop_size(c,&w,&h);
        if(!p->desktop_width)I18N_FORMAT(value,capacity,I18N_SHELL_AUTO_VALUE,I18N_ARG_STR("value","1920×1080"));
        else if(c)snprintf(value,capacity,"%u×%u",w,h);
        else snprintf(value,capacity,"%u×%u",(unsigned)p->desktop_width,(unsigned)p->desktop_height);
        break;
    }
    case APP_RT_SCALING:{static const unsigned short t[]={I18N_SHELL_RT_SCALING_FIT,I18N_SHELL_RT_SCALING_INTEGER,I18N_SHELL_RT_SCALING_STRETCH};
        snprintf(value,capacity,"%s",p->scaling<3?tx(t[p->scaling]):"?");break;}
    case APP_RT_VIEW:put(value,capacity,p->view?I18N_SHELL_RT_VIEW_DESKTOP:I18N_SHELL_RT_VIEW_WINDOW);break;
    case APP_RT_FPS:{static const unsigned short t[]={I18N_SHELL_RT_FPS_OFF,I18N_SHELL_RT_FPS_ON,I18N_SHELL_RT_FPS_EXTENDED};
        /* runtime .37 (hud): "Włączona" is the cursor-plane overlay over every renderer */
        if(p->show_fps==GAME_FPS_ON&&m->runtime_caps_known&&(m->runtime_caps&UI_RUNTIME_CAP_HUD))put(value,capacity,I18N_PERF_VALUE_ON);
        else snprintf(value,capacity,"%s",p->show_fps<3?tx(t[p->show_fps]):"?");break;}
    case APP_RT_CPU:{static const unsigned short t[]={I18N_SHELL_AUTO,I18N_SHELL_RT_CPU_NATIVE,I18N_SHELL_RT_CPU_TRANSLATOR};
        if(p->arch==64)put(value,capacity,I18N_SHELL_RT_CPU_64);
        else snprintf(value,capacity,"%s",p->cpu<3?tx(t[p->cpu]):"?");break;}
    case APP_RT_THREADS:put(value,capacity,p->thread_scheduling?I18N_COMMON_YES:I18N_COMMON_NO);break;
    case APP_RT_SHARED_INPUT:put(value,capacity,p->shared_input?I18N_COMMON_YES:I18N_COMMON_NO);break;
    case APP_RT_FAST_CLOCK:put(value,capacity,p->fast_clock?I18N_COMMON_YES:I18N_COMMON_NO);break;
    case APP_RT_WINE_DEBUG:{static const unsigned short t[]={I18N_SHELL_RT_WINE_OFF,I18N_SHELL_RT_WINE_BASIC,I18N_SHELL_RT_WINE_DETAILED};
        if(p->wine_channels[0])put(value,capacity,I18N_SHELL_RT_WINE_CUSTOM);   /* the own list wins over the level */
        else snprintf(value,capacity,"%s",p->wine_debug<3?tx(t[p->wine_debug]):"?");break;}
    case APP_RT_WINE_CHANNELS:snprintf(value,capacity,"%s",p->wine_channels[0]?p->wine_channels:i18n_text(I18N_SHELL_RT_ADD));break;
    case APP_RT_AUDIO:{static const unsigned short t[]={I18N_SHELL_RT_AUDIO_STEREO,I18N_SHELL_RT_AUDIO_51,I18N_SHELL_RT_AUDIO_71};
        snprintf(value,capacity,"%s",p->audio<3?tx(t[p->audio]):"?");break;}
    case APP_RT_REFRESH:   /* 1.4.4: Domyślne (Ustawienia's "Wyjście 120 Hz") / the game's Włączone / Wyłączone */
        if(p->refresh==GAME_REFRESH_DEFAULT)I18N_FORMAT(value,capacity,I18N_HZ_VALUE_DEFAULT,I18N_ARG_STR("value",tx(m->prefs.refresh_120?I18N_SHELL_VALUE_ON:I18N_SHELL_VALUE_OFF)));
        else put(value,capacity,p->refresh==GAME_REFRESH_120?I18N_SHELL_VALUE_ON:I18N_SHELL_VALUE_OFF);
        break;
    case APP_RT_OVERLAY:{static const unsigned short t[]={I18N_SHELL_RT_OVERLAY_AUTO,I18N_SHELL_RT_OVERLAY_ON,I18N_SHELL_RT_OVERLAY_OFF};
        snprintf(value,capacity,"%s",p->overlay<3?tx(t[p->overlay]):"?");break;}
    case APP_RT_GUARD:put(value,capacity,p->guard?I18N_SHELL_RT_GUARD_OFF:I18N_SHELL_RT_GUARD_ON);break;
    case APP_RT_NO_FRAME:{static const unsigned short t[]={I18N_SHELL_RT_NO_FRAME_DEFAULT,I18N_SHELL_RT_NO_FRAME_60,I18N_SHELL_RT_NO_FRAME_600,I18N_SHELL_RT_NO_FRAME_OFF};
        snprintf(value,capacity,"%s",p->no_frame<4?tx(t[p->no_frame]):"?");break;}
    case APP_RT_CHILDREN:put(value,capacity,p->children?I18N_COMMON_YES:I18N_COMMON_NO);break;
    case APP_RT_DXVK:put(value,capacity,p->dxvk==GAME_DXVK_3?I18N_SHELL_RT_DXVK_3:I18N_SHELL_RT_DXVK_DEFAULT);break;
    case APP_RT_FPS_LIMIT:app_shell_fps_limit_text(m,p->fps_limit,value,capacity);break;   /* runtime .37 (the profile's sidecar) */
    case APP_RT_D3DX:{static const unsigned short t[]={I18N_SHELL_RT_D3DX_AUTO,I18N_SHELL_RT_D3DX_ON,I18N_SHELL_RT_D3DX_OFF};
        snprintf(value,capacity,"%s",p->d3dx<3?tx(t[p->d3dx]):"?");break;}
    case APP_RT_SUD:put(value,capacity,p->sud==GAME_SUD_ON?I18N_SHELL_VALUE_ON:I18N_SHELL_VALUE_OFF);break;   /* 1.4.5 */
    case APP_RT_CPU_CORES:{unsigned n=game_cpu_cores_value(p->cpu_cores);if(n)snprintf(value,capacity,"%u",n);else put(value,capacity,I18N_SHELL_AUTO);break;}
    default:{
        unsigned slot=row-APP_RT_ENV;
        if(slot<p->env_count&&slot<UI_ENV_MAX)snprintf(value,capacity,"%s",p->env[slot]);
        else snprintf(value,capacity,"%s",slot==p->env_count?i18n_text(I18N_SHELL_RT_ADD):"—");
        break;
    }
    }
    return label;
}
const char *app_shell_windows_language(const UiModel *m,unsigned row)
{
    unsigned index=game_windows_language_index(row);
    return m&&index&&index<UI_LANGUAGE_CHOICES?m->language_names[index]:tx(I18N_SHELL_GP_FOLLOW_GAME);
}
unsigned app_shell_pick_count(const UiModel *m,int kind)
{
    if(m&&kind==APP_PICK_WINDOWS_LANGUAGE)return GAME_WINDOWS_LANGUAGES;
    if(m&&kind==APP_PICK_LANGUAGE)return 1u+(m->profile.language_count<UI_LANGUAGE_CHOICES?m->profile.language_count:UI_LANGUAGE_CHOICES);
    if(!m||(kind!=APP_PICK_EXECUTABLE&&kind!=APP_PICK_WORKDIR))return 0;
    const UiProfileFiles *f=&m->profile_files;
    unsigned n=f->state==UI_FILES_READY&&f->appid==m->profile.appid?(kind==APP_PICK_EXECUTABLE?f->file_count:f->dir_count):0;
    return 1u+(n<UI_PICK_MAX?n:UI_PICK_MAX);
}
unsigned app_shell_pick_current(const UiModel *m,int kind)
{
    if(!m)return 0;
    const UiProfileEdit *p=&m->profile;const UiProfileFiles *f=&m->profile_files;
    unsigned n=app_shell_pick_count(m,kind);
    if(kind==APP_PICK_WINDOWS_LANGUAGE)return p->windows_language<n?p->windows_language:0;
    if(kind==APP_PICK_LANGUAGE&&p->language){for(unsigned i=1;i<n;++i)if(p->language_choices[i-1]==p->language)return i;}
    if(kind==APP_PICK_EXECUTABLE&&!p->exe_auto){for(unsigned i=1;i<n;++i)if(!strcmp(f->files[i-1].path,p->executable))return i;}
    if(kind==APP_PICK_WORKDIR&&!p->dir_auto){for(unsigned i=1;i<n;++i)if(!strcmp(f->dirs[i-1],p->working_dir))return i;}
    return 0;
}
const char *app_shell_text_error(const AppShell *s)
{
    if(!s||!s->text.error)return "";
    if(s->text.error==APP_TEXT_FIND_ERROR)return i18n_text(I18N_SYS_CONFIG_NOT_FOUND);
    if(s->text.error==APP_TEXT_KEY_ERROR)return i18n_text(I18N_SHELL_TEXT_ERROR_SGDB_KEY);
    if(s->text.error==APP_TEXT_CODE_ERROR)return i18n_text(I18N_SHELL_TEXT_ERROR_EPIC_CODE);
    if(s->text.error==APP_TEXT_EMPTY_ERROR)return i18n_text(I18N_SHELL_TEXT_ERROR_EMPTY);
    if(s->text.error==APP_TEXT_WINE_ERROR)return i18n_text(I18N_SHELL_TEXT_ERROR_WINE);
    if(s->text.error==APP_TEXT_GOG_ERROR)return i18n_text(I18N_SHELL_TEXT_ERROR_GOG_CODE);
    return s->text.error>=APP_TEXT_ARGS_ERROR?prospero_arguments_text(s->text.error-APP_TEXT_ARGS_ERROR):prospero_env_text(s->text.error);
}
static void open_game(AppShell *s,Navigation *n,uint32_t appid)
{
    if(!appid)return;
    s->game_appid=appid;nav_open(n,NAV_GAME);
}
static void open_menu(AppShell *s,Navigation *n,int kind,uint32_t appid)
{
    s->menu_kind=kind;s->game_appid=appid;s->item_count=0;s->menu_start=0;nav_open(n,NAV_CONTEXT);
}
static void open_search(AppShell *s,Navigation *n,const NetworkStatus *net)
{
    search_editor_begin(&s->search,net->catalog_query);s->search_active=1;nav_open(n,NAV_SEARCH);n->exit_choice=0;
}
static void close_menu(Navigation *n){if(n->view==NAV_CONTEXT)nav_back(n);}
static int next_sort(int sort)
{
    /* Nazwa A–Z, Nazwa Z–A, Czas malejąco, Czas rosnąco, again. */
    return sort==SORT_NAME_ASC?SORT_NAME_DESC:sort==SORT_NAME_DESC?SORT_TIME_DESC:sort==SORT_TIME_DESC?SORT_TIME_ASC:SORT_NAME_ASC;
}
static void open_text(AppShell *s,Navigation *n,unsigned field,const char *text,unsigned limit);
/* The install question, bound to the update it shows: its version and SHA-256 are kept and sent as they are on "Zainstaluj". */
static void install_question(AppShell *s,Navigation *n,const UiSysUpdate *y)
{
    nav_open(n,NAV_CONFIRM);
    if(n->view!=NAV_CONFIRM)return;
    s->confirm_kind=APP_CONFIRM_UPDATE_INSTALL;s->confirm_appid=0;
    snprintf(s->confirm_version,sizeof(s->confirm_version),"%s",y->up_version);snprintf(s->confirm_sha256,sizeof(s->confirm_sha256),"%s",y->up_sha256);
}
/* A game start while a system job runs (BUSY) or before the restart it needs (the restart question instead). */
static void system_gate(AppShell *s,Navigation *n,const UiModel *m,AppActions *a)
{
    const UiSysUpdate *y=&m->system;
    if(y->restart_pending&&!y->busy&&!y->restart_requested){s->confirm_kind=APP_CONFIRM_UPDATE_RESTART;s->confirm_appid=0;nav_open(n,NAV_CONFIRM);}
    else a->notice=y->restart_pending||y->restart_requested?UI_NOTICE_RESTART_REQUIRED:UI_NOTICE_BUSY;
}
static void open_offline(AppShell *s,Navigation *n,AppActions *a){
    close_menu(n);open_menu(s,n,APP_MENU_OFFLINE,0);add_intent(a,UI_INTENT_OFFLINE_SCAN,0,0);
}
static void run_item(AppShell *s,Navigation *n,const NetworkStatus *net,const UiModel *m,int item,int enabled,AppActions *a)
{
    uint32_t appid=s->game_appid;
    int ready=library_known(net,m)&&net->catalog&&net->licenses_state==2;
    if(!enabled){
        a->notice=item==APP_ITEM_INSTALL&&m&&m->detail.game.appid==appid&&m->detail.game.app_type==1?UI_NOTICE_DLC:UI_NOTICE_UNAVAILABLE;
        return;
    }
    switch(item){
    case APP_ITEM_DETAILS:close_menu(n);open_game(s,n,appid);break;
    case APP_ITEM_PLAY:
        close_menu(n);
        /* A signed-out platform's game: "Zaloguj się do …" (its button opens that account's screen), nothing starts. */
        if(app_shell_sign_in_needed(net,m,appid)>=0){s->confirm_kind=APP_CONFIRM_SIGN_IN;s->confirm_appid=appid;nav_open(n,NAV_CONFIRM);}
        /* 2026-12-13: the runtime is being downloaded / repaired (its files change): wait; no runtime: offer its download. */
        else if(m&&ui_system_blocks_launch(&m->system))system_gate(s,n,m,a);
        else if(app_shell_runtime_needed(m)){s->confirm_kind=APP_CONFIRM_RUNTIME;s->confirm_repair=0;s->confirm_appid=appid;nav_open(n,NAV_CONFIRM);}
        else{add_intent(a,UI_INTENT_PLAY,appid,0);s->runtime_for=0;}
        break;
    case APP_ITEM_OFFLINE:open_offline(s,n,a);break;
    case APP_ITEM_OFFLINE_SCAN:add_intent(a,UI_INTENT_OFFLINE_SCAN,0,0);break;
    case APP_ITEM_OFFLINE_FILE:
        if(m&&s->run_index<m->offline.count&&s->run_index<OFFLINE_INSTALL_MAX){
            s->offline_pick=m->offline.rows[s->run_index];s->install_move=0;s->install_local=0;s->game_appid=0;
            nav_open(n,NAV_INSTALL);add_intent(a,UI_INTENT_REFRESH_TARGETS,0,0);
            for(unsigned i=0;i<m->target_count&&i<UI_TARGET_MAX;++i)if(m->targets[i].is_default)nav_focus(n,i);
        }
        break;
    case APP_ITEM_INSTALL:
        s->offline_pick.id=0;close_menu(n);s->install_move=0;s->install_local=0;s->game_appid=appid;nav_open(n,NAV_INSTALL);
        /* The dialog starts on the default drive (settings or most free space). */
        for(uint32_t i=0;m&&n->view==NAV_INSTALL&&i<m->target_count&&i<UI_TARGET_MAX;++i)if(m->targets[i].is_default)nav_focus(n,i);
        break;
    case APP_ITEM_MOVE:
        s->offline_pick.id=0;close_menu(n);s->install_move=1;s->install_local=0;s->game_appid=appid;nav_open(n,NAV_INSTALL);
        /* The dialog starts on the first drive the game can move to (never its current one). */
        for(uint32_t i=0;m&&n->view==NAV_INSTALL&&i<m->target_count&&i<UI_TARGET_MAX;++i)
            if(m->targets[i].id!=m->detail.target_id&&m->targets[i].status==0){nav_focus(n,i);break;}
        break;
    case APP_ITEM_PAUSE:add_intent(a,UI_INTENT_PAUSE,appid,0);close_menu(n);break;
    case APP_ITEM_RESUME:add_intent(a,UI_INTENT_RESUME,appid,0);close_menu(n);break;
    case APP_ITEM_CANCEL:close_menu(n);s->confirm_kind=APP_CONFIRM_CANCEL;s->confirm_appid=appid;nav_open(n,NAV_CONFIRM);break;
    case APP_ITEM_UNINSTALL:close_menu(n);s->confirm_kind=APP_CONFIRM_UNINSTALL;s->confirm_appid=appid;nav_open(n,NAV_CONFIRM);break;
    case APP_ITEM_ONLINE:
        open_menu(s,n,APP_MENU_ONLINE,appid);add_intent(a,UI_INTENT_ONLINE,appid,ONLINE_OPEN);break;
    case APP_ITEM_ONLINE_ROW:
        if(m&&m->steam_panel.app==appid){
            unsigned cmd=m->steam_panel.busy?ONLINE_CANCEL:s->run_index<ONLINE_ROWS?m->steam_panel.rows[s->run_index].command:0;
            if(cmd){add_intent(a,UI_INTENT_ONLINE,appid,cmd);nav_focus(n,0);}
        }
        break;
    case APP_ITEM_MANAGE:open_menu(s,n,APP_MENU_MANAGE,appid);break;
    case APP_ITEM_VERIFY:add_intent(a,UI_INTENT_VERIFY,appid,0);close_menu(n);break;
    case APP_ITEM_UPDATE:add_intent(a,UI_INTENT_UPDATE,appid,0);close_menu(n);break;
    case APP_ITEM_FAVORITE:add_intent(a,UI_INTENT_FAVORITE,appid,0);break;
    case APP_ITEM_REPORT_PROBLEM:case APP_ITEM_REPORT_WORKS:
        s->report_mode=item==APP_ITEM_REPORT_WORKS?ISSUE_REPORT_WORKS:ISSUE_REPORT_PROBLEM;
        s->report_include_name=s->report_name_available=0;nav_open(n,NAV_REPORT);break;
    case APP_ITEM_PROFILE:add_intent(a,UI_INTENT_PROFILE,appid,0);s->game_appid=appid;nav_open(n,NAV_GAME_PROFILE);break;
    case APP_ITEM_COVER:add_intent(a,UI_INTENT_COVER_OPEN,appid,0);s->game_appid=appid;nav_open(n,NAV_COVER);break;
    case APP_ITEM_CLOUD:add_intent(a,UI_INTENT_CLOUD,appid,0);break;
    case APP_ITEM_TILE:add_intent(a,UI_INTENT_TILE,appid,0);break;
    case APP_ITEM_TILE_REMOVE:s->confirm_kind=APP_CONFIRM_TILE_REMOVE;s->confirm_appid=appid;nav_open(n,NAV_CONFIRM);break;
    case APP_ITEM_WINDOWS_RESET:close_menu(n);s->confirm_kind=APP_CONFIRM_WINDOWS_RESET;s->confirm_appid=appid;nav_open(n,NAV_CONFIRM);break;
    /* L2 (docs/STEAM_INSTALL_L2.md): the DLC menu replaces "Zarządzaj…" (circle goes back to the game); a row toggles its DLC. */
    case APP_ITEM_BRANCH:add_intent(a,UI_INTENT_BRANCH_LIST,appid,0);close_menu(n);open_menu(s,n,APP_MENU_BRANCH,appid);break;
    case APP_ITEM_BRANCH_ROW:
        if(m&&m->branches.appid==appid&&s->run_index<m->branches.list.count&&s->run_index<STEAM_BRANCH_MAX){
            if(!strcmp(m->branches.current,m->branches.list.rows[s->run_index].name)){close_menu(n);break;}
            s->branch_index=s->run_index;add_intent(a,UI_INTENT_BRANCH_PREVIEW,appid,s->branch_index);
            s->confirm_kind=APP_CONFIRM_BRANCH;s->confirm_appid=appid;nav_open(n,NAV_CONFIRM);}
        break;
    case APP_ITEM_DLC:add_intent(a,UI_INTENT_DLC_LIST,appid,0);close_menu(n);open_menu(s,n,APP_MENU_DLC,appid);break;
    case APP_ITEM_STEAM_PATH:add_intent(a,UI_INTENT_STEAM_PATH,appid,m&&m->detail.steam_path==1?0u:1u);break;
    /* L3 "Moje presety" (docs/GAME_PRESETS.md): the sub-menus replace the list in place (circle goes back to it). */
    case APP_ITEM_PRESET_ENTRY:s->preset_index=s->run_index;s->menu_kind=APP_MENU_PRESET;nav_focus(n,0);break;
    case APP_ITEM_PRESET_SAVE:open_text(s,n,UI_PTEXT_PRESET_NAME,"",UI_PRESET_NAME_BYTES-1u);break;
    case APP_ITEM_PRESET_UNLINK:add_intent(a,UI_INTENT_PRESET,appid,UI_PRESET_VALUE(UI_PRESET_CMD_UNLINK,0,0));break;
    case APP_ITEM_PRESET_EXPORT_GAME: case APP_ITEM_PRESET_EXPORT:
        s->preset_export=item==APP_ITEM_PRESET_EXPORT;s->menu_kind=APP_MENU_PRESET_EXPORT;nav_focus(n,0);
        add_intent(a,UI_INTENT_REFRESH_TARGETS,appid,0);break;
    case APP_ITEM_PRESET_IMPORT:s->menu_kind=APP_MENU_PRESET_IMPORT;nav_focus(n,0);add_intent(a,UI_INTENT_PRESET,appid,UI_PRESET_VALUE(UI_PRESET_CMD_SCAN,0,0));
        add_intent(a,UI_INTENT_REFRESH_TARGETS,appid,0);break;
    case APP_ITEM_PRESET_APPLY: case APP_ITEM_PRESET_UPDATE:
        add_intent(a,UI_INTENT_PRESET,appid,UI_PRESET_VALUE(item==APP_ITEM_PRESET_APPLY?UI_PRESET_CMD_APPLY:UI_PRESET_CMD_UPDATE,s->preset_index,0));
        s->menu_kind=APP_MENU_PRESETS;nav_focus(n,0);break;
    case APP_ITEM_PRESET_RENAME:{
        const UiPresets *p=m?&m->presets:NULL;
        open_text(s,n,UI_PTEXT_PRESET_RENAME+s->preset_index,p&&s->preset_index<p->count?p->entries[s->preset_index].name:"",UI_PRESET_NAME_BYTES-1u);break;
    }
    case APP_ITEM_PRESET_DELETE:s->confirm_kind=APP_CONFIRM_PRESET_DELETE;s->confirm_appid=appid;nav_open(n,NAV_CONFIRM);break;
    case APP_ITEM_PRESET_TARGET:
        if(m&&s->run_index<m->target_count&&s->run_index<UI_TARGET_MAX){
            uint32_t target=m->targets[s->run_index].id;
            add_intent(a,UI_INTENT_PRESET,appid,s->preset_export?UI_PRESET_VALUE(UI_PRESET_CMD_EXPORT_PRESET,s->preset_index,target):
                                                                 UI_PRESET_VALUE(UI_PRESET_CMD_EXPORT_GAME,0,target));
        }
        s->menu_kind=APP_MENU_PRESETS;nav_focus(n,0);break;
    case APP_ITEM_PRESET_FILE:add_intent(a,UI_INTENT_PRESET,appid,UI_PRESET_VALUE(UI_PRESET_CMD_IMPORT,s->run_index,0));s->menu_kind=APP_MENU_PRESETS;nav_focus(n,0);break;
    case APP_ITEM_DLC_ENTRY:
        if(m&&m->dlc.appid==appid&&s->run_index<m->dlc.count&&s->run_index<UI_DLC_MAX){const UiDlcEntry *d=&m->dlc.entries[s->run_index];
            add_intent(a,UI_INTENT_DLC_SET,appid,d->enabled?d->appid:(d->appid|UI_DLC_ENABLE));}
        break;
    /* Local games, stage 2 (docs/LOCAL_GAMES.md section 11) */
    case APP_ITEM_META_SEARCH:case APP_ITEM_META_RENAME:{
        const char *name=m&&m->detail.game.appid==appid?m->detail.game.name:"";
        close_menu(n);s->game_appid=appid;
        if(item==APP_ITEM_META_SEARCH)open_text(s,n,UI_PTEXT_LOCAL_QUERY,m&&m->meta.appid==appid&&m->meta.query[0]?m->meta.query:name,UI_META_QUERY_BYTES-1u);
        else open_text(s,n,UI_PTEXT_LOCAL_NAME,name,UI_NAME_BYTES-1u);
        break;}
    case APP_ITEM_META_UNMATCH:add_intent(a,UI_INTENT_META_UNMATCH,appid,0);close_menu(n);break;
    case APP_ITEM_LOCAL_COPY:add_intent(a,UI_INTENT_LOCAL_COPY,appid,STORAGE_ID_INTERNAL);close_menu(n);break;
    case APP_ITEM_LOCAL_MOVE:
        s->offline_pick.id=0;close_menu(n);s->install_move=1;s->install_local=1;s->game_appid=appid;nav_open(n,NAV_INSTALL);
        for(uint32_t i=0;m&&n->view==NAV_INSTALL&&i<m->target_count&&i<UI_TARGET_MAX;++i)
            if(m->targets[i].id!=m->detail.target_id&&m->targets[i].status==0){nav_focus(n,i);break;}
        break;
    case APP_ITEM_LOCAL_DELETE:close_menu(n);s->confirm_kind=APP_CONFIRM_LOCAL_DELETE;s->confirm_appid=appid;nav_open(n,NAV_CONFIRM);break;
    case APP_ITEM_SORT:
        if(ready&&m){a->sort_mode=next_sort(m->sort);a->sort_appid=s->grid_appid;s->restore_appid=s->grid_appid;s->restore_frames=APP_RESTORE_FRAMES;}
        break;
    case APP_ITEM_TAB:
        if(m){add_intent(a,UI_INTENT_TAB,0,(uint32_t)ui_tab_step(m,m->tab,1));s->restore_appid=s->grid_appid;s->restore_frames=APP_RESTORE_FRAMES;}
        break;
    case APP_ITEM_SEARCH:close_menu(n);if(ready)open_search(s,n,net);break;
    case APP_ITEM_CLEAR_SEARCH:close_menu(n);if(ready&&net->catalog_query[0]){a->query_set=1;memset(a->query,0,sizeof(a->query));a->focus_first=1;}break;
    case APP_ITEM_REFRESH:{
        close_menu(n);
        /* Every signed-in provider syncs its own library (item 15): Steam on the network worker, Epic on its account worker.
         * "Synchronizuj biblioteki…" (2026-10-30, docs/STEAM_LIBRARY_SYNC.md): then "Konta" shows each account's sync - its
         * screen (Konto Steam / Epic Games / GOG) the step, the result and the error. */
        int steam=app_shell_steam_sync_ready(net);
        int epic_in=m&&m->epic.feature==UI_FEATURE_READY&&m->epic.state==UI_EPIC_SIGNED_IN;
        int epic=epic_in&&m->epic.phase==UI_EPIC_PHASE_IDLE&&m->epic.sync!=UI_EPIC_SYNC_LOADING;
        int gog_in=m&&m->gog.feature==UI_FEATURE_READY&&m->gog.state==UI_EPIC_SIGNED_IN;
        int gog=gog_in&&m->gog.phase==UI_GOG_PHASE_IDLE&&m->gog.sync!=UI_GOG_SYNC_LOADING;
        int local=m&&m->local.feature==UI_FEATURE_READY;   /* local games: their folders scanned again (docs/LOCAL_GAMES.md) */
        if(steam)a->network_mode=14;
        if(epic)add_intent(a,UI_INTENT_EPIC,0,UI_EPIC_CMD_SYNC);
        if(gog)add_intent(a,UI_INTENT_GOG,0,UI_GOG_CMD_SYNC);
        if(local)add_intent(a,UI_INTENT_LOCAL_RESCAN,0,0);
        int offline=session_known(net)||(m&&(m->epic.state==UI_EPIC_RECONNECTING||m->gog.state==UI_EPIC_RECONNECTING));   /* known accounts without the network (7) */
        if(!steam&&!epic&&!gog&&!local)a->notice=net->auth_state==3||epic_in||gog_in?UI_NOTICE_BUSY:offline?UI_NOTICE_OFFLINE:UI_NOTICE_UNAVAILABLE;
        if(n->ui2&&(net->auth_state==3||epic_in||gog_in||offline))nav_open(n,NAV_ACCOUNTS);   /* no account: stays (local games only) */
        break;
    }
    /* Cloud decision (the dialog closes; ui_bridge passes the choice on) */
    case APP_ITEM_CLOUD_LOCAL: case APP_ITEM_CLOUD_REMOTE: case APP_ITEM_CLOUD_ACCOUNT:
        if(m){
            uint32_t resolution=item==APP_ITEM_CLOUD_LOCAL?UI_CLOUD_KEEP_LOCAL:item==APP_ITEM_CLOUD_REMOTE?UI_CLOUD_KEEP_CLOUD:UI_CLOUD_AUTOMATIC;
            /* any explicit choice by the signed-in player also confirms the account */
            uint32_t confirm=item==APP_ITEM_CLOUD_ACCOUNT||m->cloud.needs_account;
            add_intent(a,UI_INTENT_CLOUD_RESOLVE,m->cloud.appid,resolution|confirm<<8);
        }
        if(n->view==NAV_CLOUD)nav_back(n);
        break;
    case APP_ITEM_CLOUD_SKIP:add_intent(a,UI_INTENT_CLOUD_DISMISS,m?m->cloud.appid:0,0);if(n->view==NAV_CLOUD)nav_back(n);break;
    /* launch screen */
    case APP_ITEM_LAUNCH_CANCEL:add_intent(a,UI_INTENT_LAUNCH_CANCEL,m?m->launch.appid:0,0);if(n->view==NAV_LAUNCH)nav_back(n);break;
    case APP_ITEM_LAUNCH_RETRY:if(m&&ui_system_blocks_launch(&m->system))system_gate(s,n,m,a);else{add_intent(a,UI_INTENT_LAUNCH_RETRY,m?m->launch.appid:0,0);s->runtime_for=0;}break;
    case APP_ITEM_LAUNCH_SKIP_CLOUD:if(m&&ui_system_blocks_launch(&m->system))system_gate(s,n,m,a);else add_intent(a,UI_INTENT_LAUNCH_SKIP_CLOUD,m?m->launch.appid:0,0);break;
    case APP_ITEM_MEMFIX_YES:case APP_ITEM_MEMFIX_NO:add_intent(a,UI_INTENT_MEMORY_FIX,m?m->launch.appid:0,item==APP_ITEM_MEMFIX_YES);break;
    case APP_ITEM_LAUNCH_CLOSE:add_intent(a,UI_INTENT_LAUNCH_CLOSE,m?m->launch.appid:0,0);if(n->view==NAV_LAUNCH)nav_back(n);
        if(m&&m->system.rt_state!=UI_RTF_RUNNING)s->runtime_for=0;break;   /* a running job keeps its game (the Play row) */
    case APP_ITEM_LAUNCH_RUNTIME:s->confirm_kind=APP_CONFIRM_RUNTIME;s->confirm_repair=0;s->confirm_appid=m?m->launch.appid:0;nav_open(n,NAV_CONFIRM);break;
    /* 2026-12-13: "Runtime" / "Aktualizacja aplikacji" menus (the job runs on system_update's worker; the menu stays open) */
    case APP_ITEM_RT_DOWNLOAD:case APP_ITEM_RT_REPAIR:   /* the same question as before a game (size, then "Pobierz" / "Napraw") */
        s->confirm_kind=APP_CONFIRM_RUNTIME;s->confirm_repair=item==APP_ITEM_RT_REPAIR;s->confirm_appid=0;nav_open(n,NAV_CONFIRM);break;
    case APP_ITEM_RT_CANCEL:case APP_ITEM_UPD_CANCEL:add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD(UI_SYS_CMD_CANCEL,0));break;
    case APP_ITEM_VALVE_CHECK:add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD_VALVE_CHECK);break;
    case APP_ITEM_UPD_CHECK:add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD(UI_SYS_CMD_CHECK,0));break;
    case APP_ITEM_UPD_INSTALL:   /* the question is bound to the update it shows (its token goes with the command) */
        if(m)install_question(s,n,&m->system);break;
    case APP_ITEM_UPD_ROLLBACK:s->confirm_kind=APP_CONFIRM_UPDATE_ROLLBACK;s->confirm_appid=0;nav_open(n,NAV_CONFIRM);break;
    case APP_ITEM_UPD_RESTART:s->confirm_kind=APP_CONFIRM_UPDATE_RESTART;s->confirm_appid=0;nav_open(n,NAV_CONFIRM);break;   /* always asked */
    default:break;
    }
}
/* Settings row: accept (dir 0) or left/right (-1/+1) changes its value. */
static void open_text(AppShell *s,Navigation *n,unsigned field,const char *text,unsigned limit);
/* The focused row of the current list carries its index (APP_ITEM_SET_GROUP, APP_ITEM_ACCOUNT_CDN). */
static int it_index_ok(const AppShell *s,const Navigation *n){return n->exit_choice<s->item_count;}
static void settings_item(AppShell *s,Navigation *n,const UiModel *m,int item,int enabled,int dir,AppActions *a)
{
    if(!enabled){if(!dir)a->notice=UI_NOTICE_UNAVAILABLE;return;}
    int step=dir<0?-1:1;
    switch(item){
    case APP_ITEM_OFFLINE:if(!dir)open_offline(s,n,a);break;
    case APP_ITEM_VALVE_AUTO:add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD_VALVE_TOGGLE);break;
    case APP_ITEM_VALVE_CHECK:if(!dir)add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD_VALVE_CHECK);break;
    case APP_ITEM_VALVE_CANCEL:if(!dir)add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD_CANCEL);break;
    case APP_ITEM_SET_START:a->settings_tile=step;break;
    case APP_ITEM_SET_TARGET:{
        /* Automatycznie, then every drive that is ready, in list order. */
        uint32_t ids[UI_TARGET_MAX+1];unsigned count=0,at=0;
        ids[count++]=0;
        for(uint32_t i=0;i<m->target_count&&i<UI_TARGET_MAX;++i)if(m->targets[i].status==0)ids[count++]=m->targets[i].id;
        for(unsigned i=0;i<count;++i)if(ids[i]==m->prefs.default_target)at=i;
        add_intent(a,UI_INTENT_DEFAULT_TARGET,0,ids[(at+count+(unsigned)(step<0?count-1:1))%count]);
        break;
    }
    case APP_ITEM_SET_RENDERER:add_intent(a,UI_INTENT_PREF_RENDERER,0,m->prefs.renderer==UI_RENDERER_CPU?UI_RENDERER_AUTO:UI_RENDERER_CPU);break;
    case APP_ITEM_SET_TILES:add_intent(a,UI_INTENT_PREF_TILES,0,m->prefs.tiles==UI_TILES_AFTER_INSTALL?UI_TILES_NEVER:UI_TILES_AFTER_INSTALL);break;
    case APP_ITEM_SET_SGDB:if(!dir)open_text(s,n,UI_PTEXT_SGDB_KEY,"",UI_SGDB_KEY_MAX_CHARS);break;   /* typed again, never shown back */
    case APP_ITEM_SET_SGDB_REMOVE:if(!dir)add_intent(a,UI_INTENT_SGDB_REMOVE,0,0);break;
    case APP_ITEM_SET_EPIC:if(!dir){s->epic_code_view=0;nav_open(n,NAV_EPIC);}break;
    case APP_ITEM_SET_GOG:if(!dir){s->gog_code_view=0;nav_open(n,NAV_GOG);}break;
    case APP_ITEM_ACCOUNT_STEAM:if(!dir)nav_open(n,NAV_LOGIN);break;   /* Konto Steam: state, QR sign-in, sign-out */
    case APP_ITEM_SET_SYNC:add_intent(a,UI_INTENT_PREF_SYNC,0,m->prefs.sync_start?0u:1u);break;
    case APP_ITEM_SET_SGDB_AUTO:add_intent(a,UI_INTENT_PREF_SGDB_COVERS,0,m->prefs.sgdb_covers?0u:1u);break;
    case APP_ITEM_SET_FAMILY:add_intent(a,UI_INTENT_PREF_FAMILY,0,!!(m->prefs.ext_flags&UI_EXT_HIDE_FAMILY));break;
    case APP_ITEM_SET_DLC_TAB:add_intent(a,UI_INTENT_PREF_DLC_TAB,0,m->prefs.show_dlc_tab?0u:1u);break;
    case APP_ITEM_SET_SOUNDS:add_intent(a,UI_INTENT_PREF_SOUNDS,0,m->prefs.sounds_off?1u:0u);break;   /* value 1 = on */
    /* runtime .37: cross/right next, left previous */
    case APP_ITEM_SET_FPS_LIMIT:add_intent(a,UI_INTENT_PREF_FPS_LIMIT,0,
        ((m->prefs.fps_limit<UI_FPS_LIMIT_PREF_COUNT?m->prefs.fps_limit:0u)+(step<0?UI_FPS_LIMIT_PREF_COUNT-1u:1u))%UI_FPS_LIMIT_PREF_COUNT);break;
    case APP_ITEM_SET_HUD_CORNER:add_intent(a,UI_INTENT_PREF_HUD_CORNER,0,
        ((m->prefs.hud_corner<UI_HUD_PREF_COUNT?m->prefs.hud_corner:0u)+(step<0?UI_HUD_PREF_COUNT-1u:1u))%UI_HUD_PREF_COUNT);break;
    case APP_ITEM_SET_HUD_SIZE:{
        unsigned size=m->prefs.ext_flags&UI_EXT_HUD_XL?2u:m->prefs.hud_small;
        /* Small (1), Large (0), Extra Large (2). */
        add_intent(a,UI_INTENT_PREF_HUD_SIZE,0,(size+(step<0?1u:2u))%3u);break;
    }
    case APP_ITEM_SET_COVERS:if(!dir)add_intent(a,UI_INTENT_COVERS_ALL,0,m->cover_bulk.state==UI_BULK_RUNNING?0u:1u);break;
    case APP_ITEM_SET_CACHE:if(!dir){s->confirm_kind=APP_CONFIRM_CLEAR_CACHE;s->confirm_appid=0;nav_open(n,NAV_CONFIRM);}break;
    /* 1.4.3 UX round: "Runtime" / "Aktualizacja aplikacji" are state rows of their groups, their actions the rows under them */
    case APP_ITEM_SET_GROUP:if(!dir&&it_index_ok(s,n)){s->settings_group=s->items[n->exit_choice].index;nav_open(n,NAV_SETTINGS_GROUP);}break;
    case APP_ITEM_SET_GAME_UPDATES:if(!dir){nav_open(n,NAV_UPDATES);nav_focus(n,0);}break;
    case APP_ITEM_ACCOUNT_CDN:if(!dir&&it_index_ok(s,n)){s->cdn_provider=s->items[n->exit_choice].index%CDN_PROVIDER_COUNT;nav_open(n,NAV_CDN);nav_focus(n,0);}break;
    case APP_ITEM_SET_SWITCH_KEYS:add_intent(a,UI_INTENT_PREF_SWITCH_KEYS,0,
        ((m->prefs.switch_keys<UI_SWITCH_KEYS_COUNT?m->prefs.switch_keys:0u)+(step<0?UI_SWITCH_KEYS_COUNT-1u:1u))%UI_SWITCH_KEYS_COUNT);break;
    case APP_ITEM_SET_CLOUD:add_intent(a,UI_INTENT_PREF_CLOUD,0,m->prefs.cloud_off?1u:0u);break;   /* value 1 = on */
    case APP_ITEM_SET_HZ:add_intent(a,UI_INTENT_PREF_HZ,0,m->prefs.refresh_120?0u:1u);break;   /* 1.4.4: value 1 = on */
    case APP_ITEM_SET_THEME:add_intent(a,UI_INTENT_PREF_THEME,0,
        (ui_prefs_theme(&m->prefs)+(step<0?UI_THEME_COUNT-1u:1u))%UI_THEME_COUNT);break;
    case APP_ITEM_SET_LIGHTBAR:add_intent(a,UI_INTENT_PREF_LIGHTBAR,0,m->prefs.ext_flags&UI_EXT_LIGHTBAR_OFF?1u:0u);break;   /* 1.4.5: value 1 = on */
    case APP_ITEM_SET_LAN_WEB:add_intent(a,UI_INTENT_LAN_WEB,0,m->lan_web.state==UI_LAN_WEB_ON?0u:1u);break;   /* 1.4.5: 1 = start (also after a failure) */
    /* The scan starts with the dialog, which shows "N gier, X GB" when it is done (docs/GAME_DATA_CLEANUP.md). */
    case APP_ITEM_SET_DATA:if(!dir){add_intent(a,UI_INTENT_DATA_SCAN,0,0);s->confirm_kind=APP_CONFIRM_DATA_CLEAN;s->confirm_appid=0;nav_open(n,NAV_CONFIRM);}break;
    case APP_ITEM_SET_APP_LANGUAGE:{   /* Systemowy, Polski, English (i18n_choice order); ui_bridge applies and saves it */
        unsigned count=i18n_choice_count(),at=0;
        for(unsigned i=0;i<count;++i)if(!strcmp(i18n_choice(i),i18n_preference()))at=i;
        if(count)add_intent(a,UI_INTENT_PREF_APP_LANGUAGE,0,(at+count+(unsigned)step)%count);
        break;
    }
    case APP_ITEM_SET_LANGUAGE:   /* Automatycznie, then every Steam language in steamworks order */
        add_intent(a,UI_INTENT_PREF_LANGUAGE,0,(m->prefs.language+UI_LANGUAGE_CHOICES+(unsigned)step)%UI_LANGUAGE_CHOICES);break;
    default:break;
    }
}
/* Konto Epic Games rows (NAV_EPIC): commands for the Epic account worker; the code fallback opens the keyboard. */
static void epic_item(AppShell *s,Navigation *n,const UiModel *m,int item,int enabled,AppActions *a)
{
    if(!enabled){a->notice=m&&m->epic.phase!=UI_EPIC_PHASE_IDLE?UI_NOTICE_BUSY:UI_NOTICE_UNAVAILABLE;return;}
    switch(item){
    case APP_ITEM_EPIC_QR:s->epic_code_view=0;add_intent(a,UI_INTENT_EPIC,0,UI_EPIC_CMD_LOGIN);break;
    case APP_ITEM_EPIC_CODE:
        if(m->epic.state==UI_EPIC_WAITING||m->epic.state==UI_EPIC_CONNECTING)add_intent(a,UI_INTENT_EPIC,0,UI_EPIC_CMD_CANCEL);
        s->epic_code_view=1;nav_focus(n,0);break;
    case APP_ITEM_EPIC_CODE_ENTER:open_text(s,n,UI_PTEXT_EPIC_CODE,"",UI_EPIC_CODE_CHARS+8u);break;   /* typed again each time, never shown back */
    case APP_ITEM_EPIC_CANCEL:add_intent(a,UI_INTENT_EPIC,0,UI_EPIC_CMD_CANCEL);break;
    case APP_ITEM_EPIC_SYNC:add_intent(a,UI_INTENT_EPIC,0,UI_EPIC_CMD_SYNC);break;
    case APP_ITEM_EPIC_LOGOUT:s->confirm_kind=APP_CONFIRM_EPIC_LOGOUT;s->confirm_appid=0;nav_open(n,NAV_CONFIRM);break;
    default:break;
    }
}
/* Konto GOG rows (NAV_GOG): commands for the GOG account worker; the code fallback opens the keyboard. */
static void gog_item(AppShell *s,Navigation *n,const UiModel *m,int item,int enabled,AppActions *a)
{
    if(!enabled){a->notice=m&&m->gog.phase!=UI_GOG_PHASE_IDLE?UI_NOTICE_BUSY:UI_NOTICE_UNAVAILABLE;return;}
    switch(item){
    case APP_ITEM_GOG_LAN:s->gog_code_view=0;add_intent(a,UI_INTENT_GOG,0,UI_GOG_CMD_LOGIN);break;
    case APP_ITEM_GOG_CODE:
        if(m->gog.state==UI_EPIC_WAITING||m->gog.state==UI_EPIC_CONNECTING)add_intent(a,UI_INTENT_GOG,0,UI_GOG_CMD_CANCEL);   /* the LAN page closes */
        s->gog_code_view=1;nav_focus(n,0);break;
    case APP_ITEM_GOG_CODE_ENTER:open_text(s,n,UI_PTEXT_GOG_CODE,"",TEXT_EDITOR_BYTES);break;   /* the whole address fits; never shown back */
    case APP_ITEM_GOG_CANCEL:add_intent(a,UI_INTENT_GOG,0,UI_GOG_CMD_CANCEL);break;
    case APP_ITEM_GOG_SYNC:add_intent(a,UI_INTENT_GOG,0,UI_GOG_CMD_SYNC);break;
    case APP_ITEM_GOG_LOGOUT:s->confirm_kind=APP_CONFIRM_GOG_LOGOUT;s->confirm_appid=0;nav_open(n,NAV_CONFIRM);break;
    default:break;
    }
}
static int gog_char(char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-';}
static int gog_hex(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
int app_shell_gog_code_valid(const char *t)
{
    if(!t)return 0;
    size_t a=0,n=strlen(t),len=0;
    while(a<n&&(t[a]==' '||t[a]=='"'||t[a]=='\''))++a;
    while(n>a&&(t[n-1]==' '||t[n-1]=='"'||t[n-1]=='\''))--n;
    const char *code=NULL,*end=t+n;
    for(size_t i=a;i+5<=n&&!code;++i)if(!memcmp(t+i,"code=",5))code=t+i;
    if(code){
        static const char *const prefix[2]={"https://embed.gog.com/on_login_success?","https://www.gog.com/on_login_success?"};int host=0;
        for(unsigned k=0;k<2;++k)if(n-a>=strlen(prefix[k])&&!memcmp(t+a,prefix[k],strlen(prefix[k])))host=1;
        if(!host)return 0;
        /* the "code" parameter itself (not a substring of another name) */
        const char *q=strchr(t+a,'?')+1,*v=NULL;
        while(q&&q<end&&!v){if(end-q>=5&&!memcmp(q,"code=",5))v=q+5;const char *amp=memchr(q,'&',(size_t)(end-q));q=amp?amp+1:NULL;}
        if(!v)return 0;
        for(const char *p=v;p<end&&*p!='&'&&*p!='#';){char c=*p;
            if(c=='%'){if(end-p<3||gog_hex(p[1])<0||gog_hex(p[2])<0)return 0;c=(char)(gog_hex(p[1])*16+gog_hex(p[2]));p+=3;}else ++p;
            if(!gog_char(c))return 0;++len;}
    }else{for(size_t i=a;i<n;++i){if(!gog_char(t[i]))return 0;++len;}}
    return len>=16&&len<=256;
}
int app_shell_epic_code_valid(const char *t)
{
    if(!t)return 0;
    size_t a=0,n=strlen(t);
    while(a<n&&(t[a]==' '||t[a]=='"'))++a;
    while(n>a&&(t[n-1]==' '||t[n-1]=='"'))--n;
    if(n-a!=UI_EPIC_CODE_CHARS)return 0;
    for(size_t i=a;i<n;++i){char c=t[i];if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return 0;}
    return 1;
}
/* Profile row: accept (dir 0) cycles choices / opens the key picker,
 * left/right steps values. Every change is one UI_INTENT_PROFILE_SET. */
static void profile_row(AppShell *s,Navigation *n,const UiModel *m,unsigned row,int dir,AppActions *a)
{
    const UiProfileEdit *p=&m->profile;
    if(p->state!=UI_PROFILE_READY||row>=APP_PROFILE_ALL_ROWS)return;
    int field=0;unsigned v=0;
    switch(row){
    case APP_PROFILE_MODE:{
        /* Automatycznie, Pad Xbox, DualSense, Klawiatura i mysz, Mieszany (+ PlayStation (DualShock 4) on a runtime .19). */
        unsigned count=m->runtime_caps_known&&(m->runtime_caps&UI_RUNTIME_CAP_PAD_PLAYSTATION)?6u:5u;
        unsigned pos=p->input_auto?0u:(p->mode+1u<count?p->mode+1u:1u),next=(pos+(dir<0?count-1u:1u))%count;
        if(!next){field=UI_PFIELD_INPUT_AUTO;v=0;}else{field=UI_PFIELD_MODE;v=next-1u;}
        break;
    }
    case APP_PROFILE_PRESET:{
        unsigned cur=p->preset>=GAME_PRESET_XINPUT&&p->preset<=GAME_PRESET_ARROWS?p->preset:0;
        field=UI_PFIELD_PRESET;
        v=dir<0?(cur<=GAME_PRESET_XINPUT?GAME_PRESET_ARROWS:cur-1):(cur>=GAME_PRESET_ARROWS?GAME_PRESET_XINPUT:cur+1);
        break;
    }
    case APP_PROFILE_MOUSE:field=UI_PFIELD_MOUSE;v=(p->mouse_stick+(dir<0?2u:1u))%3u;break;
    case APP_PROFILE_SPEED:{
        if(!dir)return;
        unsigned cur=p->mouse_speed,step=(dir>0?cur>=2000u:cur>2000u)?500u:100u; /* 100 up to 2000, 500 above */
        v=dir<0?(cur>APP_SPEED_MIN+step?cur-step:APP_SPEED_MIN):(cur+step<APP_SPEED_MAX?cur+step:APP_SPEED_MAX);
        if(v==cur)return;
        field=UI_PFIELD_SPEED;break;
    }
    case APP_PROFILE_DEADZONE:case APP_PROFILE_TRIGGER:{
        if(!dir)return;
        unsigned cur=row==APP_PROFILE_DEADZONE?p->deadzone:p->trigger_deadzone;
        v=dir<0?(cur>5u?cur-5u:0u):(cur+5u<APP_DEADZONE_MAX?cur+5u:APP_DEADZONE_MAX);
        if(v==cur)return;
        field=row==APP_PROFILE_DEADZONE?UI_PFIELD_DEADZONE:UI_PFIELD_TRIGGER_DEADZONE;break;
    }
    case APP_PROFILE_RUMBLE:
        if(!dir)return;
        v=dir<0?(p->rumble>10u?p->rumble-10u:0u):(p->rumble+10u<APP_RUMBLE_MAX?p->rumble+10u:APP_RUMBLE_MAX);
        if(v==p->rumble)return;
        field=UI_PFIELD_RUMBLE;break;
    case APP_PROFILE_TRIGGER_RUMBLE:case APP_PROFILE_TRIGGER_RESISTANCE:{
        if(!dir)return;
        unsigned cur=row==APP_PROFILE_TRIGGER_RUMBLE?p->trigger_rumble:p->trigger_resistance;
        v=dir<0?(cur>10u?cur-10u:0u):(cur+10u<100u?cur+10u:100u);
        if(v==cur)return;
        field=row==APP_PROFILE_TRIGGER_RUMBLE?UI_PFIELD_TRIGGER_RUMBLE:UI_PFIELD_TRIGGER_RESISTANCE;break;
    }
    case APP_PROFILE_LIGHT_BAR:field=UI_PFIELD_LIGHT_BAR;v=((p->light_bar<GAME_LIGHT_COUNT?p->light_bar:0u)+(dir<0?GAME_LIGHT_COUNT-1u:1u))%GAME_LIGHT_COUNT;break;
    case APP_PROFILE_SWITCH_PRESET:field=UI_PFIELD_SWITCH_PRESET;v=((p->switch_preset<3?p->switch_preset:0u)+(dir<0?2u:1u))%3u;break;
    case APP_PROFILE_PAD_SWITCH:field=UI_PFIELD_PAD_SWITCH;v=!p->pad_switch;break;
    case APP_PROFILE_PLAYERS:{unsigned cur=p->players>1&&p->players<=GAME_PLAYERS_MAX?p->players:1u;   /* 1..4, wraps */
        field=UI_PFIELD_PLAYERS;v=dir<0?(cur>1u?cur-1u:GAME_PLAYERS_MAX):(cur<GAME_PLAYERS_MAX?cur+1u:1u);break;}
    default:{
        if(dir)return;
        unsigned slot=row-APP_PROFILE_FIXED;
        s->bind_slot=slot;nav_open(n,NAV_KEYS);
        if(n->view==NAV_KEYS){
            unsigned count=app_shell_key_count(m);int at=app_shell_key_index(p->bindings[slot]);
            nav_keys(n,count);nav_focus(n,at>=0&&(unsigned)at<count?(unsigned)at:0);
        }
        return;
    }
    }
    add_intent(a,UI_INTENT_PROFILE_SET,p->appid,UI_PROFILE_VALUE(field,v));
}
static void open_text(AppShell *s,Navigation *n,unsigned field,const char *text,unsigned limit)
{
    s->text_field=field;text_editor_begin(&s->text,text,limit);nav_open(n,NAV_TEXT);
}
/* "Profil gry" hub row: accept (dir 0) opens a sub-screen or cycles, left/right step values, square (dir 2) restores
 * the automatic value. */
static void game_profile_row(AppShell *s,Navigation *n,const UiModel *m,unsigned row,int dir,AppActions *a)
{
    const UiProfileEdit *p=&m->profile;
    if(p->state!=UI_PROFILE_READY||!app_shell_game_profile_shown(m,row))return;
    int field=0;unsigned v=0;
    switch(row){
    case APP_GP_EXECUTABLE: case APP_GP_WORKDIR:
        if(dir==2){field=row==APP_GP_EXECUTABLE?UI_PFIELD_EXECUTABLE:UI_PFIELD_WORKDIR;v=0;break;}
        if(dir)return;
        if(m->profile_files.state==UI_FILES_MISSING&&m->profile_files.appid==p->appid){a->notice=UI_NOTICE_FILES_MISSING;return;}
        s->pick_kind=row==APP_GP_EXECUTABLE?APP_PICK_EXECUTABLE:APP_PICK_WORKDIR;nav_open(n,NAV_PICK);
        if(n->view==NAV_PICK){nav_list(n,app_shell_pick_count(m,s->pick_kind));nav_focus(n,app_shell_pick_current(m,s->pick_kind));}
        return;
    case APP_GP_ARGUMENTS:
        if(dir==2){field=UI_PFIELD_ARGS_RESET;break;}
        if(dir)return;
        open_text(s,n,UI_PTEXT_ARGUMENTS,p->arguments,UI_ARGS_BYTES-1u);return;
    case APP_GP_GRAPHICS:
        if(dir==2){field=UI_PFIELD_GRAPHICS;v=0;break;}
        field=UI_PFIELD_GRAPHICS;v=((p->graphics<GAME_GRAPHICS_CHOICES?p->graphics:0u)+(dir<0?GAME_GRAPHICS_CHOICES-1u:1u))%GAME_GRAPHICS_CHOICES;break; /* 0 = automatic */
    case APP_GP_DDRAW:if(dir==2)return;field=UI_PFIELD_DDRAW;v=p->ddraw?GAME_DDRAW_GAME:GAME_DDRAW_WINE;break;
    case APP_GP_CLOUD:{   /* Domyślnie -> Włączona -> Wyłączona (left: back); square: Domyślnie */
        static const unsigned char next[3]={GAME_CLOUD_ON,GAME_CLOUD_DEFAULT,GAME_CLOUD_OFF},prev[3]={GAME_CLOUD_OFF,GAME_CLOUD_ON,GAME_CLOUD_DEFAULT};
        unsigned mode=p->cloud_off?GAME_CLOUD_OFF:p->cloud_on?GAME_CLOUD_ON:GAME_CLOUD_DEFAULT;
        field=UI_PFIELD_CLOUD;v=dir==2?GAME_CLOUD_DEFAULT:dir<0?prev[mode]:next[mode];break;}
    case APP_GP_STEAM:   /* Automatycznie -> steam_api -> steamclient; square back to automatic */
        field=UI_PFIELD_STEAM;v=dir==2?GAME_STEAM_AUTO:((p->steam_mode<=GAME_STEAM_CLIENT?p->steam_mode:0u)+(dir<0?2u:1u))%3u;break;
    case APP_GP_WINDOWS_LANGUAGE:
    case APP_GP_LANGUAGE:{   /* cross: list; left/right: previous/next; square: default */
        int windows=row==APP_GP_WINDOWS_LANGUAGE,kind=windows?APP_PICK_WINDOWS_LANGUAGE:APP_PICK_LANGUAGE;
        field=windows?UI_PFIELD_WINDOWS_LANGUAGE:UI_PFIELD_LANGUAGE;
        if(dir==2)break;
        unsigned rows=app_shell_pick_count(m,kind),at=app_shell_pick_current(m,kind);
        if(!dir){s->pick_kind=kind;nav_open(n,NAV_PICK);if(n->view==NAV_PICK){nav_list(n,rows);nav_focus(n,at);}return;}
        at=(at+(dir<0?rows-1u:1u))%rows;
        v=windows?at:at?p->language_choices[at-1]:0u;break;
    }
    case APP_GP_CONTROLS:if(!dir)nav_open(n,NAV_PROFILE);return;
    case APP_GP_RUNTIME:if(!dir)nav_open(n,NAV_RUNTIME);return;
    case APP_GP_CONFIG:
        if(dir||m->config_busy)return;
        nav_open(n,NAV_CONFIG_FILES);add_intent(a,UI_INTENT_CONFIG,p->appid,CONFIG_SCAN);return;
    case APP_GP_PRESETS:   /* L3: the menu over the hub (the editor stays open); the list is read again */
        if(dir||m->preset_feature!=UI_FEATURE_READY)return;
        open_menu(s,n,APP_MENU_PRESETS,p->appid);add_intent(a,UI_INTENT_PRESET,p->appid,UI_PRESET_VALUE(UI_PRESET_CMD_LIST,0,0));return;
    default:return;
    }
    add_intent(a,UI_INTENT_PROFILE_SET,p->appid,UI_PROFILE_VALUE(field,v));
}
/* Runtime options row: accept/right next value, left previous, square clears an environment variable. */
static void runtime_row(AppShell *s,Navigation *n,const UiModel *m,unsigned row,int dir,AppActions *a)
{
    const UiProfileEdit *p=&m->profile;
    if(p->state!=UI_PROFILE_READY||row>=APP_RT_ALL_ROWS)return;
    if(!app_shell_runtime_row_enabled(m,row)){if(dir!=2)a->notice=UI_NOTICE_UNAVAILABLE;return;}
    int field=0;unsigned v=0,step=dir<0?1u:0u;   /* step 1: backwards */
    switch(row){
    case APP_RT_DESKTOP:{
        if(dir==2)return;
        unsigned cur=desktop_choice(p);if(p->desktop_width&&!cur)cur=0;
        field=UI_PFIELD_DESKTOP;v=(cur+(step?UI_DESKTOP_CHOICES-1u:1u))%UI_DESKTOP_CHOICES;break;
    }
    case APP_RT_SCALING:if(dir==2)return;field=UI_PFIELD_SCALING;v=((p->scaling<3?p->scaling:0u)+(step?2u:1u))%3u;break;
    case APP_RT_VIEW:if(dir==2)return;field=UI_PFIELD_VIEW;v=!p->view;break;
    case APP_RT_FPS:if(dir==2)return;field=UI_PFIELD_FPS;v=((p->show_fps<3?p->show_fps:0u)+(step?2u:1u))%3u;break;   /* GAME_FPS_* */
    case APP_RT_CPU:if(dir==2)return;field=UI_PFIELD_CPU;v=((p->cpu<3?p->cpu:0u)+(step?2u:1u))%3u;break;
    case APP_RT_THREADS:if(dir==2)return;field=UI_PFIELD_THREADS;v=!p->thread_scheduling;break;
    case APP_RT_SHARED_INPUT:if(dir==2)return;field=UI_PFIELD_SHARED_INPUT;v=!p->shared_input;break;
    case APP_RT_FAST_CLOCK:if(dir==2)return;field=UI_PFIELD_FAST_CLOCK;v=!p->fast_clock;break;
    case APP_RT_WINE_DEBUG:if(dir==2)return;field=UI_PFIELD_WINE_DEBUG;v=((p->wine_debug<3?p->wine_debug:0u)+(step?2u:1u))%3u;break;
    /* runtime .19 (record version 12) */
    case APP_RT_AUDIO:if(dir==2)return;field=UI_PFIELD_AUDIO;v=((p->audio<3?p->audio:0u)+(step?2u:1u))%3u;break;
    case APP_RT_REFRESH:if(dir==2)return;field=UI_PFIELD_REFRESH;v=((p->refresh<3?p->refresh:0u)+(step?2u:1u))%3u;break;   /* Domyślne, Włączone, Wyłączone */
    case APP_RT_OVERLAY:if(dir==2)return;field=UI_PFIELD_OVERLAY;v=((p->overlay<3?p->overlay:0u)+(step?2u:1u))%3u;break;
    case APP_RT_GUARD:if(dir==2)return;field=UI_PFIELD_GUARD;v=!p->guard;break;
    case APP_RT_NO_FRAME:if(dir==2)return;field=UI_PFIELD_NO_FRAME;v=((p->no_frame<4?p->no_frame:0u)+(step?3u:1u))%4u;break;
    case APP_RT_CHILDREN:if(dir==2)return;field=UI_PFIELD_CHILDREN;v=!p->children;break;   /* runtime .23 (record version 13) */
    case APP_RT_DXVK:if(dir==2)return;field=UI_PFIELD_DXVK;v=p->dxvk==GAME_DXVK_3?GAME_DXVK_DEFAULT:GAME_DXVK_3;break;   /* runtime .23 (record version 14) */
    case APP_RT_D3DX:if(dir==2)return;field=UI_PFIELD_D3DX;v=((p->d3dx<3?p->d3dx:0u)+(step?2u:1u))%3u;break;   /* 1.2.8 (record version 15) */
    case APP_RT_FPS_LIMIT:if(dir==2)return;field=UI_PFIELD_FPS_LIMIT;v=app_shell_fps_limit_next(p->fps_limit,app_shell_profile_120(m),step);break;
    case APP_RT_SUD:if(dir==2)return;field=UI_PFIELD_SUD;v=p->sud==GAME_SUD_ON?GAME_SUD_OFF:GAME_SUD_ON;break;   /* 1.4.5 */
    case APP_RT_CPU_CORES:if(dir==2)return;field=UI_PFIELD_CPU_CORES;
        v=((p->cpu_cores<GAME_CPU_CORES_COUNT?p->cpu_cores:0u)+(step?GAME_CPU_CORES_COUNT-1u:1u))%GAME_CPU_CORES_COUNT;break;
    case APP_RT_WINE_CHANNELS:
        if(dir==2){if(p->wine_channels[0]){a->text_field=UI_PTEXT_WINE_CHANNELS;a->text_appid=p->appid;memset(a->text,0,sizeof(a->text));}return;}
        if(!dir)open_text(s,n,UI_PTEXT_WINE_CHANNELS,p->wine_channels,UI_WINE_CHANNELS_BYTES-1u);
        return;
    default:{
        unsigned slot=row-APP_RT_ENV;
        if(dir==2){if(slot<p->env_count){field=UI_PFIELD_ENV_CLEAR;v=slot;break;}return;}
        if(dir)return;
        open_text(s,n,UI_PTEXT_ENV+slot,slot<p->env_count&&slot<UI_ENV_MAX?p->env[slot]:"",UI_ENV_BYTES-1u);return;
    }
    }
    add_intent(a,UI_INTENT_PROFILE_SET,p->appid,UI_PROFILE_VALUE(field,v));
}
/* The same keyboard and confirmation dialog as the other profile fields. */
static void config_button(AppShell *s,Navigation *n,const UiModel *m,unsigned button,AppActions *a)
{
    const GameConfig *g=m->config;unsigned row=n->exit_choice;
    if(!g||g->appid!=m->profile.appid)return;
    if(button&(NAV_L2|NAV_R2)){
        nav_focus(n,button&NAV_R2?row+8:row>=8?row-8:0);return;
    }
    if(n->view==NAV_CONFIG_FILES){
        if((button&NAV_ACCEPT)&&row<g->count){
            memset(s->config_find,0,sizeof(s->config_find));
            nav_open(n,NAV_CONFIG_LINES);add_intent(a,UI_INTENT_CONFIG,g->appid,UI_CONFIG_VALUE(CONFIG_OPEN,row));
        }
        return;
    }
    if(!g->opened)return;
    const GameConfigDoc *d=&g->doc;
    if((button&NAV_OPTIONS)&&d->count){open_text(s,n,UI_PTEXT_CONFIG_FIND,s->config_find,sizeof(s->config_find)-1);return;}
    if(g->readonly)return;
    if((button&NAV_TRIANGLE)&&(!d->count||row<d->count))open_text(s,n,UI_PTEXT_CONFIG_ADD+row,"",TEXT_EDITOR_BYTES);
    else if((button&NAV_ACCEPT)&&row<d->count&&strlen(game_config_line(d,row))<=TEXT_EDITOR_BYTES)
        open_text(s,n,UI_PTEXT_CONFIG_EDIT+row,game_config_line(d,row),TEXT_EDITOR_BYTES);
    else{
        int kind=(button&NAV_SQUARE)&&row<d->count?APP_CONFIRM_CONFIG_DELETE:
                 (button&NAV_L1)&&g->previous?APP_CONFIRM_CONFIG_RESTORE:(button&NAV_R1)&&g->original?APP_CONFIRM_CONFIG_ORIGINAL:0;
        if(kind){s->config_row=row;s->confirm_kind=kind;s->confirm_appid=g->appid;nav_open(n,NAV_CONFIRM);}
    }
}
/* NAV_TEXT "Zapisz": the runtime's rules (prospero_env.h) are checked here so the keyboard stays open with the reason. */
static void text_apply(AppShell *s,Navigation *n,const UiModel *m,AppActions *a)
{
    const UiProfileEdit *p=&m->profile;
    const char *t=s->text.draft;
    if(s->text_field==UI_PTEXT_CONFIG_FIND){
        size_t len=strlen(t);
        if(!len||len>=sizeof(s->config_find)){s->text.error=APP_TEXT_EMPTY_ERROR;return;}
        if(!m->config||!m->config->opened||!n->depth)return;
        const GameConfigDoc *d=&m->config->doc;
        for(unsigned i=1;i<=d->count;++i){
            unsigned row=(n->history[n->depth-1].focus+i)%d->count;
            for(const char *p=game_config_line(d,row);*p;++p)if(!strncasecmp(p,t,len)){
                memcpy(s->config_find,t,len+1);nav_back(n);nav_focus(n,row);return;
            }
        }
        s->text.error=APP_TEXT_FIND_ERROR;return;
    }
    if(s->text_field>=UI_PTEXT_CONFIG_EDIT&&s->text_field<UI_PTEXT_CONFIG_ADD+GAME_CONFIG_LINES){
        a->text_field=s->text_field;a->text_appid=p->appid;memcpy(a->text,t,sizeof(a->text));nav_back(n);return;
    }
    if(s->text_field==UI_PTEXT_EPIC_CODE){
        if(!app_shell_epic_code_valid(t)){s->text.error=APP_TEXT_CODE_ERROR;return;}
        a->text_field=s->text_field;a->text_appid=0;memcpy(a->text,s->text.draft,sizeof(a->text));
        nav_back(n);return;
    }
    if(s->text_field==UI_PTEXT_GOG_CODE){   /* the typed text stays in the keyboard with the reason */
        if(!app_shell_gog_code_valid(t)){s->text.error=APP_TEXT_GOG_ERROR;return;}
        a->text_field=s->text_field;a->text_appid=0;memcpy(a->text,s->text.draft,sizeof(a->text));
        nav_back(n);return;
    }
    if(local_text(s->text_field)){
        /* "Zmień nazwę…" ("" restores the folder's name) / "Wyszukaj dane gry…" (then its results) of the game on screen. */
        if(s->text_field==UI_PTEXT_LOCAL_QUERY){size_t k=0;while(t[k]==' ')++k;if(!t[k]){s->text.error=APP_TEXT_EMPTY_ERROR;return;}}
        unsigned field=s->text_field;
        a->text_field=field;a->text_appid=s->game_appid;memcpy(a->text,s->text.draft,sizeof(a->text));
        nav_back(n);if(field==UI_PTEXT_LOCAL_QUERY)nav_open(n,NAV_META);
        return;
    }
    if(preset_text(s->text_field)){   /* L3: a preset's name (checked again on the worker: 1..47 bytes, unique) */
        size_t k=0;while(t[k]==' ')++k;if(!t[k]){s->text.error=APP_TEXT_EMPTY_ERROR;return;}
        a->text_field=s->text_field;a->text_appid=s->game_appid;memcpy(a->text,s->text.draft,sizeof(a->text));
        if(s->text_field!=UI_PTEXT_PRESET_NAME)s->menu_kind=APP_MENU_PRESETS;
        nav_back(n);return;
    }
    if(s->text_field==UI_PTEXT_SGDB_QUERY){   /* back to the picker, which lists again with the typed name */
        size_t k=0;while(t[k]==' ')++k;if(!t[k]){s->text.error=APP_TEXT_EMPTY_ERROR;return;}
        a->text_field=s->text_field;a->text_appid=s->game_appid;memcpy(a->text,s->text.draft,sizeof(a->text));
        nav_back(n);return;
    }
    if(s->text_field==UI_PTEXT_SGDB_KEY){
        if(!key_chars_valid(t)){s->text.error=APP_TEXT_KEY_ERROR;return;}
        a->text_field=s->text_field;a->text_appid=0;memcpy(a->text,s->text.draft,sizeof(a->text));
        nav_back(n);return;
    }
    if(s->text_field==UI_PTEXT_ARGUMENTS){
        int code=prospero_arguments_check(t);
        if(code){s->text.error=APP_TEXT_ARGS_ERROR+code;return;}
    }else if(s->text_field==UI_PTEXT_WINE_CHANNELS){   /* "" removes the list */
        if(t[0]&&!prospero_winedebug_check(t)){s->text.error=APP_TEXT_WINE_ERROR;return;}
    }else if(t[0]){
        unsigned slot=s->text_field-UI_PTEXT_ENV;
        int code=prospero_env_check(t,p->show_fps);
        for(unsigned i=0;!code&&i<p->env_count&&i<UI_ENV_MAX;++i)if(i!=slot&&prospero_env_same_name(t,p->env[i]))code=PROSPERO_ENV_DUPLICATE;
        if(code){s->text.error=code;return;}
    }
    if(p->state!=UI_PROFILE_READY)return;
    a->text_field=s->text_field;a->text_appid=p->appid;memcpy(a->text,s->text.draft,sizeof(a->text));
    nav_back(n);
}
/* ---- typing: pad shortcuts of the keyboards and the USB keyboard (docs/TEXT_INPUT.md) ---- */
static void search_apply(AppShell *s,Navigation *n,AppActions *a,int ui2)
{
    a->query_set=1;memcpy(a->query,s->search.draft,sizeof(a->query));search_query_trim(a->query);nav_back(n);
    if(ui2){a->focus_first=1;s->restore_frames=0;}
    memset(&s->search,0,sizeof(s->search));s->search_active=0;
}
/* L1 "Usuń znak", R1 space, L2/R2 caret, triangle "Wyczyść", R3 one-shot Shift (Options, L3, square: the callers). */
static void search_pad(SearchEditor *e,unsigned p)
{
    if(p&NAV_L1)(void)search_editor_edit(e,TEXT_ERASE_BACK);else if(p&NAV_R1)(void)search_editor_key(e,SEARCH_SPACE);
    else if(p&NAV_L2)(void)search_editor_edit(e,TEXT_MOVE_LEFT);else if(p&NAV_R2)(void)search_editor_edit(e,TEXT_MOVE_RIGHT);
    else if(p&NAV_TRIANGLE)(void)search_editor_edit(e,TEXT_ERASE_ALL);else if(p&NAV_R3)search_editor_shift(e);
}
static void text_pad(TextEditor *e,unsigned p)
{
    if(p&NAV_L1)(void)text_editor_edit(e,TEXT_ERASE_BACK);else if(p&NAV_R1)(void)text_editor_key(e,SEARCH_SPACE);
    else if(p&NAV_L2)(void)text_editor_edit(e,TEXT_MOVE_LEFT);else if(p&NAV_R2)(void)text_editor_edit(e,TEXT_MOVE_RIGHT);
    else if(p&NAV_TRIANGLE)(void)text_editor_edit(e,TEXT_ERASE_ALL);else if(p&NAV_R3)text_editor_shift(e);
}
static unsigned key_op(unsigned kind)
{
    return kind==KBD_BACKSPACE?TEXT_ERASE_BACK:kind==KBD_DELETE?TEXT_ERASE_FORWARD:kind==KBD_LEFT?TEXT_MOVE_LEFT:
           kind==KBD_RIGHT?TEXT_MOVE_RIGHT:kind==KBD_HOME?TEXT_MOVE_HOME:kind==KBD_END?TEXT_MOVE_END:0u;
}
void app_shell_keys(AppShell *s,const KbdEvent *keys,unsigned count)
{
    if(!s||!keys)return;
    for(unsigned i=0;i<count&&s->key_count<APP_KEY_QUEUE;++i)s->keys[s->key_count++]=keys[i];
}
/* The queued USB keys, in order: the open keyboard takes them; in the UI 2.0 library a typed character opens a new search. */
static void typed_keys(AppShell *s,Navigation *n,const NetworkStatus *net,const UiModel *m,AppActions *a,int ui2,int ready)
{
    for(unsigned i=0;i<s->key_count&&i<APP_KEY_QUEUE;++i){
        const KbdEvent *k=&s->keys[i];unsigned op=key_op(k->kind);
        if(n->view==NAV_SEARCH&&s->search_active){
            if(k->kind==KBD_CHAR)(void)search_editor_insert(&s->search,k->text);
            else if(op)(void)search_editor_edit(&s->search,op);
            else if(k->kind==KBD_ENTER)search_apply(s,n,a,ui2);
            else if(k->kind==KBD_ESCAPE)nav_back(n);
        }else if(n->view==NAV_TEXT&&m){
            if(k->kind==KBD_CHAR)(void)text_editor_insert(&s->text,k->text);
            else if(op)(void)text_editor_edit(&s->text,op);
            else if(k->kind==KBD_ENTER)text_apply(s,n,m,a);
            else if(k->kind==KBD_ESCAPE)nav_back(n);
        }else if(ui2&&n->view==NAV_LICENSES&&k->kind==KBD_CHAR&&k->text[0]!=' '&&ready&&library_known(net,m)){
            open_search(s,n,net);search_editor_begin(&s->search,"");(void)search_editor_insert(&s->search,k->text);
        }
    }
    volatile char *w=(volatile char *)s->keys;for(size_t i=0;i<sizeof(s->keys);++i)w[i]=0;   /* typed text may be a secret */
    s->key_count=0;
}
static void ui2_update(AppShell *s,Navigation *n,const Navigation *b,const NetworkStatus *net,const UiModel *m,AppActions *a)
{
    int known=library_known(net,m),ready=known&&net->catalog&&net->licenses_state==2;
    int accepted=n->accepts!=b->accepts;
    unsigned pressed=n->view==b->view?n->pressed:0; /* extra buttons act on the view they were pressed on */
    int signed_in=known&&net->logout_state!=LOGOUT_PENDING&&net->logout_state!=LOGOUT_ERROR;
    if(!signed_in){s->grid_appid=0;s->restore_frames=0;}
    if(!session_known(net))s->catalog_requested=0;   /* Steam's library: asked once per Steam sign-in */
    /* Session lost: per-game screens and dialogs close (the library rule then asks to sign in). */
    /* (The keyboard of a Settings secret and the Epic logout question belong to Ustawienia, not to a game.) */
    /* (Nor do "Wyczyść cache" and the sign-in question of a signed-out platform's game.) */
    int settings_dialog=(n->view==NAV_TEXT&&(s->text_field==UI_PTEXT_SGDB_KEY||s->text_field==UI_PTEXT_EPIC_CODE||s->text_field==UI_PTEXT_GOG_CODE))||
                        (n->view==NAV_CONFIRM&&(s->confirm_kind==APP_CONFIRM_EPIC_LOGOUT||s->confirm_kind==APP_CONFIRM_CLEAR_CACHE||s->confirm_kind==APP_CONFIRM_DATA_CLEAN||
                                                s->confirm_kind==APP_CONFIRM_SIGN_IN||s->confirm_kind==APP_CONFIRM_GOG_LOGOUT||APP_CONFIRM_IS_SYSTEM(s->confirm_kind)))||
                        (n->view==NAV_CONTEXT&&(APP_MENU_IS_SYSTEM(s->menu_kind)||s->menu_kind==APP_MENU_OFFLINE))||
                        (n->view==NAV_INSTALL&&s->offline_pick.id)||(n->view==NAV_CONFIRM&&s->confirm_kind==APP_CONFIRM_CANCEL&&OFFLINE_JOB_ID(s->confirm_appid));
    if(!signed_in&&(game_view(n->view)||(n->view==NAV_REPORT&&s->report_mode!=ISSUE_REPORT_BUG))&&!settings_dialog){
        if(n->view==NAV_REPORT)nav_back(n);
        for(unsigned guard=0;guard<NAV_HISTORY_LIMIT+1&&game_view(n->view);++guard)nav_back(n);
        s->confirm_kind=APP_CONFIRM_NONE;
        if(n->view==NAV_LICENSES)nav_replace(n,account_view(n,net));
    }
    if(n->view==NAV_LICENSES){uint32_t id=window_appid(m,n->exit_choice);if(id)s->grid_appid=id;}
    int left_dialog=0;      /* an item already closed the Cloud dialog / launch screen this frame */
    /* ---- cross ---- */
    if(accepted){
        if(b->view==NAV_MENU&&b->selected>=NAV_CAROUSEL_FOCUS&&n->view==NAV_MENU){
            unsigned i=b->selected-NAV_CAROUSEL_FOCUS;
            uint32_t id=i<m->carousel_count&&i<UI_CAROUSEL_MAX?m->carousel[i].appid:0;
            if(ready&&id)open_game(s,n,id);
            /* No library (nobody signed in): an installed game shown on Start asks to sign in to its platform. */
            else if(!known&&id&&app_shell_sign_in_needed(net,m,id)>=0){s->confirm_kind=APP_CONFIRM_SIGN_IN;s->confirm_appid=id;s->game_appid=id;nav_open(n,NAV_CONFIRM);}
        }else if(b->view==NAV_LICENSES&&n->view==NAV_LICENSES){
            uint32_t id=window_appid(m,b->exit_choice);
            if(ready&&id)open_game(s,n,id);
        }else if(b->view==NAV_GAME&&n->view==NAV_GAME&&s->desc_open){
            /* Tab "Opis": cross asks again for a description that failed ("Spróbuj ponownie"); the menu is not shown. */
            if(m->detail.game.appid==s->game_appid&&m->detail.full_state==UI_DESC_ERROR)add_intent(a,UI_INTENT_DESC_RETRY,s->game_appid,0);
        }else if((b->view==NAV_GAME||b->view==NAV_CONTEXT||b->view==NAV_CLOUD||b->view==NAV_LAUNCH)&&n->view==b->view){
            if(b->exit_choice<s->item_count){
                AppMenuItem it=s->items[b->exit_choice];s->run_index=it.index;run_item(s,n,net,m,it.item,it.enabled,a);
                left_dialog=n->view!=b->view;
            }
        }else if((b->view==NAV_SETTINGS||b->view==NAV_SETTINGS_GROUP)&&n->view==b->view){
            if(b->exit_choice<s->item_count){
                AppMenuItem it=s->items[b->exit_choice];
                /* "Runtime" / "Aplikacja": the actions of the former menus (asked first where they were; the group stays open) */
                if(it.item>=APP_ITEM_RT_DOWNLOAD&&it.item<=APP_ITEM_UPD_RESTART){s->run_index=it.index;run_item(s,n,net,m,it.item,it.enabled,a);}
                else settings_item(s,n,m,it.item,it.enabled,0,a);
            }
        }else if(b->view==NAV_DETAIL&&n->view==NAV_DETAIL){   /* Pomoc: the topic's page */
            if(b->exit_choice==APP_HELP_REPORT){
                s->report_mode=ISSUE_REPORT_BUG;s->report_include_name=s->report_name_available=0;nav_open(n,NAV_REPORT);
            }else if(b->exit_choice<APP_HELP_COUNT){s->help_topic=b->exit_choice;nav_open(n,NAV_HELP_PAGE);if(n->view==NAV_HELP_PAGE)nav_focus(n,0);}
        }else if(b->view==NAV_REPORT&&n->view==NAV_REPORT){
            if(s->report_mode!=ISSUE_REPORT_BUG&&s->report_name_available)s->report_include_name^=1;
        }else if(b->view==NAV_EPIC&&n->view==NAV_EPIC){
            if(b->exit_choice<s->item_count){AppMenuItem it=s->items[b->exit_choice];epic_item(s,n,m,it.item,it.enabled,a);}
        }else if(b->view==NAV_GOG&&n->view==NAV_GOG){
            if(b->exit_choice<s->item_count){AppMenuItem it=s->items[b->exit_choice];gog_item(s,n,m,it.item,it.enabled,a);}
        }else if(b->view==NAV_ACCOUNTS&&n->view==NAV_ACCOUNTS){
            /* Konto Steam (row 0) is opened by navigation, like every other screen of Steam's account. */
            if(b->exit_choice<s->item_count){AppMenuItem it=s->items[b->exit_choice];if(it.item!=APP_ITEM_ACCOUNT_STEAM)settings_item(s,n,m,it.item,it.enabled,0,a);}
        }else if((b->view==NAV_PROFILE||b->view==NAV_GAME_PROFILE)&&n->view==b->view){
            if(m->profile.state==UI_PROFILE_FAILED)add_intent(a,UI_INTENT_PROFILE_RESET,m->profile.appid?m->profile.appid:s->game_appid,0);
            else if(b->view==NAV_PROFILE)profile_row(s,n,m,app_shell_profile_logical(m,b->exit_choice),0,a);
            else game_profile_row(s,n,m,app_shell_game_profile_logical(m,b->exit_choice),0,a);
        }else if(b->view==NAV_RUNTIME&&n->view==NAV_RUNTIME){
            runtime_row(s,n,m,app_shell_runtime_logical(m,b->exit_choice),0,a);
        }else if((b->view==NAV_CONFIG_FILES||b->view==NAV_CONFIG_LINES)&&n->view==b->view){
            config_button(s,n,m,NAV_ACCEPT,a);
        }else if(b->view==NAV_PICK&&n->view==NAV_PICK){
            if(m->profile.state==UI_PROFILE_READY&&b->exit_choice<app_shell_pick_count(m,s->pick_kind)){
                if(s->pick_kind==APP_PICK_LANGUAGE)   /* row 0 Automatycznie, else the game's language of that row */
                    add_intent(a,UI_INTENT_PROFILE_SET,m->profile.appid,
                               UI_PROFILE_VALUE(UI_PFIELD_LANGUAGE,b->exit_choice?m->profile.language_choices[b->exit_choice-1]:0u));
                else add_intent(a,UI_INTENT_PROFILE_SET,m->profile.appid,
                                UI_PROFILE_VALUE(s->pick_kind==APP_PICK_WINDOWS_LANGUAGE?UI_PFIELD_WINDOWS_LANGUAGE:s->pick_kind==APP_PICK_EXECUTABLE?UI_PFIELD_EXECUTABLE:UI_PFIELD_WORKDIR,b->exit_choice));
                nav_back(n);
            }
        }else if(b->view==NAV_COVER&&n->view==NAV_COVER){
            const UiCoverPick *p=&m->cover_pick;unsigned count=p->count<UI_PICK_COVERS?p->count:UI_PICK_COVERS,row=b->exit_choice;
            if(p->apply==UI_APPLY_RUNNING)a->notice=UI_NOTICE_BUSY;
            else if(row<count){
                if(p->items[row].state==COVER_READY&&!p->items[row].chosen)add_intent(a,UI_INTENT_COVER_SET,s->game_appid,row);
                else if(p->items[row].state!=COVER_READY)a->notice=UI_NOTICE_UNAVAILABLE;
            }else if(row==count&&row<app_shell_cover_rows(m)){
                if(p->custom)add_intent(a,UI_INTENT_COVER_SET,s->game_appid,UI_COVER_RESTORE);else a->notice=UI_NOTICE_UNAVAILABLE;
            }else if((int)row==app_shell_cover_search_row(m)){
                /* "Szukaj inną nazwą…": the last typed name, else the game's (docs/GAME_COVERS.md "SteamGridDB dla gier spoza Steam") */
                const char *name=p->query[0]?p->query:m->detail.game.appid==s->game_appid?m->detail.game.name:"";
                open_text(s,n,UI_PTEXT_SGDB_QUERY,name,UI_SGDB_QUERY_BYTES-1u);
            }
        }else if(b->view==NAV_TEXT&&n->view==NAV_TEXT){
            unsigned key=b->exit_choice;
            if(key==SEARCH_APPLY)text_apply(s,n,m,a);
            else if(key==SEARCH_CANCEL)nav_back(n);
            else (void)text_editor_key(&s->text,key);
        }else if(b->view==NAV_KEYS&&n->view==NAV_KEYS){
            if(b->exit_choice<app_shell_key_count(m)&&s->bind_slot<UI_BIND_COUNT&&m->profile.state==UI_PROFILE_READY)
                add_intent(a,UI_INTENT_PROFILE_SET,m->profile.appid,
                           UI_PROFILE_VALUE(UI_PFIELD_BIND+(int)s->bind_slot,app_shell_key_binding(b->exit_choice)));
            nav_back(n);
        }else if(b->view==NAV_INSTALL&&n->view==NAV_INSTALL){
            if(b->exit_choice<m->target_count&&b->exit_choice<UI_TARGET_MAX){
                const UiTarget *t=&m->targets[b->exit_choice];
                int same=m->detail.game.appid==s->game_appid&&m->detail.target_id==t->id;
                uint64_t need=s->offline_pick.id||m->detail.game.appid!=s->game_appid?0:s->install_move?m->detail.size_on_disk:m->detail.required_bytes;
                /* A drive the dialog itself shows as unusable keeps the dialog open with the reason. */
                if(t->status!=0)a->notice=UI_NOTICE_NO_TARGET;
                else if(s->install_move&&same)a->notice=UI_NOTICE_SAME_TARGET;
                else if(s->offline_pick.id&&s->offline_pick.packed&&ui_target_usable(t)<offline_zip_space(&s->offline_pick,t->block_size))a->notice=UI_NOTICE_NO_SPACE;
                else if(need&&t->free_bytes<need+64ull*1024ull*1024ull)a->notice=UI_NOTICE_NO_SPACE;
                else if(s->offline_pick.id){add_intent(a,UI_INTENT_OFFLINE_INSTALL,s->offline_pick.id,t->id);nav_back(n);}
                else{add_intent(a,s->install_local?UI_INTENT_LOCAL_MOVE:s->install_move?UI_INTENT_MOVE:UI_INTENT_INSTALL,s->game_appid,t->id);nav_back(n);}
            }
        }else if(b->view==NAV_CONFIRM&&n->view==NAV_CONFIRM&&s->confirm_kind==APP_CONFIRM_BRANCH&&b->exit_choice==1){
            const SteamBranchView *v=&m->branches;
            if(v->appid==s->confirm_appid&&v->state==BRANCH_CONFIRM&&v->index==s->branch_index){
                add_intent(a,UI_INTENT_BRANCH_SET,s->confirm_appid,v->token);nav_back(n);close_menu(n);}
            else if(v->state==BRANCH_ESTIMATING)a->notice=UI_NOTICE_BUSY;
            else nav_back(n);
        }else if(b->view==NAV_CONFIRM&&n->view==NAV_CONFIRM&&s->confirm_kind==APP_CONFIRM_DATA_CLEAN&&b->exit_choice==1&&
                 !(m&&m->data_clean.state==UI_DATA_READY&&m->data_clean.games)){
            /* Still scanning: the dialog waits for "N gier, X GB"; nothing found / the scan failed: it closes. */
            if(m&&m->data_clean.state==UI_DATA_SCANNING)a->notice=UI_NOTICE_BUSY;else{s->confirm_kind=APP_CONFIRM_NONE;nav_back(n);}
        }else if(b->view==NAV_CONFIRM&&n->view==NAV_CONFIRM&&(b->exit_choice==1||(b->exit_choice==2&&app_shell_confirm_choices(s->confirm_kind)>2))){
            uint32_t purge=b->exit_choice==2?UI_REMOVE_PURGE:0;   /* "Usuń grę i dane" */
            if(s->confirm_kind==APP_CONFIRM_UNINSTALL)add_intent(a,UI_INTENT_UNINSTALL,s->confirm_appid,purge);
            else if(s->confirm_kind==APP_CONFIRM_CANCEL)add_intent(a,UI_INTENT_CANCEL,s->confirm_appid,0);
            else if(s->confirm_kind==APP_CONFIRM_EPIC_LOGOUT)add_intent(a,UI_INTENT_EPIC,0,UI_EPIC_CMD_LOGOUT);
            else if(s->confirm_kind==APP_CONFIRM_GOG_LOGOUT)add_intent(a,UI_INTENT_GOG,0,UI_GOG_CMD_LOGOUT);
            else if(s->confirm_kind==APP_CONFIRM_CLEAR_CACHE)add_intent(a,UI_INTENT_CACHE_CLEAR,0,0);
            else if(s->confirm_kind==APP_CONFIRM_TILE_REMOVE)add_intent(a,UI_INTENT_TILE_REMOVE,s->confirm_appid,0);
            else if(s->confirm_kind==APP_CONFIRM_WINDOWS_RESET)add_intent(a,UI_INTENT_WINDOWS_RESET,s->confirm_appid,0);
            else if(APP_CONFIRM_IS_CONFIG(s->confirm_kind)){
                unsigned cmd=s->confirm_kind==APP_CONFIRM_CONFIG_DELETE?CONFIG_DELETE:
                             s->confirm_kind==APP_CONFIRM_CONFIG_RESTORE?CONFIG_RESTORE:CONFIG_ORIGINAL;
                add_intent(a,UI_INTENT_CONFIG,s->confirm_appid,UI_CONFIG_VALUE(cmd,s->config_row));
            }
            else if(s->confirm_kind==APP_CONFIRM_PRESET_DELETE){
                add_intent(a,UI_INTENT_PRESET,s->confirm_appid,UI_PRESET_VALUE(UI_PRESET_CMD_DELETE,s->preset_index,0));s->menu_kind=APP_MENU_PRESETS;}
            else if(s->confirm_kind==APP_CONFIRM_LOCAL_DELETE)add_intent(a,UI_INTENT_LOCAL_DELETE,s->confirm_appid,purge);
            else if(s->confirm_kind==APP_CONFIRM_DATA_CLEAN)add_intent(a,UI_INTENT_DATA_CLEAN,0,0);
            else if(s->confirm_kind==APP_CONFIRM_RUNTIME_AUTO){
                if(m->system.job==UI_SYS_CMD_RUNTIME_AUTO&&m->system.can_cancel)add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD_CANCEL);
            }
            else if(s->confirm_kind==APP_CONFIRM_RUNTIME){
                s->runtime_attempted=1;
                add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD(s->confirm_repair?UI_SYS_CMD_REPAIR:UI_SYS_CMD_RUNTIME,0));
                s->runtime_for=s->confirm_appid;   /* 1.4.3: asked by a game's start (0: from Ustawienia) - its screens follow the job */
                s->runtime_seq=m?m->system.rt_end_seq:0;   /* ends counted before this one are not its own */
            }
            else if(s->confirm_kind==APP_CONFIRM_VALVE||s->confirm_kind==APP_CONFIRM_VALVE_FALLBACK){
                int install=b->exit_choice==1;
                add_intent(a,UI_INTENT_SYSTEM,0,UI_VALVE_DECISION(install?UI_SYS_CMD_VALVE_INSTALL:UI_SYS_CMD_VALVE_SKIP,s->valve_seen));
                s->valve_work=install;
            }else if(s->confirm_kind==APP_CONFIRM_VALVE_WORK){
                if(m->system.job==UI_SYS_CMD_VALVE_INSTALL&&m->system.can_cancel)add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD_CANCEL);
            }
            else if(s->confirm_kind==APP_CONFIRM_UPDATE_INSTALL){   /* exactly what the question showed (the bridge refuses a change) */
                a->text_field=UI_PTEXT_UPDATE_INSTALL;a->text_appid=0;snprintf(a->text,sizeof(a->text),"%s %s",s->confirm_version,s->confirm_sha256);}
            else if(s->confirm_kind==APP_CONFIRM_UPDATE_ROLLBACK)add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD(UI_SYS_CMD_ROLLBACK,0));
            else if(s->confirm_kind==APP_CONFIRM_UPDATE_RESTART)add_intent(a,UI_INTENT_SYSTEM,0,UI_SYS_CMD(UI_SYS_CMD_RESTART,0));
            int sign_in=s->confirm_kind==APP_CONFIRM_SIGN_IN?app_shell_sign_in_needed(net,m,s->confirm_appid):-1;
            s->confirm_kind=APP_CONFIRM_NONE;nav_back(n);
            /* "Zaloguj się": the platform's own account screen (Konto Steam: QR in the Steam app; Konto Epic Games). */
            if(sign_in==PROVIDER_STEAM)nav_open(n,NAV_LOGIN);
            else if(sign_in==PROVIDER_EPIC&&m->epic.feature==UI_FEATURE_READY){s->epic_code_view=0;nav_open(n,NAV_EPIC);}
            else if(sign_in==PROVIDER_GOG&&m->gog.feature==UI_FEATURE_READY){s->gog_code_view=0;nav_open(n,NAV_GOG);}
            else if(sign_in>=0)nav_open(n,NAV_ACCOUNTS);
        }else if(b->view==NAV_META&&n->view==NAV_META){
            /* A result: the game takes its AppID, name and Steam artwork (game_meta.c); back to the details. */
            if(b->exit_choice<app_shell_meta_rows(s,m)){add_intent(a,UI_INTENT_META_PICK,s->game_appid,b->exit_choice);nav_back(n);}
            else if(m->meta.state==UI_META_READY||m->meta.state==UI_META_FAILED)open_text(s,n,UI_PTEXT_LOCAL_QUERY,m->meta.query,UI_META_QUERY_BYTES-1u);
        }else if(b->view==NAV_DOWNLOADS&&n->view==NAV_DOWNLOADS){
            unsigned row=b->exit_choice,head=m->updates_feature==UI_FEATURE_READY;
            if(head&&!row){nav_open(n,NAV_UPDATES);nav_focus(n,0);}
            else if(row>=head&&row-head<m->download_count&&row-head<UI_DOWNLOAD_MAX&&signed_in&&!OFFLINE_JOB_ID(m->downloads[row-head].appid))
                open_game(s,n,m->downloads[row-head].appid);
        }else if(b->view==NAV_UPDATES&&n->view==NAV_UPDATES){
            unsigned row=b->exit_choice;
            if(row>=UI_UPDATES_ACTIONS){
                unsigned i=row-UI_UPDATES_ACTIONS;if(i<m->updates.count&&i<GAME_UPDATES_MAX)add_intent(a,UI_INTENT_UPDATES_TOGGLE,m->updates.games[i].appid,0);
            }else if(app_shell_updates_enabled(m,row)){
                if(row==0)add_intent(a,m->updates.checking?UI_INTENT_UPDATES_CANCEL:UI_INTENT_UPDATES_CHECK,0,0);
                else add_intent(a,UI_INTENT_UPDATES_ENQUEUE,0,row==2);
            }
        }else if(b->view==NAV_CDN&&n->view==NAV_CDN){
            unsigned row=b->exit_choice,p=s->cdn_provider;
            if(!row)s->cdn_provider=(p+1)%CDN_PROVIDER_COUNT;
            else if(m->cdn_provider==p+1){
                if(row==1){if(m->cdn.testing||m->cdn.connected)add_intent(a,UI_INTENT_CDN_TEST,p,0);}
                else if(row-2<=m->cdn.count)add_intent(a,UI_INTENT_CDN_SELECT,p,row-2);
            }
        }
    }
    /* ---- other buttons (DESIGN_E_G section 4 button map) ---- */
    if(pressed&&n->view==NAV_LICENSES){
        uint32_t id=window_appid(m,n->exit_choice);
        if((pressed&NAV_L3)&&app_shell_runtime_reminder(s,m)){
            s->settings_group=APP_GROUP_RUNTIME;nav_open(n,NAV_SETTINGS_GROUP);nav_focus(n,0);
        }
        else if(pressed&NAV_TRIANGLE){if(ready)open_search(s,n,net);}
        else if(pressed&NAV_SQUARE)open_menu(s,n,APP_MENU_LIBRARY,ready?id:0);
        else if(pressed&(NAV_L1|NAV_R1)){
            int tab=ui_tab_step(m,m->tab,pressed&NAV_R1?1:-1);
            add_intent(a,UI_INTENT_TAB,0,(uint32_t)tab);s->restore_appid=s->grid_appid;s->restore_frames=APP_RESTORE_FRAMES;
        }else if(pressed&(NAV_L2|NAV_R2)){if(m->total)a->jump=pressed&NAV_R2?1:-1;}
        else if(pressed&NAV_R3){if(ready&&id)add_intent(a,UI_INTENT_FAVORITE,id,0);}
    }else if(pressed&&n->view==NAV_MENU&&n->selected>=NAV_CAROUSEL_FOCUS){
        unsigned i=n->selected-NAV_CAROUSEL_FOCUS;
        uint32_t id=ready&&i<m->carousel_count&&i<UI_CAROUSEL_MAX?m->carousel[i].appid:0;
        if(id&&(pressed&NAV_R3))add_intent(a,UI_INTENT_FAVORITE,id,0);
        else if(id&&(pressed&NAV_SQUARE)){open_menu(s,n,APP_MENU_LIBRARY,id);s->menu_start=1;}
    }else if(pressed&&n->view==NAV_GAME){
        if(pressed&NAV_R3)add_intent(a,UI_INTENT_FAVORITE,s->game_appid,0);
        else if(pressed&NAV_SQUARE){
            int state=game_install(m,s->game_appid);
            if(state==UI_INSTALL_INSTALLED||state==UI_INSTALL_UPDATE)open_menu(s,n,APP_MENU_MANAGE,s->game_appid);
            else a->notice=UI_NOTICE_UNAVAILABLE;
        }else if(pressed&(NAV_L1|NAV_R1)){   /* tabs "Informacje" | "Opis" (two: either button switches) */
            if(!s->desc_open){s->desc_menu_focus=n->exit_choice;s->desc_open=1;s->desc_moves=0;++s->desc_epoch;nav_list(n,APP_DESC_ROWS);nav_focus(n,1);}
            else{s->desc_open=0;nav_list(n,s->item_count);nav_focus(n,s->desc_menu_focus);}
        }else if(s->desc_open&&(pressed&(NAV_L2|NAV_R2)))s->desc_moves+=pressed&NAV_R2?APP_DESC_PAGE:-APP_DESC_PAGE;
    }else if(pressed&&n->view==NAV_META){
        if(pressed&NAV_TRIANGLE)open_text(s,n,UI_PTEXT_LOCAL_QUERY,m->meta.query,UI_META_QUERY_BYTES-1u);   /* search again */
    }else if(pressed&&n->view==NAV_INSTALL){
        if(pressed&NAV_TRIANGLE)add_intent(a,UI_INTENT_REFRESH_TARGETS,s->game_appid,0);
    }else if(pressed&&n->view==NAV_HELP_PAGE&&(pressed&(NAV_LEFT|NAV_RIGHT|NAV_L1|NAV_R1))){
        /* the previous / next topic (no wrap at either end), from its first paragraph; Pomoc's focus follows */
        unsigned t=s->help_topic<APP_HELP_COUNT?s->help_topic:0,to=pressed&(NAV_RIGHT|NAV_R1)?(t+1<APP_HELP_COUNT?t+1:t):(t?t-1:t);
        if(to!=t){s->help_topic=to;nav_list(n,app_shell_list_count(s,n,m));nav_focus(n,0);nav_focus_view(n,NAV_DETAIL,to);a->sound=APP_SOUND_TAB;}
    }else if(pressed&&n->view==NAV_SETTINGS_GROUP){
        if((pressed&(NAV_LEFT|NAV_RIGHT))&&n->exit_choice<s->item_count){
            AppMenuItem it=s->items[n->exit_choice];settings_item(s,n,m,it.item,it.enabled,pressed&NAV_LEFT?-1:1,a);
        }else if((pressed&NAV_SQUARE)&&n->exit_choice<s->item_count&&s->items[n->exit_choice].item==APP_ITEM_SET_SGDB){
            if(m->sgdb_key==UI_SGDB_KEY_SAVED)settings_item(s,n,m,APP_ITEM_SET_SGDB_REMOVE,1,0,a);else a->notice=UI_NOTICE_UNAVAILABLE;
        }
    }else if(pressed&&!accepted&&(n->view==NAV_CONFIG_FILES||n->view==NAV_CONFIG_LINES)){
        config_button(s,n,m,pressed,a);
    }else if(pressed&&n->view==NAV_GAME_PROFILE){
        unsigned row=app_shell_game_profile_logical(m,n->exit_choice),dir=pressed&(NAV_LEFT|NAV_RIGHT);
        /* 1.4.3: a held left/right repeats only on the row (APP_GP_*) it started on: an edit can hide that row (Steam emulation
         * back to automatic) and move the next one under the focus; its repeats then wait for the release. */
        if(dir){
            int repeat=b->held_direction==dir;
            if(!repeat)s->gp_hold_row=row+1u;
            if(s->gp_hold_row==row+1u)game_profile_row(s,n,m,row,pressed&NAV_LEFT?-1:1,a);else s->gp_hold_row=0;
        }else if(pressed&NAV_SQUARE)game_profile_row(s,n,m,row,2,a);
    }else if(pressed&&n->view==NAV_RUNTIME){
        if(pressed&(NAV_LEFT|NAV_RIGHT))runtime_row(s,n,m,app_shell_runtime_logical(m,n->exit_choice),pressed&NAV_LEFT?-1:1,a);
        else if(pressed&NAV_SQUARE)runtime_row(s,n,m,app_shell_runtime_logical(m,n->exit_choice),2,a);
    }else if(pressed&&n->view==NAV_COVER){
        /* The candidates are a strip: left/right step too. */
        unsigned rows=app_shell_cover_rows(m),f=n->exit_choice;
        if((pressed&NAV_LEFT)&&f)nav_focus(n,f-1);
        else if((pressed&NAV_RIGHT)&&f+1<rows)nav_focus(n,f+1);
    }else if(pressed&&n->view==NAV_SEARCH&&s->search_active){
        if(pressed&NAV_OPTIONS)search_apply(s,n,a,1);else search_pad(&s->search,pressed);
    }else if(pressed&&n->view==NAV_TEXT){
        if(pressed&NAV_L3)text_editor_page(&s->text);
        else if((pressed&NAV_SQUARE)&&s->text_field==UI_PTEXT_ARGUMENTS){if(app_shell_args_restorable(&m->profile))text_editor_set(&s->text,m->profile.detected_arguments);}
        else if(pressed&NAV_OPTIONS)text_apply(s,n,m,a);
        else text_pad(&s->text,pressed);
    }else if(pressed&&n->view==NAV_PROFILE){
        unsigned row=app_shell_profile_logical(m,n->exit_choice);
        if(pressed&(NAV_LEFT|NAV_RIGHT))profile_row(s,n,m,row,pressed&NAV_LEFT?-1:1,a);
        else if((pressed&NAV_SQUARE)&&APP_PROFILE_IS_BINDING(row)&&m->profile.state==UI_PROFILE_READY)
            add_intent(a,UI_INTENT_PROFILE_SET,m->profile.appid,
                       UI_PROFILE_VALUE(UI_PFIELD_BIND+(int)(row-APP_PROFILE_FIXED),GAME_BIND_NONE));
    }else if(pressed&&n->view==NAV_CDN&&n->exit_choice==0&&(pressed&(NAV_LEFT|NAV_RIGHT))){
        s->cdn_provider=(s->cdn_provider+CDN_PROVIDER_COUNT+(pressed&NAV_RIGHT?1u:CDN_PROVIDER_COUNT-1u))%CDN_PROVIDER_COUNT;
    }else if(pressed&&n->view==NAV_DOWNLOADS&&n->exit_choice>=(unsigned)(m->updates_feature==UI_FEATURE_READY)&&
             n->exit_choice-(unsigned)(m->updates_feature==UI_FEATURE_READY)<m->download_count&&
             n->exit_choice-(unsigned)(m->updates_feature==UI_FEATURE_READY)<UI_DOWNLOAD_MAX){
        const UiDownload *d=&m->downloads[n->exit_choice-(unsigned)(m->updates_feature==UI_FEATURE_READY)];
        /* Paused: resume; failed (UNKNOWN with an error): "Ponów" (download_resume requeues it). */
        if(pressed&NAV_SQUARE)add_intent(a,d->state==UI_INSTALL_PAUSED||d->state==UI_INSTALL_UNKNOWN?UI_INTENT_RESUME:UI_INTENT_PAUSE,d->appid,0);
        else if(pressed&NAV_TRIANGLE){s->confirm_kind=APP_CONFIRM_CANCEL;s->confirm_appid=d->appid;s->game_appid=d->appid;nav_open(n,NAV_CONFIRM);}
    }
    if(n->view!=NAV_CONFIRM&&b->view==NAV_CONFIRM){
        if(s->confirm_kind==APP_CONFIRM_RUNTIME)s->runtime_attempted=1;   /* a declined manual prompt also wins */
        s->confirm_kind=APP_CONFIRM_NONE;
    }
    /* ---- leaving the WP-J2 screens ---- */
    /* L3: circle in a preset sub-menu goes back to the list ("Moje presety"), not to the hub. */
    if(b->view==NAV_INSTALL&&n->view!=NAV_INSTALL)s->offline_pick.id=0;
    if(b->view==NAV_CONTEXT&&APP_MENU_IS_PRESET(s->menu_kind)&&s->menu_kind!=APP_MENU_PRESETS&&n->view==NAV_GAME_PROFILE&&n->depth<b->depth){
        s->menu_kind=APP_MENU_PRESETS;nav_open(n,NAV_CONTEXT);if(n->view==NAV_CONTEXT)nav_focus(n,0);}
    if(b->view==NAV_CONFIG_FILES&&n->view!=NAV_CONFIG_FILES&&n->view!=NAV_CONFIG_LINES){
        memset(s->config_find,0,sizeof(s->config_find));add_intent(a,UI_INTENT_CONFIG,m->profile.appid,CONFIG_CLOSE);}
    /* "Moje presety" menus, their keyboard and their delete question belong to "Profil gry": the editor stays open. */
    int presets_here=(n->view==NAV_CONTEXT&&APP_MENU_IS_PRESET(s->menu_kind))||(n->view==NAV_CONFIRM&&s->confirm_kind==APP_CONFIRM_PRESET_DELETE)||
                     (n->view==NAV_TEXT&&preset_text(s->text_field));
    int presets_were=(b->view==NAV_CONTEXT&&APP_MENU_IS_PRESET(s->menu_kind))||(b->view==NAV_CONFIRM&&s->confirm_kind==APP_CONFIRM_PRESET_DELETE)||
                     (b->view==NAV_TEXT&&preset_text(s->text_field));
    if(((profile_view(b->view)&&!(b->view==NAV_TEXT&&(s->text_field==UI_PTEXT_SGDB_KEY||s->text_field==UI_PTEXT_EPIC_CODE||local_text(s->text_field)||
                                                     s->text_field==UI_PTEXT_GOG_CODE||s->text_field==UI_PTEXT_SGDB_QUERY)))||presets_were)&&
       !profile_view(n->view)&&!presets_here&&!(n->view==NAV_CONFIRM&&APP_CONFIRM_IS_CONFIG(s->confirm_kind)))
        add_intent(a,UI_INTENT_PROFILE_CLOSE,m->profile.appid,0);   /* saves pending edits */
    /* The picker stays open behind its "Szukaj inną nazwą…" keyboard; it closes when either is left elsewhere. */
    if(b->view==NAV_COVER&&n->view!=NAV_COVER&&!(n->view==NAV_TEXT&&s->text_field==UI_PTEXT_SGDB_QUERY))add_intent(a,UI_INTENT_COVER_CLOSE,s->game_appid,0);
    if(b->view==NAV_TEXT&&s->text_field==UI_PTEXT_SGDB_QUERY&&n->view!=NAV_TEXT&&n->view!=NAV_COVER)add_intent(a,UI_INTENT_COVER_CLOSE,s->game_appid,0);
    if(b->view==NAV_META&&n->view!=NAV_META&&n->view!=NAV_TEXT)add_intent(a,UI_INTENT_META_CLOSE,s->game_appid,0);
    /* Tab "Opis": a move of its 3-row list is a scroll; the list goes back to its middle row. Leaving the details closes the tab
     * (the menu row of "Informacje" is kept for the return). */
    if(s->desc_open&&n->view==NAV_GAME&&b->view==NAV_GAME&&n->exit_choice!=1){
        if(b->exit_choice==1)s->desc_moves+=n->exit_choice==2?APP_DESC_STEP:-APP_DESC_STEP;
        nav_focus(n,1);}
    if(n->view!=NAV_GAME&&s->desc_open){s->desc_open=0;nav_focus_view(n,NAV_GAME,s->desc_menu_focus);}
    if(b->view==NAV_REPORT&&n->view!=NAV_REPORT){s->report_mode=ISSUE_REPORT_NONE;s->report_include_name=s->report_name_available=0;}
    if(b->view==NAV_TEXT&&n->view!=NAV_TEXT){memset(&s->text,0,sizeof(s->text));s->text_field=0;}
    if(b->view==NAV_CLOUD&&n->view!=NAV_CLOUD&&!left_dialog&&m->cloud.state==UI_CLOUD_DECISION)
        add_intent(a,UI_INTENT_CLOUD_DISMISS,m->cloud.appid,0);     /* circle: "Nie synchronizuj teraz" */
    if(b->view==NAV_LAUNCH&&n->view!=NAV_LAUNCH&&n->view!=NAV_CLOUD&&!left_dialog){
        int st=m->launch.state;
        if(st==UI_LAUNCH_PREFLIGHT||st==UI_LAUNCH_CLOUD)add_intent(a,UI_INTENT_LAUNCH_CANCEL,m->launch.appid,0);
        else if(st==UI_LAUNCH_FAILED||st==UI_LAUNCH_RESULT)add_intent(a,UI_INTENT_LAUNCH_CLOSE,m->launch.appid,0);
    }
    /* ---- screens that open by themselves (once per launch / decision) ---- */
    /* A failure is shown once too, also when the player left the screen while
     * the game was starting (the reason and "Spróbuj ponownie" are only there). */
    int unseen_failure=m->launch.state==UI_LAUNCH_FAILED&&m->launch.session&&m->launch.session!=s->launch_fail_seen;
    if(m->launch.state!=UI_LAUNCH_IDLE&&m->launch.session&&(m->launch.session!=s->launch_seen||unseen_failure)&&
       (n->view==NAV_LAUNCH||may_interrupt(n->view))){
        /* Back from a game (the app starts fresh): the result screen opens over the game's details, so closing it returns
         * to the game (settings, Play again) and not to the library. */
        if(n->ui2&&m->launch.state==UI_LAUNCH_RESULT&&m->launch.appid&&n->view!=NAV_LAUNCH&&!(n->view==NAV_GAME&&s->game_appid==m->launch.appid))
            open_game(s,n,m->launch.appid);
        if(n->view!=NAV_LAUNCH)nav_open(n,NAV_LAUNCH);
        if(n->view==NAV_LAUNCH){s->launch_seen=m->launch.session;if(m->launch.state==UI_LAUNCH_FAILED)s->launch_fail_seen=m->launch.session;}
    }
    if(m->cloud.state==UI_CLOUD_DECISION&&m->cloud.revision!=s->cloud_seen&&signed_in&&
       (n->view==NAV_LAUNCH||may_interrupt(n->view))){
        nav_open(n,NAV_CLOUD);
        if(n->view==NAV_CLOUD)s->cloud_seen=m->cloud.revision;     /* shown: once per decision */
    }
    runtime_auto(s,n,m,a);
    /* 2026-12-13: a new reason to restart (runtime installed, app installed / rolled back, a failed resume at start) opens the
     * restart question by itself once (also over the system menus); an install refused because the update offered changed asks
     * again with the new one. */
    const UiSysUpdate *y=&m->system;int system_menu=n->view==NAV_CONTEXT&&APP_MENU_IS_SYSTEM(s->menu_kind);
    if(y->restart_pending&&y->restart_seq!=s->update_seen&&!y->restart_requested&&(may_interrupt(n->view)||system_menu)){
        nav_open(n,NAV_CONFIRM);
        if(n->view==NAV_CONFIRM){s->confirm_kind=APP_CONFIRM_UPDATE_RESTART;s->confirm_appid=0;s->update_seen=y->restart_seq;}
    }
    if(n->view==NAV_CONFIRM&&s->confirm_kind==APP_CONFIRM_VALVE_WORK&&y->job!=UI_SYS_CMD_VALVE_INSTALL){
        nav_back(n);s->confirm_kind=APP_CONFIRM_NONE;
    }
    if(s->valve_work&&y->job==UI_SYS_CMD_VALVE_INSTALL&&may_interrupt(n->view)){
        nav_open(n,NAV_CONFIRM);s->confirm_kind=APP_CONFIRM_VALVE_WORK;s->confirm_appid=0;s->valve_work=0;
    }else if(!a->intent_count&&y->job!=UI_SYS_CMD_VALVE_INSTALL)s->valve_work=0;
    if(y->valve.available&&y->valve.seq!=s->valve_seen&&!y->busy&&!y->restart_pending&&!m->steam_panel.busy&&
       (m->launch.state==UI_LAUNCH_IDLE||m->launch.state>=UI_LAUNCH_FAILED)&&may_interrupt(n->view)&&!a->intent_count){
        nav_open(n,NAV_CONFIRM);
        if(n->view==NAV_CONFIRM){
            s->confirm_kind=y->valve.fallback||y->valve.repair?APP_CONFIRM_VALVE_FALLBACK:APP_CONFIRM_VALVE;
            s->confirm_appid=0;s->valve_seen=y->valve.seq;
        }
    }
    if(m->system_stale!=s->stale_seen){
        s->stale_seen=m->system_stale;
        if(y->up_state==UI_UPD_AVAILABLE&&y->up_sha256[0]&&(may_interrupt(n->view)||system_menu)){
            install_question(s,n,y);
        }
    }
    /* The Start screen shows the library too: Steam's part is loaded once per Steam sign-in when neither the disk nor this
     * session has it (another provider's games may already be shown: item 15). */
    int steam_part=net->catalog&&net->licenses_state==2&&net->steam_catalog;
    if(steam_part)s->catalog_requested=1;
    else if(!s->catalog_requested&&s->startup_checked&&net->auth_state==3&&!net->busy&&(net->licenses_state==0||net->licenses_state==2)&&
            net->logout_state==LOGOUT_NONE&&net->refresh_state!=REFRESH_LOADING&&!net->licenses_retry_seconds&&a->network_mode<0&&!a->logout){
        a->network_mode=14;a->initial_catalog=1;
    }
    /* A library restored from the disk stays until the player syncs it ("Odśwież bibliotekę"): no automatic sync at
     * start (the player's decision 2026-10-26: 500+ games took minutes and blocked offline play). Launches accept the
     * saved licence list (game_launch: licence_cached). Item 7: the setting "Synchronizuj biblioteki przy starcie"
     * (default off) syncs each signed-in provider once per start - Steam once its session is up (3, never offline 7),
     * Epic once signed in; the setting is read when the preferences load (a change applies at the next start). */
    if(s->start_sync<0&&m->prefs.state!=UI_PREFS_LOADING)s->start_sync=m->prefs.state==UI_PREFS_LOADED||m->prefs.state==UI_PREFS_READONLY?m->prefs.sync_start!=0:0;
    if(s->start_sync==1){
        if(!s->start_sync_steam&&steam_part&&net->auth_state==3&&!net->busy&&net->logout_state==LOGOUT_NONE&&net->licenses_state==2&&
           net->refresh_state!=REFRESH_LOADING&&!net->licenses_retry_seconds&&a->network_mode<0&&!a->logout){s->start_sync_steam=1;a->network_mode=14;}
        const UiEpic *e=&m->epic;
        if(!s->start_sync_epic&&e->feature==UI_FEATURE_READY&&e->state==UI_EPIC_SIGNED_IN&&e->phase==UI_EPIC_PHASE_IDLE){
            s->start_sync_epic=1;if(e->sync==UI_EPIC_SYNC_NONE)add_intent(a,UI_INTENT_EPIC,0,UI_EPIC_CMD_SYNC);   /* READY: synced at sign-in */
        }
        const UiGog *g=&m->gog;
        if(!s->start_sync_gog&&g->feature==UI_FEATURE_READY&&g->state==UI_EPIC_SIGNED_IN&&g->phase==UI_GOG_PHASE_IDLE){
            s->start_sync_gog=1;if(g->sync==UI_GOG_SYNC_NONE)add_intent(a,UI_INTENT_GOG,0,UI_GOG_CMD_SYNC);
        }
    }
    (void)signed_in;
    build_items(s,n,m);
    if(s->restore_frames)--s->restore_frames;
}

/* ====================== shared + legacy controller ====================== */
void app_shell_network_result(AppShell *s,const AppActions *a,int result)
{
    if(a->initial_catalog&&!result){s->catalog_requested=1;s->start_sync_steam=1;}
}
AppActions app_shell_update_ui(AppShell *s,Navigation *n,const Navigation *before,const NetworkStatus *net,const UiModel *model)
{
    AppActions a={.network_mode=-1};
    int ui2=n->ui2&&model,desc_before=s->desc_open;
    n->network_native=net->native_backend;
    if(ui2)s->library_selected=0;
    else if(!session_known(net)||net->licenses_state!=2)s->library_selected=0;
    else if(net->licenses_count){
        /* Capture the row before moving to a control; never confuse row index with identity. */
        unsigned focus=before->view==NAV_LICENSES?before->exit_choice:12;
        if(n->view==NAV_LICENSES&&n->exit_choice>=4&&n->exit_choice<12)focus=n->exit_choice;
        if(focus>=4&&focus<4+net->licenses_count&&focus<12)s->library_selected=net->catalog_apps[focus-4].appid;
        int present=0;for(unsigned i=0;i<net->licenses_count;++i)present|=net->catalog_apps[i].appid==s->library_selected;
        if(!present)s->library_selected=net->catalog_apps[0].appid;
    }else s->library_selected=0;
    int accepted=n->accepts!=before->accepts,starting_qr=0;
    int ready=net->catalog&&net->licenses_state==2;
    const UiModel *m=ui2?model:NULL;
    if(n->view==NAV_SEARCH&&(!library_known(net,m)||!ready)){nav_back(n);memset(&s->search,0,sizeof(s->search));s->search_active=0;}
    if(accepted&&before->view==NAV_SEARCH&&n->view==NAV_SEARCH&&s->search_active){
        unsigned key=before->exit_choice;
        if(key==SEARCH_APPLY)search_apply(s,n,&a,ui2);
        else if(key==SEARCH_CANCEL)nav_back(n);
        else (void)search_editor_key(&s->search,key);
    }
    if(s->key_count)typed_keys(s,n,net,m,&a,ui2,ready);
    if(before->view==NAV_SEARCH&&n->view!=NAV_SEARCH){memset(&s->search,0,sizeof(s->search));s->search_active=0;}
    if(s->detail_valid && (!session_known(net)||!ready||strcmp(s->detail.owner,net->auth_steam_id))){
        memset(&s->detail,0,sizeof(s->detail));s->detail_valid=0;
        if(n->view==NAV_GAME&&!ui2){nav_back(n);n->exit_choice=0;}
    }
    if(n->view==NAV_LICENSES&&!library_known(net,m)){
        s->fetch_pending=s->focus_after_load=0;
        /* A Steam logout in progress stays on Konto Steam (its retry lives there); otherwise the sign-in choice. */
        int logout=net->logout_state==LOGOUT_PENDING||net->logout_state==LOGOUT_ERROR;
        nav_replace(n,logout&&net->pairing!=PAIR_DENIED?NAV_LOGIN:account_view(n,net));
        if(logout)n->exit_choice=3;
    }
    /* Entering the library (not returning from its details/overlays). */
    if(n->view==NAV_LICENSES&&before->view!=NAV_LICENSES&&before->view!=NAV_GAME&&!(ui2&&nav_view_is_overlay(before->view))){
        if((net->logout_state==LOGOUT_PENDING||net->logout_state==LOGOUT_ERROR)&&!library_known(net,m)){nav_replace(n,NAV_LOGIN);n->exit_choice=3;}
        else if(net->pairing==PAIR_DENIED)nav_replace(n,NAV_CONNECTION);
        else if(!library_known(net,m))nav_replace(n,account_view(n,net));
        else if(!ready)expect_catalog(s,n,net);
    }
    if(n->view==NAV_LOGIN&&before->view!=NAV_LOGIN&&before->view!=NAV_LOGOUT&&!(n->visited&(1ull<<NAV_LOGIN))){
        s->focus_account_after_check=1;s->account_moves=n->moves;s->account_accepts=n->accepts;
    }
    if(n->view==NAV_LOGIN&&s->focus_account_after_check&&net->auth_state==3){
        if(n->moves==s->account_moves&&n->accepts==s->account_accepts)n->exit_choice=2;
        s->focus_account_after_check=0;
    }
    if(n->view!=NAV_LOGIN)s->focus_account_after_check=0;
    if(n->view==NAV_LOGIN&&before->view!=NAV_LOGIN&&before->view!=NAV_LOGOUT&&!net->busy&&net->auth_state!=1&&net->auth_state!=2&&net->auth_state!=7)
        a.network_mode=11;
    if(accepted&&before->view==NAV_LOGIN&&n->view==NAV_LOGIN){
        if(before->exit_choice==0){if(net->pairing==PAIR_DENIED||(!net->native_backend&&net->logout_state==LOGOUT_COMPLETE))nav_open(n,NAV_CONNECTION);else {
            a.network_mode=8;starting_qr=1;s->qr_pending=1;
            memcpy(s->qr_previous_attempt,net->auth_attempt,sizeof(s->qr_previous_attempt));
        }}
        else if(before->exit_choice==1)a.network_mode=net->auth_state==9||net->auth_state==5?16:11;
        else if(before->exit_choice==2){
            if(net->auth_state==7){a.network_mode=17;s->qr_pending=0;}
            else if(s->qr_pending){a.hide_login=1;s->qr_pending=0;}
            else if(net->auth_state==3){nav_open(n,NAV_LICENSES);if(!ready)expect_catalog(s,n,net);}
            else a.hide_login=1;
        }
        else if(before->exit_choice==APP_LOGIN_SYNC&&ui2){   /* "Synchronizuj bibliotekę": the status shows on this screen */
            if(app_shell_steam_sync_ready(net))a.network_mode=14;
            else a.notice=net->auth_state==3?UI_NOTICE_BUSY:session_known(net)?UI_NOTICE_OFFLINE:UI_NOTICE_UNAVAILABLE;
        }
    }
    if(accepted&&before->view==NAV_CONNECTION&&before->exit_choice<2){if(net->native_backend){if(before->exit_choice==0)a.network_mode=11;else nav_open(n,NAV_LOGIN);}else a.network_mode=before->exit_choice==0?5:4;}
    if(accepted&&before->view==NAV_NETWORK)a.network_mode=before->exit_choice==3?-1:net->native_backend?(before->exit_choice==0?11:before->exit_choice==1?0:16):before->exit_choice==0?3:(int)before->exit_choice;
    if(accepted&&before->view==NAV_NETWORK&&before->exit_choice==3)a.cancel_network=1;
    if(accepted&&before->view==NAV_LOGOUT&&before->exit_choice==1)a.logout=1;
    if(a.hide_login||a.logout||(n->view!=NAV_LOGIN&&n->view!=NAV_LOGOUT)||
       net->logout_state==LOGOUT_PENDING||net->logout_state==LOGOUT_ERROR)s->qr_pending=0;
    if(s->qr_pending&&!starting_qr&&n->view==NAV_LOGIN){
        /* The network generation rejects stale replies. The attempt check also
         * prevents the previously active session (or a rejected start) from
         * navigating before a new QR attempt has actually authenticated. */
        if(net->auth_state==3&&net->auth_attempt[0]&&strcmp(net->auth_attempt,s->qr_previous_attempt)){
            s->qr_pending=0;nav_open(n,NAV_LICENSES);
            if(!ready)expect_catalog(s,n,net);
        }else if(net->auth_state==3||(net->auth_state>=4&&net->auth_state!=7))s->qr_pending=0;
    }
    if(!s->qr_pending)memset(s->qr_previous_attempt,0,sizeof(s->qr_previous_attempt));
    if(!ui2&&accepted&&before->view==NAV_LICENSES&&n->view==NAV_LICENSES){
        if(before->exit_choice==14){if(ready){a.sort_mode=net->catalog_sort>=SORT_NAME_ASC&&net->catalog_sort<SORT_TIME_DESC?net->catalog_sort+1:SORT_NAME_ASC;a.sort_appid=s->library_selected;}}
        else if(before->exit_choice==12){if(ready){search_editor_begin(&s->search,net->catalog_query);s->search_active=1;nav_open(n,NAV_SEARCH);n->exit_choice=0;}}
        else if(before->exit_choice==13){if(ready&&net->catalog_query[0])a.query_set=1;}
        else if(before->exit_choice>=4&&before->exit_choice<12){
            unsigned row=before->exit_choice-4;
            if(session_known(net)&&ready&&row<net->licenses_count&&row<8){
                memset(&s->detail,0,sizeof(s->detail));s->detail.app=net->catalog_apps[row];
                memcpy(s->detail.owner,net->auth_steam_id,sizeof(s->detail.owner));
                s->detail.synchronized_at=net->metadata_updated_at?net->metadata_updated_at:net->licenses_sync;s->detail.has_sync=1;
                s->detail.source=net->metadata_from_disk?DETAIL_SOURCE_CACHED_PACKAGES:DETAIL_SOURCE_OWN_PACKAGES;
                s->detail_valid=1;nav_open(n,NAV_GAME);
            }
        }else if(before->exit_choice==0){
            if(!net->busy&&net->licenses_state!=1&&net->refresh_state!=REFRESH_LOADING&&!net->licenses_retry_seconds){a.network_mode=14;s->focus_after_load=1;s->load_moves=n->moves;s->load_accepts=n->accepts;}
        }else if(before->exit_choice==1){if(ready&&net->licenses_page+1<net->licenses_pages)a.page_delta=1;}
        else if(before->exit_choice==2){if(ready&&net->licenses_page)a.page_delta=-1;}
        else if(ready)a.filter=1;
    }
    if(before->view==NAV_LOGIN&&n->view!=NAV_LOGIN&&n->view!=NAV_LOGOUT)a.hide_login=1;
    /* Legacy: leaving the library cancels its refresh. UI 2.0: Start shows the library too. */
    if(!ui2&&before->view==NAV_LICENSES&&n->view!=NAV_LICENSES&&n->view!=NAV_GAME&&n->view!=NAV_SEARCH){a.hide_library=1;s->fetch_pending=s->focus_after_load=0;}
    if(before->view==NAV_NETWORK&&n->view!=NAV_NETWORK&&net->mode<8)a.cancel_network=1;
    if(n->view==NAV_LICENSES&&s->fetch_pending&&!net->busy){
        s->fetch_pending=0;if(net->auth_state==3&&!ready&&net->licenses_state!=1&&a.network_mode<0)a.network_mode=14;
    }
    if(n->view==NAV_LICENSES&&s->focus_after_load&&ready&&net->refresh_state!=REFRESH_LOADING&&a.network_mode!=14){
        if(!ui2&&net->licenses_count&&n->moves==s->load_moves&&n->accepts==s->load_accepts)n->exit_choice=4;
        s->focus_after_load=0;
    }
    if(!ui2&&before->view==NAV_GAME&&n->view!=NAV_GAME){memset(&s->detail,0,sizeof(s->detail));s->detail_valid=0;}
    if(!s->startup_checked && !net->busy && a.network_mode<0 && !a.logout){
        s->startup_checked=1;
        if(net->logout_state!=LOGOUT_PENDING&&net->logout_state!=LOGOUT_ERROR)a.network_mode=11;
    }
    if(ui2)ui2_update(s,n,before,net,model,&a);
    if((net->logout_state==LOGOUT_PENDING||net->logout_state==LOGOUT_ERROR)&&a.network_mode>=4&&a.network_mode!=7)a.network_mode=-1;
    /* Interface sound (docs/UI_SOUNDS.md): nav_update counts a move only when the focus really changed (not at an edge). */
    int tab=(ui2&&before->view==NAV_GAME&&n->view==NAV_GAME&&s->desc_open!=desc_before)||a.sound==APP_SOUND_TAB;   /* + Pomoc's topic step */
    for(unsigned i=0;i<a.intent_count;++i)tab|=a.intents[i].kind==UI_INTENT_TAB;
    a.sound=tab?APP_SOUND_TAB:n->moves!=before->moves?APP_SOUND_MOVE:APP_SOUND_NONE;
    return a;
}
AppActions app_shell_update(AppShell *s,Navigation *n,const Navigation *before,const NetworkStatus *net)
{
    return app_shell_update_ui(s,n,before,net,NULL);
}

uint32_t app_shell_cover_appid(const AppShell *s,const Navigation *n,const NetworkStatus *net)
{
    if(!s||!n||!net||!session_known(net)||!net->catalog||net->licenses_state!=2)return 0;
    if(n->view==NAV_GAME)return s->detail_valid&&!strcmp(s->detail.owner,net->auth_steam_id)?s->detail.app.appid:0;
    if(n->view!=NAV_LICENSES||!net->licenses_count||net->licenses_count>8)return 0;
    if(n->exit_choice>=4&&n->exit_choice<4+net->licenses_count)return net->catalog_apps[n->exit_choice-4].appid;
    for(unsigned i=0;i<net->licenses_count;++i)if(net->catalog_apps[i].appid==s->library_selected)return s->library_selected;
    return net->catalog_apps[0].appid;
}
