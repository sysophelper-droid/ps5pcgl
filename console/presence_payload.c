/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(payload): Steam presence payload run while a Steam game plays | Payload obecności Steam działający w czasie gry Steam */
/* Steam presence payload (docs/PLAYTIME.md section 2): sent by the app to elfldr right before a Steam game starts in
 * prospero-win. Reads presence.req from the private root, waits for the game's session log, restores the saved Steam
 * session (same steam_native/session store code as the app), reports the game (ClientGamesPlayed) and keeps the CM
 * session (heartbeat, reconnect 5/10/20/60 s) until the game ends, the app is back (presence.stop) or 24 h pass; then
 * games_played(0), ClientLogOff, exit. Offline: one bounded logon window, then a quiet exit (nothing queued).
 * Diagnostics: only steam.stage/steam.failed codes 901-906 and counters (no token, SteamID, AppID or name). */
#include "build_info.h"
#include "steam_presence.h"
#include "steam_native_internal.h"
#include "app_paths.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "diagnostics.h"
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {SteamNative *steam;SteamPresenceWatch watch;const char *root;} Payload;
static uint64_t utc(void){time_t t=time(NULL);return t>0?(uint64_t)t:0;}
static int p_restore(void *c){Payload *p=c;int rc=steam_native_restore(p->steam);if(rc==1)return 1;SteamNativeStatus st;steam_native_status(p->steam,&st);
 if(st.state==0||steam_native_storage_state(p->steam)!=STEAM_STORE_SAVED){diag_emit(DIAG_STEAM_FAILED,PRESENCE_DIAG_FAILED,2000+steam_native_storage_state(p->steam));return 1;}
 if(rc)diag_emit(DIAG_STEAM_FAILED,PRESENCE_DIAG_FAILED,3000+(rc<0&&rc>-1000?-rc:999));return 0;}
static int p_state(void *c){SteamNativeStatus st;steam_native_status(((Payload *)c)->steam,&st);return st.state;}
static int p_poll(void *c){return steam_native_poll(((Payload *)c)->steam);}
static uint32_t p_playing(void *c){return steam_native_playing_app(((Payload *)c)->steam);}
static int p_games_played(void *c,uint32_t appid){return steam_native_games_played(((Payload *)c)->steam,appid);}
static void p_log_off(void *c){steam_native_log_off(((Payload *)c)->steam);}
static int p_game(void *c){return steam_presence_watch(&((Payload *)c)->watch);}
static int p_stop(void *c){return steam_presence_stop_requested(((Payload *)c)->root);}
static void p_alive(void *c){(void)steam_presence_alive(((Payload *)c)->root,utc());}
static uint64_t p_now(void *c){(void)c;return np_milliseconds();}
static void p_sleep(void *c,unsigned ms){(void)c;usleep(ms*1000u);}

int main(void){
 np_init();diag_init(PS5PCGL_BUILD_ID,PS5PCGL_SDK_VERSION,PS5PCGL_LOG_HOST,9022);
 /* The game runs from /data (prospero-win): the app's private root is the /data one. */
 Payload p={0};p.root=APP_PATHS_DATA_ROOT;SteamPresenceRequest request;
 if(steam_presence_request_take(p.root,utc(),&request)||steam_presence_watch_init(&p.watch,STEAM_PRESENCE_LOGS_DIR,request.appid,request.started_at)){
  diag_emit(DIAG_STEAM_STAGE,PRESENCE_DIAG_END,PRESENCE_END_BAD_REQUEST);diag_finish(0);return 0;}
 diag_emit(DIAG_STEAM_STAGE,PRESENCE_DIAG_REQUEST,0);
 atomic_int cancelled;atomic_init(&cancelled,0);p.steam=steam_native_create(&cancelled);
 SteamPresenceResult r={0};int end=PRESENCE_END_NO_SESSION;
 if(!p.steam||steam_native_set_store(p.steam,p.root))diag_emit(DIAG_STEAM_FAILED,PRESENCE_DIAG_FAILED,1000);
 else{
  SteamPresenceOps ops={&p,p_restore,p_state,p_poll,p_playing,p_games_played,p_log_off,p_game,p_stop,p_alive,p_now,p_sleep};
  end=steam_presence_run(&ops,request.appid,&r);
  if(p.watch.found)diag_emit(DIAG_STEAM_STAGE,PRESENCE_DIAG_GAME,(int)p.watch.index);
  if(r.logons)diag_emit(DIAG_STEAM_STAGE,PRESENCE_DIAG_ONLINE,(int)r.logons);
  diag_emit(DIAG_STEAM_STAGE,PRESENCE_DIAG_PLAYING,(int)(r.sends>1000?1000:r.sends));
 }
 steam_native_destroy(p.steam);memset(&request,0,sizeof(request));steam_presence_finished(p.root);
 MemoryStats m;memory_stats(&m);diag_emit(DIAG_STEAM_STAGE,PRESENCE_DIAG_END,end);diag_emit(DIAG_PERF_RELEASED,(int)m.current,(int)(m.peak/1024u));
 diag_finish(m.current?1:0);return 0;
}
