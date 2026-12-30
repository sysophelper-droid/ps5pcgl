/* SPDX-License-Identifier: GPL-3.0-or-later
 * Stack test "tylko Epic" (tests/test_epic_only_stack.py, item 15: nothing depends on one provider). The REAL layers of
 * the interactive app linked together and driven like the player does in video_ps5.c's frame loop:
 *   navigation.c + app_shell.c (UI 2.0 controller) + ui_bridge.c + ui_bridge_net.c (console glue)
 *   + network_client.c (native backend: provider_steam.c over tests/native_adapter_fake.c - no saved Steam session)
 *   + epic_account.c/provider_epic.c/epic_auth.c/epic_library.c/epic_games.c against the local fake TLS Epic of
 *     tests/test_epic_account.py (connections redirected to 127.0.0.1, names/verification kept)
 *   + game_launch.c (real prepare: runtime_prospero, install_store, pe_image, game_profile, epic_store, epic_launch)
 *     over a fake runtime folder written by the test (homebrew/PPSA99995 + prefix template).
 * Stand-ins: the download manager (an Epic game installed on the internal drive, empty queue, Cloud idle), the view layer
 * (ui_screens.c: the whole library window is requested; covers of the window rows), the console launch backend (the host
 * build of runtime_launch.c has none: the start step fails "unavailable" after a complete preparation).
 *   epic_only_stack_harness <work> <op> [args]...    one JSON line per op on stdout; diagnostics {"diag":...} on stderr.
 *   connect <port> | second <ms> | seed <code>      (seed: a separate Epic sign-in with the authorization code, no UI)
 *   epicrecord <appid> <files...>                    install record + stored manifest + epic-game.bin of the game folder
 *   boot | run <ms> | until <library|epic|launch|steam|covers> <ms> | press <button> | home | tile <n> | item <id> | find <appid>
 *   steamlogin (Steam QR confirmed on the phone: network_start 8, the fake confirms) | covers <ms> | state | end */
#include "app_paths.h"
#include "app_shell.h"
#include "cover_image.h"
#include "diagnostics.h"
#include "download_manager.h"
#include "epic_account.h"
#include "epic_auth.h"
#include "epic_games.h"
#include "epic_install.h"
#include "game_id.h"
#include "install_store.h"
#include "runtime_launch.h"
#include "memory_budget.h"
#include "navigation.h"
#include "net_platform.h"
#include "network_client.h"
#include "steam_cloud.h"
#include "steam_transport.h"
#include "ui_bridge.h"
#include "ui_screens.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t out_lock=PTHREAD_MUTEX_INITIALIZER;
void diag_emit(diag_event event,int result,int error){pthread_mutex_lock(&out_lock);fprintf(stderr,"{\"diag\":%d,\"result\":%d,\"error\":%d}\n",(int)event,result,error);pthread_mutex_unlock(&out_lock);}
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void jstr(const char *k,const char *v){printf(",\"%s\":\"",k);for(const unsigned char *p=(const unsigned char *)v;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<32)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}

/* ---------- download manager stand-in: one Epic game installed on the internal drive, nothing queued ---------- */
struct DownloadManager{int dummy;};
static struct DownloadManager dm_object;
static char games_root[1024];
static uint32_t installed_appid;
static unsigned dm_calls;
static int installed(uint32_t appid){return installed_appid&&appid==installed_appid;}
int download_online_reserve(DownloadManager *d,int acquire){(void)d;(void)acquire;return 0;}
void download_status(DownloadManager *d,DownloadStatus *out){(void)d;memset(out,0,sizeof(*out));out->active=-1;out->ready=1;out->account_ready=0;}
int download_app_state(DownloadManager *d,uint32_t appid,DownloadAppState *out){(void)d;memset(out,0,sizeof(*out));out->appid=appid;out->queued=-1;
    if(installed(appid)){out->install_state=INSTALL_INSTALLED;out->target_id=STORAGE_ID_INTERNAL;out->size_on_disk=4096;out->update=DL_UPDATE_NONE;}return 0;}
void download_storage_targets(DownloadManager *d,StorageTargetList *out){
    (void)d;memset(out,0,sizeof(*out));out->count=1;out->ready=1;StorageTarget *t=&out->targets[0];
    t->id=STORAGE_ID_INTERNAL;t->kind=STORAGE_KIND_INTERNAL;t->status=STORAGE_STATUS_READY;t->free_bytes=1ull<<40;t->total_bytes=1ull<<41;
    snprintf(t->mount,sizeof(t->mount),"/data");snprintf(t->games,sizeof(t->games),"%s",games_root);snprintf(t->label,sizeof(t->label),"Dysk wewnętrzny");
}
int download_install_table(DownloadManager *d,uint32_t *revision,InstallScanEntry *out,unsigned capacity,unsigned *count){
    (void)d;*count=0;if(*revision==1)return 2;
    if(installed_appid&&capacity){memset(out,0,sizeof(*out));out->appid=installed_appid;out->target_id=STORAGE_ID_INTERNAL;out->state=INSTALL_INSTALLED;out->size_on_disk=4096;*count=1;}
    *revision=1;return 0;
}
unsigned download_installed(DownloadManager *d,uint32_t *appids,unsigned capacity){(void)d;if(!installed_appid||!capacity)return 0;appids[0]=installed_appid;return 1;}
static int dm_refuse(void){++dm_calls;errno=ENOSYS;return -1;}
#include "download_updates_stub.h"
int download_enqueue_install(DownloadManager *d,uint32_t appid,uint32_t target,const char *name){(void)d;(void)appid;(void)target;(void)name;return dm_refuse();}
int download_enqueue_update(DownloadManager *d,uint32_t appid){(void)d;(void)appid;return dm_refuse();}
int download_enqueue_verify(DownloadManager *d,uint32_t appid){(void)d;(void)appid;return dm_refuse();}
int download_enqueue_uninstall(DownloadManager *d,uint32_t appid){(void)d;(void)appid;return dm_refuse();}
int download_enqueue_move(DownloadManager *d,uint32_t appid,uint32_t target){(void)d;(void)appid;(void)target;return dm_refuse();}
int download_enqueue_named(DownloadManager *d,uint32_t appid,int op,uint32_t dest,unsigned flags,const char *name){(void)d;(void)appid;(void)op;(void)dest;(void)flags;(void)name;return dm_refuse();}
int download_offline_refresh(DownloadManager *d){(void)d;return -1;}
unsigned download_offline_rows(DownloadManager *d,OfflineRow *rows,unsigned cap,int *scanning){
 (void)d;(void)rows;(void)cap;if(scanning)*scanning=0;return 0;
}
int download_enqueue_offline(DownloadManager *d,uint32_t source,uint32_t target){(void)d;(void)source;(void)target;return -1;}
int download_enqueue_local(DownloadManager *d,uint32_t appid,int op,uint32_t target,const char *name){(void)d;(void)appid;(void)op;(void)target;(void)name;return dm_refuse();}
int download_enqueue_local_ex(DownloadManager *d,uint32_t appid,int op,uint32_t target,const char *name,unsigned flags){(void)flags;return download_enqueue_local(d,appid,op,target,name);}
int download_enqueue_uninstall_ex(DownloadManager *d,uint32_t appid,unsigned flags){(void)flags;return download_enqueue_uninstall(d,appid);}   /* docs/GAME_DATA_CLEANUP.md */
int download_pause(DownloadManager *d,uint32_t appid){(void)d;(void)appid;return dm_refuse();}
int download_resume(DownloadManager *d,uint32_t appid){(void)d;(void)appid;return dm_refuse();}
int download_cancel(DownloadManager *d,uint32_t appid){(void)d;(void)appid;return dm_refuse();}
/* 2026-10-28 UI glue ("Język gry"): the game's appinfo languages (none here: Epic games have no list) and a saved change. */
int download_app_languages(DownloadManager *d,uint32_t appid,uint32_t *mask,atomic_int *cancel){(void)d;(void)appid;(void)cancel;if(mask)*mask=0;errno=ENOTSUP;return -1;}
int download_game_language_changed(DownloadManager *d,uint32_t appid){(void)d;(void)appid;return 0;}
void download_storage_refresh(DownloadManager *d){(void)d;}
int download_query_size(DownloadManager *d,uint32_t appid){(void)d;(void)appid;return 0;}
/* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): DLC list / choices and "Ścieżka Steam" (not used by this stack). */
int download_query_dlc(DownloadManager *d,uint32_t appid){(void)d;(void)appid;errno=ENOTSUP;return -1;}
void download_dlc_status(DownloadManager *d,DownloadDlcStatus *out){(void)d;memset(out,0,sizeof(*out));}
int download_set_dlc(DownloadManager *d,uint32_t appid,uint32_t dlc,int enabled){(void)d;(void)appid;(void)dlc;(void)enabled;errno=ENOTSUP;return -1;}
int download_set_steam_path(DownloadManager *d,uint32_t appid,int on){(void)d;(void)appid;(void)on;errno=ENOTSUP;return -1;}
int steam_cloud_prepare_folders(const SteamCloudLocation *l,const SteamAppInstallInfo *i,unsigned *c){(void)l;(void)i;if(c)*c=0;return 0;}   /* L2: no Cloud module in this stack */
int download_steam_access(DownloadManager *dm,uint32_t appid,uint64_t player,uint32_t *owner,int *family,atomic_int *cancel){
 (void)dm;(void)appid;(void)player;(void)cancel;*owner=0;*family=0;return 0;
}
int download_app_info(DownloadManager *d,uint32_t appid,SteamAppInstallInfo *info,uint8_t owned[STEAM_APPINFO_DEPOTS],atomic_int *cancel){
    (void)d;(void)appid;(void)info;(void)owned;(void)cancel;++dm_calls;errno=ENOTCONN;return -1;}   /* a Steam appinfo query: never for Epic */
int download_set_language(DownloadManager *d,const char *language){(void)d;(void)language;return 0;}
int download_app_dlc(DownloadManager *d,uint32_t appid,uint32_t *dlc,unsigned capacity,unsigned *count,atomic_int *cancel){(void)d;(void)appid;(void)dlc;(void)capacity;(void)cancel;*count=0;return 0;}
const char *download_state_text(int s){(void)s;return "";}
const char *download_phase_text(int p){(void)p;return "";}
const char *download_op_text(int op){(void)op;return "";}
const char *download_error_text(int e){(void)e;return "";}
const char *download_hint_text(int h){(void)h;return "";}
const char *download_error_text_for(int e,uint32_t appid){(void)e;(void)appid;return "";}
const char *download_hint_text_for(int h,uint32_t appid){(void)h;(void)appid;return "";}
const char *download_cloud_message(const DownloadCloudStatus *c){(void)c;return "";}
unsigned download_cloud_message_key(const DownloadCloudStatus *c){(void)c;return I18N_KEY_COUNT;}
static unsigned cloud_syncs;static uint32_t cloud_appid;static int cloud_phase;
int download_cloud_sync(DownloadManager *d,uint32_t appid,int phase){(void)d;++cloud_syncs;cloud_appid=appid;cloud_phase=phase;return 0;}
int download_provider_ready(DownloadManager *d,uint32_t appid){(void)d;return appid!=0;}
int download_cloud_resolve(DownloadManager *d,int resolution,int confirm){(void)d;(void)resolution;(void)confirm;return 0;}
void download_cloud_dismiss(DownloadManager *d){(void)d;}
/* Epic Cloud of the game finished at once with nothing to do (the saves are covered by tests/test_epic_cloud.py). */
void download_cloud_status(DownloadManager *d,DownloadCloudStatus *out){(void)d;memset(out,0,sizeof(*out));
    if(cloud_syncs){out->state=DL_CLOUD_DONE;out->appid=cloud_appid;out->phase=cloud_phase;out->summary.status=STEAM_CLOUD_UP_TO_DATE;}}
unsigned download_cloud_pending(DownloadManager *d,uint32_t *out,unsigned capacity){(void)d;(void)out;(void)capacity;return 0;}
int download_cloud_pending_add(DownloadManager *d,uint32_t appid,const char *steam_id){(void)d;(void)appid;(void)steam_id;return 0;}
const char *steam_cloud_failure_message(int failure){(void)failure;return "";}
const char *steam_cloud_status_message(int status){(void)status;return "";}
/* Console launch backend (runtime_launch.c's own is renamed away on the host build): LncUtil accepts, argv kept. */
static unsigned launches;static char launch_argv[2048];
static uint32_t b_init(void *c){(void)c;return 0;}
static uint32_t b_lnc(void *c,const char *t,const char **argv,RuntimeLaunchParameters *p){(void)c;(void)t;(void)p;++launches;launch_argv[0]=0;
    for(int i=0;argv[i];++i){size_t n=strlen(launch_argv);snprintf(launch_argv+n,sizeof(launch_argv)-n,"%s%s",i?" ":"",argv[i]);}return 0;}
static uint32_t b_system(void *c,const char *t,const char **argv,RuntimeLaunchParameters *p){(void)c;(void)t;(void)argv;(void)p;return 0x80020003u;}
static uint32_t b_user(void *c,int32_t *u){(void)c;*u=1;return 0;}
static uint64_t b_now(void *c){(void)c;return (uint64_t)time(NULL);}
static int b_random(void *c,unsigned char *d,size_t n){(void)c;for(size_t i=0;i<n;++i)d[i]=(unsigned char)(i*29+3);return 0;}
static const RuntimeLaunchBackend fake_backend={NULL,b_init,b_lnc,b_system,b_user,NULL,b_now,b_random,NULL};
const RuntimeLaunchBackend *runtime_launch_native_backend(void){return &fake_backend;}
/* EOS overlay download: not part of this test (the launch never fails on it, docs/EPIC_LAUNCH.md). */
int epic_overlay_ensure(const char *dir,const char *token,atomic_int *cancel){(void)dir;(void)token;(void)cancel;return -1;}
int epic_install_deployment_id(const char *t,const char *ns,const char *c,const char *a,atomic_int *cancel,char out[EPIC_DEPLOYMENT_MAX+1]){(void)t;(void)ns;(void)c;(void)a;(void)cancel;if(out)out[0]=0;return 1;}   /* R2: no Epic install module in this stack: the answer names no deployment id */

/* ---------- Epic install files of a game folder (as tests/game_launch_harness.c epicrecord) ---------- */
static int epic_record(const char *game,uint32_t appid,int count,char **names){
    EpicManifest m;memset(&m,0,sizeof(m));m.version=18;m.feature_level=18;m.format=1;m.file_count=(uint32_t)count;m.body_sha[0]=0x42;
    size_t strings=64;for(int i=0;i<count;++i)strings+=strlen(names[i])+1;
    m.files=memory_calloc(count?(size_t)count:1u,sizeof(*m.files));m.strings=memory_calloc(1,strings);m.strings_size=strings;
    if(!m.files||!m.strings){epic_stored_free(&m);return -1;}
    size_t at=1;m.app_name=m.build_version=m.launch_exe=m.launch_command=m.strings;
    for(int i=0;i<count;++i){char path[2048];struct stat st;snprintf(path,sizeof(path),"%s/%s",game,names[i]);
        memcpy(m.strings+at,names[i],strlen(names[i])+1);m.files[i].name=m.strings+at;at+=strlen(names[i])+1;m.files[i].install_tags=m.strings;
        m.files[i].size=!stat(path,&st)?(uint64_t)st.st_size:0;}
    char meta[2048];snprintf(meta,sizeof(meta),"%s/" INSTALL_META,game);(void)mkdir(meta,0700);
    int rc=epic_install_manifest_save(game,appid,&m);epic_stored_free(&m);if(rc)return -1;
    EpicInstallInfo *info=memory_calloc(1,sizeof(*info));if(!info)return -1;
    info->id=appid;info->flags=64;snprintf(info->app_name,sizeof(info->app_name),"Sugar");
    memset(info->namespace_id,'a',32);memset(info->catalog_item_id,'1',32);snprintf(info->build_version,sizeof(info->build_version),"1.0.Sugar");
    snprintf(info->launch_exe,sizeof(info->launch_exe),"Bin/Game.exe");snprintf(info->launch_command,sizeof(info->launch_command),"-nosplash");
    rc=epic_install_info_save(game,info);memory_free(info);if(rc)return -1;
    InstallRecord r;memset(&r,0,sizeof(r));r.appid=appid;r.state=INSTALL_INSTALLED;r.target_id=STORAGE_ID_INTERNAL;r.depot_count=1;r.build_id=7;
    r.depots[0].depot_id=appid;r.depots[0].manifest_gid=r.depots[0].target_gid=0x4242;
    return install_record_save(game,&r);
}

/* ---------- the app: the frame loop of video_ps5.c (UI 2.0) ---------- */
static NetworkClient *network,*images;
static EpicAccount *epic;
static UiBridge *bridge;
static Navigation nav;
static AppShell shell;
static unsigned modes[32],mode_count,steam_qr,steam_catalog_requests,epic_syncs,play_intents;
static uint64_t now_ms(void){return np_milliseconds();}
static const UiModel *model(void){return ui_bridge_model(bridge);}
static void frame(unsigned buttons){
    uint64_t now=now_ms();NetworkStatus fn;network_status(network,&fn);
    UiViewRequest req;memset(&req,0,sizeof(req));req.window_first=0;req.window_count=UI_WINDOW_MAX;req.detail_appid=app_shell_game(&shell,&nav);
    req.storage_wanted=nav.view==NAV_INSTALL;
    ui_bridge_sync(bridge,&fn,&req,now);const UiModel *m=model();
    nav_grid(&nav,m->total,UI_GRID_COLUMNS);nav_carousel(&nav,m->carousel_count);nav_list(&nav,app_shell_list_count(&shell,&nav,m));
    Navigation before=nav;InputSample in={buttons,128,128,1};nav_update(&nav,&in,now);
    AppActions a=app_shell_update_ui(&shell,&nav,&before,&fn,m);
    if(a.hide_login)network_login_hide(network);
    if(a.hide_library)network_licenses_hide(network);
    if(a.cancel_network)network_cancel(network);
    if(a.page_delta)network_licenses_page(network,a.page_delta);
    if(a.filter)network_catalog_filter(network);
    if(a.query_set&&network_catalog_query(network,a.query)==0)nav_focus_view(&nav,NAV_LICENSES,0);
    if(a.sort_mode){(void)network_catalog_sort(network,a.sort_mode,a.sort_appid);ui_bridge_view_changed(bridge);}
    if(a.logout)(void)network_logout(network);
    if(a.network_mode>=0){if(mode_count<32)modes[mode_count++]=(unsigned)a.network_mode;
        if(a.network_mode==8)++steam_qr;if(a.network_mode==14)++steam_catalog_requests;(void)network_start(network,a.network_mode);}
    for(unsigned i=0;i<a.intent_count&&i<APP_INTENT_MAX;++i){
        if(a.intents[i].kind==UI_INTENT_EPIC&&a.intents[i].value==UI_EPIC_CMD_SYNC)++epic_syncs;
        if(a.intents[i].kind==UI_INTENT_PLAY)++play_intents;
        (void)ui_bridge_intent(bridge,&a.intents[i],now);}
    if(a.notice)ui_bridge_notice(bridge,a.notice,now);
    if(shell.restore_frames&&shell.restore_appid){int at=ui_bridge_find(bridge,shell.restore_appid);if(at>=0){nav_focus_view(&nav,NAV_LICENSES,(unsigned)at);shell.restore_frames=0;}}
    NetworkStatus cur;network_status(network,&cur);network_login_tick(network);
    m=model();uint32_t wanted[UI_WINDOW_MAX];unsigned n=0;
    for(uint32_t i=0;i<m->window_count&&n<UI_WINDOW_MAX;++i)if(m->window[i].appid)wanted[n++]=m->window[i].appid;
    ui_bridge_covers(bridge,&cur,wanted,n,now);
    usleep(4000);
}
static void press(unsigned b){frame(0);frame(b);frame(0);}
static unsigned button(const char *s){
    static const struct{const char *n;unsigned b;}t[]={{"up",NAV_UP},{"down",NAV_DOWN},{"left",NAV_LEFT},{"right",NAV_RIGHT},{"accept",NAV_ACCEPT},
        {"back",NAV_BACK},{"triangle",NAV_TRIANGLE},{"square",NAV_SQUARE},{"l1",NAV_L1},{"r1",NAV_R1},{"options",NAV_OPTIONS}};
    for(unsigned i=0;i<sizeof(t)/sizeof(t[0]);++i)if(!strcmp(s,t[i].n))return t[i].b;return 0;
}
static int ready(const char *what){
    const UiModel *m=model();NetworkStatus s;network_status(network,&s);
    if(!strcmp(what,"library"))return m->library==UI_LIBRARY_READY&&m->total>0&&m->window_count>0;
    if(!strcmp(what,"epic"))return m->epic.phase==UI_EPIC_PHASE_IDLE&&m->epic.sync!=UI_EPIC_SYNC_LOADING&&
                                   (m->epic.state==UI_EPIC_SIGNED_IN||m->epic.state==UI_EPIC_RECONNECTING||m->epic.state==UI_EPIC_SIGNED_OUT)&&m->epic.attached>0;
    if(!strcmp(what,"launch"))return m->launch.state==UI_LAUNCH_FAILED||m->launch.state==UI_LAUNCH_WAITING||m->launch.state==UI_LAUNCH_RESULT;
    if(!strcmp(what,"steam"))return s.auth_state==3&&s.steam_catalog&&!s.busy;
    if(!strcmp(what,"covers")){unsigned want=0,done=0;for(uint32_t i=0;i<m->window_count;++i){uint32_t t;int st=ui_bridge_cover(bridge,m->window[i].appid,&t);
        if(GAME_ID_PROVIDER(m->window[i].appid)!=PROVIDER_EPIC)continue;++want;done+=st==COVER_READY||st==COVER_UNAVAILABLE;}return want&&done==want;}
    return 0;
}
static void state(const char *op){
    const UiModel *m=model();NetworkStatus *s=calloc(1,sizeof(*s));network_status(network,s);
    printf("{\"op\":\"%s\",\"view\":%d,\"focus\":%u,\"game\":%u,\"account\":%d,\"library\":%d,\"total\":%u,\"tab\":%d,\"providers\":%u",op,nav.view,nav.exit_choice,
           app_shell_game(&shell,&nav),m->account,m->library,m->total,m->tab,m->providers);
    printf(",\"tabs\":{\"all\":%u,\"steam\":%u,\"epic\":%u,\"installed\":%u}",m->tab_counts[UI_TAB_ALL],m->tab_counts[UI_TAB_STEAM],m->tab_counts[UI_TAB_EPIC],m->tab_counts[UI_TAB_INSTALLED]);
    printf(",\"auth\":%d,\"steam_catalog\":%d,\"lib_providers\":%u,\"net_busy\":%d",s->auth_state,s->steam_catalog,s->library_providers,s->busy);
    printf(",\"epic\":{\"feature\":%d,\"state\":%d,\"phase\":%d,\"sync\":%d,\"games\":%u,\"attached\":%u,\"error\":%d}",m->epic.feature,m->epic.state,m->epic.phase,
           m->epic.sync,m->epic.games,m->epic.attached,m->epic.error);
    printf(",\"launch\":{\"state\":%d,\"appid\":%u,\"error\":%d,\"stage\":%d,\"note\":%d,\"steps\":[%d,%d,%d]",m->launch.state,m->launch.appid,m->launch.error,
           m->launch.stage,m->launch.note,m->launch.steps[0],m->launch.steps[1],m->launch.steps[2]);jstr("reason",m->launch.reason);printf("}");
    printf(",\"detail\":{\"appid\":%u,\"install\":%d",m->detail.game.appid,m->detail.game.install);jstr("name",m->detail.game.name);printf("}");
    printf(",\"modes\":[");for(unsigned i=0;i<mode_count;++i)printf("%s%u",i?",":"",modes[i]);
    printf("],\"steam_qr\":%u,\"steam_catalog_requests\":%u,\"epic_syncs\":%u,\"play_intents\":%u,\"dm_calls\":%u,\"notice\":%d",steam_qr,steam_catalog_requests,epic_syncs,play_intents,dm_calls,m->notice);
    printf(",\"launches\":%u,\"cloud_syncs\":%u",launches,cloud_syncs);jstr("argv",launch_argv);
    printf(",\"rows\":[");for(uint32_t i=0;i<m->window_count;++i){uint32_t t;printf("%s{\"id\":%u,\"install\":%d,\"cover\":%d",i?",":"",m->window[i].appid,m->window[i].install,ui_bridge_cover(bridge,m->window[i].appid,&t));jstr("name",m->window[i].name);printf("}");}
    printf("],\"items\":[");char value[160];
    for(unsigned i=0;i<shell.item_count;++i){const char *label=app_shell_item_label(&shell,m,i,value,sizeof(value));printf("%s{\"item\":%d,\"enabled\":%d",i?",":"",shell.items[i].item,shell.items[i].enabled);jstr("label",label);jstr("value",value);printf("}");}
    printf("]}\n");fflush(stdout);free(s);
}
int main(int argc,char **argv){
    if(argc<2)return 2;setvbuf(stdout,NULL,_IOLBF,0);
    char legacy[1024],data[1024],homebrew[1024],prospero[1024],app0[1024];
    snprintf(legacy,sizeof(legacy),"%s/download0/ps5steam",argv[1]);snprintf(data,sizeof(data),"%s/data/ps5steam",argv[1]);
    snprintf(homebrew,sizeof(homebrew),"%s/homebrew",argv[1]);snprintf(prospero,sizeof(prospero),"%s/prospero",argv[1]);snprintf(app0,sizeof(app0),"%s/app0",argv[1]);
    app_paths_set_roots_for_test(legacy,data,homebrew,prospero,app0);
    AppPathsReport paths;if(app_paths_init(1,&paths)<0){fprintf(stderr,"app_paths_init %d\n",errno);return 3;}
    const char *root=app_paths_private_root();snprintf(games_root,sizeof(games_root),"%s/games",root);
    {char p[1100];snprintf(p,sizeof(p),"%s/installed",argv[1]);FILE *f=fopen(p,"r");if(f){unsigned v=0;if(fscanf(f,"%u",&v)==1)installed_appid=v;fclose(f);}}
    for(int i=2;i<argc;++i){const char *op=argv[i];
        if(!strcmp(op,"connect")&&i+1<argc){steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[++i]));printf("{\"op\":\"connect\"}\n");}
        else if(!strcmp(op,"second")&&i+1<argc){epic_test_second_ms=(unsigned)atoi(argv[++i]);printf("{\"op\":\"second\"}\n");}
        else if(!strcmp(op,"seed")&&i+1<argc){
            /* the player signed in to Epic Games earlier (authorization code); this run only leaves the saved session and caches */
            NetworkClient *n=network_create_with_store(root);EpicAccount *a=n?epic_account_create(root,n):NULL;if(!a)return 4;
            int rc=epic_account_command(a,EPIC_CMD_CODE,argv[++i]);EpicAccountStatus st;uint64_t end=now_ms()+20000;usleep(250000);
            for(;;){epic_account_status(a,&st);if(st.state==PROVIDER_AUTH_SIGNED_IN&&st.phase==EPIC_PHASE_IDLE&&st.sync==EPIC_SYNC_READY&&st.attached)break;if(now_ms()>end)break;usleep(20000);}
            printf("{\"op\":\"seed\",\"rc\":%d,\"state\":%d,\"sync\":%d,\"attached\":%u}\n",rc,st.state,st.sync,st.attached);
            memset(&st,0,sizeof(st));epic_account_destroy(a);network_destroy(n);
        }
        else if(!strcmp(op,"epicrecord")&&i+2<argc){
            uint32_t appid=(uint32_t)strtoul(argv[++i],NULL,10);char game[1024];int n=0;char *names[16];
            while(i+1<argc&&n<16&&strchr(argv[i+1],'/'))names[n++]=argv[++i];
            int rc=install_game_dir(games_root,appid,game,sizeof(game))?-1:epic_record(game,appid,n,names);
            printf("{\"op\":\"epicrecord\",\"rc\":%d",rc);jstr("dir",game);printf("}\n");
        }
        else if(!strcmp(op,"boot")){
            /* video_ps5.c: two NetworkClients (account + images), the Epic account joined to the account catalog, the bridge */
            network=network_create();images=network_create();if(!network||!images)return 5;
            network_catalog_default_filter(network,0);network_catalog_default_sort(network,SORT_NAME_ASC);
            epic=epic_account_create(root,network);ui_bridge_net_set_epic(epic);
            bridge=ui_bridge_net_create(network,images,&dm_object);if(!bridge)return 6;
            nav_init(&nav);app_shell_init(&shell);nav_set_ui2(&nav,1);network_catalog_default_filter(network,0);
            printf("{\"op\":\"boot\",\"epic\":%d}\n",epic!=NULL);
        }
        else if(!strcmp(op,"run")&&i+1<argc){uint64_t end=now_ms()+(uint64_t)atoi(argv[++i]);while(now_ms()<end)frame(0);printf("{\"op\":\"run\"}\n");}
        else if(!strcmp(op,"until")&&i+2<argc){const char *what=argv[++i];uint64_t end=now_ms()+(uint64_t)atoi(argv[++i]);int ok=0;
            while(!(ok=ready(what))&&now_ms()<end)frame(0);frame(0);printf("{\"op\":\"until\",\"what\":\"%s\",\"ok\":%d}\n",what,ok);}
        else if(!strcmp(op,"press")&&i+1<argc){const char *b=argv[++i];press(button(b));printf("{\"op\":\"press\",\"button\":\"%s\",\"view\":%d}\n",b,nav.view);}
        else if(!strcmp(op,"home")){for(unsigned k=0;k<8&&nav.view!=NAV_MENU;++k)press(NAV_BACK);printf("{\"op\":\"home\",\"view\":%d}\n",nav.view);}
        else if(!strcmp(op,"tile")&&i+1<argc){nav.selected=(unsigned)atoi(argv[++i]);frame(0);printf("{\"op\":\"tile\",\"selected\":%u}\n",nav.selected);}
        else if(!strcmp(op,"item")&&i+1<argc){int want=atoi(argv[++i]),at=-1;frame(0);for(unsigned k=0;k<shell.item_count;++k)if(shell.items[k].item==want)at=(int)k;
            if(at>=0)nav_focus(&nav,(unsigned)at);frame(0);printf("{\"op\":\"item\",\"item\":%d,\"at\":%d}\n",want,at);}
        else if(!strcmp(op,"find")&&i+1<argc){uint32_t appid=(uint32_t)strtoul(argv[++i],NULL,10);int at=ui_bridge_find(bridge,appid);
            if(at>=0)nav_focus_view(&nav,NAV_LICENSES,(unsigned)at);frame(0);printf("{\"op\":\"find\",\"at\":%d}\n",at);}
        else if(!strcmp(op,"steamlogin")){
            /* Konto Steam -> QR; the phone confirms (native_adapter_fake: the next poll signs in) */
            nav_open(&nav,NAV_LOGIN);frame(0);int rc=network_start(network,8);if(mode_count<32)modes[mode_count++]=8;++steam_qr;
            printf("{\"op\":\"steamlogin\",\"rc\":%d}\n",rc);
        }
        else if(!strcmp(op,"state"))state("state");
        else if(!strcmp(op,"end")){
            ui_bridge_destroy(bridge);bridge=NULL;epic_account_destroy(epic);epic=NULL;network_destroy(images);network_destroy(network);network=images=NULL;
            printf("{\"op\":\"end\"}\n");
        }
        else{fprintf(stderr,"bad op %s\n",op);return 2;}
        fflush(stdout);
    }
    if(bridge){ui_bridge_destroy(bridge);epic_account_destroy(epic);network_destroy(images);network_destroy(network);}
    printf("{\"memory_current\":%llu}\n",mem());return 0;
}
