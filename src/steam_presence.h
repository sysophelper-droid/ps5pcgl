/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_PRESENCE_H
#define PS5PCGL_STEAM_PRESENCE_H
/* Steam presence payload (docs/PLAYTIME.md section 2): our app is closed while prospero-win runs a game, so a small
 * elfldr payload (<app0>/presence.elf, console/presence_payload.c) keeps one CM session of the saved account and reports
 * the game (ClientGamesPlayed) until the game session ends. Steam then counts playtime and shows "in game".
 * Files in the private root (0600): presence.req (the app's request, read and removed by the payload), presence.run
 * (the payload is alive; rewritten every STEAM_PRESENCE_ALIVE_S), presence.stop (the app is back: end now).
 * The run loop and the session-log watch are host-tested behind SteamPresenceOps (tests/test_steam_presence.py). */
#include <stddef.h>
#include <stdint.h>

#define STEAM_PRESENCE_ELF_LIMIT (2u*1024u*1024u)   /* presence.elf in the package */
#define STEAM_PRESENCE_LIMIT_S 86400u                /* hard limit: one day */
#define STEAM_PRESENCE_START_WAIT_S 900u             /* the game's session log must appear within (prospero-win start) */
#define STEAM_PRESENCE_OFFLINE_S 240u                /* first logon: give up (quietly) after this, nothing is queued */
#define STEAM_PRESENCE_REQUEST_AGE_S 600u            /* an older presence.req is stale */
#define STEAM_PRESENCE_TICK_MS 1000u                 /* stop flag / poll cadence */
#define STEAM_PRESENCE_LOG_POLL_MS 5000u             /* session-log check cadence */
#define STEAM_PRESENCE_ALIVE_S 30u                   /* presence.run refresh; older than 3x = not running */
#define STEAM_PRESENCE_STOP_WAIT_MS 4000u            /* the app waits this long for a running payload to log off */
#define STEAM_PRESENCE_LOG_HEAD 256u                 /* session-log identity line read */
#define STEAM_PRESENCE_LOG_TAIL 8192u                /* session-log tail searched for the end markers */
#define STEAM_PRESENCE_REQUEST_SIZE 32u
#define STEAM_PRESENCE_LOGS_DIR "/data/prospero-win/logs"

/* runtime.stage / runtime.failed code of the app side (game_launch.c): stage values below, failure 1000*step+errno. */
#define STEAM_PRESENCE_DIAG 854
enum {PRESENCE_APP_STARTED=1,PRESENCE_APP_NO_SESSION=2,PRESENCE_APP_CANCELLED=3,PRESENCE_APP_STOPPED=4};
enum {PRESENCE_STEP_REQUEST=1,PRESENCE_STEP_ELF=2,PRESENCE_STEP_SEND=3};
/* steam.stage codes of the payload (value: see each). Never a token, SteamID, AppID or name. */
enum {PRESENCE_DIAG_REQUEST=901 /* request read */,PRESENCE_DIAG_GAME=902 /* session log found */,
      PRESENCE_DIAG_ONLINE=903 /* logged on (value: logons so far) */,PRESENCE_DIAG_PLAYING=904 /* game reported (value: sends) */,
      PRESENCE_DIAG_END=905 /* value: PRESENCE_END_* */,PRESENCE_DIAG_FAILED=906 /* steam.failed: value step*1000+code */};
enum {PRESENCE_END_GAME=1,PRESENCE_END_STOP=2,PRESENCE_END_LIMIT=3,PRESENCE_END_OFFLINE=4,PRESENCE_END_NO_SESSION=5,
      PRESENCE_END_REFUSED=6,PRESENCE_END_NO_GAME=7,PRESENCE_END_BAD_REQUEST=8};

/* ---- request (app -> payload) --------------------------------------------------------------------------------- */
typedef struct {uint32_t appid;uint64_t created,started_at;} SteamPresenceRequest;
void steam_presence_request_encode(const SteamPresenceRequest *r,unsigned char out[STEAM_PRESENCE_REQUEST_SIZE]);
/* 0 valid (Steam AppID, created within REQUEST_AGE_S of now and not more than 60 s ahead), -1. */
int steam_presence_request_decode(const unsigned char *in,size_t size,uint64_t now,SteamPresenceRequest *r);
/* Read and remove root/presence.req. 0, 1 absent, -1 invalid (removed too). */
int steam_presence_request_take(const char *root,uint64_t now,SteamPresenceRequest *r);

/* ---- session-log watch (prospero-win session-N.log, N 0..7) --------------------------------------------------- */
enum {PRESENCE_GAME_WAITING=0,PRESENCE_GAME_RUNNING=1,PRESENCE_GAME_ENDED=2};
typedef struct {char dir[512];uint32_t appid;uint64_t started_at,report_time;int found;unsigned index;} SteamPresenceWatch;
int steam_presence_watch_init(SteamPresenceWatch *w,const char *logs_dir,uint32_t appid,uint64_t started_at);
/* WAITING (no log of this game yet), RUNNING (found, no end marker), ENDED: the log has PW_WINE64 session_end, exit
 * or done, or its slot was reused by another session (head changed) or removed. */
int steam_presence_watch(SteamPresenceWatch *w);

/* ---- run loop ------------------------------------------------------------------------------------------------ */
typedef struct {
    void *context;
    int (*restore)(void *context);                 /* open the saved session: 0 attempted, 1 none / logout pending */
    int (*state)(void *context);                   /* SteamNativeStatus.state (3 online, 7 reconnecting, 8 refused, 0 none) */
    int (*poll)(void *context);                    /* steam_native_poll (heartbeat, reconnect backoff) */
    uint32_t (*playing)(void *context);            /* appid the current CM session reports, 0 none */
    int (*games_played)(void *context,uint32_t appid);
    void (*log_off)(void *context);                /* ClientLogOff + disconnect; the saved session stays */
    int (*game)(void *context);                    /* PRESENCE_GAME_* */
    int (*stop_requested)(void *context);          /* presence.stop exists */
    void (*alive)(void *context);                  /* refresh presence.run */
    uint64_t (*now_ms)(void *context);             /* monotonic */
    void (*sleep_ms)(void *context,unsigned ms);
} SteamPresenceOps;
typedef struct {int end;unsigned logons,sends,stops_sent;uint64_t online_ms;} SteamPresenceResult;
/* Waits for the game, logs on, reports appid, keeps the session (re-reporting after a reconnect) and ends with
 * games_played(0) + ClientLogOff when online. Returns PRESENCE_END_*. */
int steam_presence_run(const SteamPresenceOps *ops,uint32_t appid,SteamPresenceResult *result);

/* ---- payload side files ------------------------------------------------------------------------------------- */
int steam_presence_alive(const char *root,uint64_t now);   /* write presence.run */
int steam_presence_stop_requested(const char *root);       /* 1 presence.stop exists */
void steam_presence_finished(const char *root);            /* remove presence.run */
/* 1 when presence.run exists and was refreshed within 3*ALIVE_S of now. */
int steam_presence_running(const char *root,uint64_t now);

/* ---- app side ------------------------------------------------------------------------------------------------ */
typedef struct {
    void *context;
    uint64_t (*now)(void *context);                               /* UTC seconds */
    void (*sleep_ms)(void *context,unsigned ms);
    /* Send the ELF to elfldr (127.0.0.1:9021). 0 or -1 errno. */
    int (*send)(void *context,const unsigned char *elf,size_t size);
} SteamPresenceLaunchOps;
/* The app is back (start-up) or starts another game: presence.stop, wait up to STOP_WAIT_MS for a running payload to
 * log off, then remove the flag. Returns 1 when a payload was running, 0 none. */
int steam_presence_stop(const SteamPresenceLaunchOps *ops,const char *root);
/* Right before runtime_launch_start of a Steam game with a signed-in session: stop an older payload, write
 * presence.req and send elf. For a shared copy wait up to 2 s for pickup. Failure only disables presence. 0 or -1 errno (step in *step). */
int steam_presence_start_copy(const SteamPresenceLaunchOps *ops,const char *root,uint32_t appid,const unsigned char *elf,size_t size,int *step,uint32_t player,uint32_t owner);
int steam_presence_take_blocked(const char *root);
int steam_presence_start(const SteamPresenceLaunchOps *ops,const char *root,uint32_t appid,const unsigned char *elf,size_t size,int *step);
/* The payload ELF embedded in the native app (build/presence_elf.h, scripts/native_app.py); *size 0 when absent
 * (host and other builds). */
void steam_presence_embedded(const unsigned char **elf,size_t *size);
/* The launch was refused after start: drop the request and stop the payload. */
void steam_presence_cancel(const SteamPresenceLaunchOps *ops,const char *root);
#endif
