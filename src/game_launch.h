/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GAME_LAUNCH_H
#define PS5PCGL_GAME_LAUNCH_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "game_profile.h"
#if PS5PCGL_STEAM_ONLINE
#include "steam_online_app.h"
#endif
#include "lapy_client.h"
#include "psfwd_tile.h"
#include "runtime_launch.h"
#include "runtime_prospero.h"
#include "session_reason.h"
#include "steam_appinfo.h"
#include "epic_games.h"
#include "gog_auth.h"
#include "game_data.h"
#include "i18n_code.h"

/* Launch pipeline of an installed Steam game (tasks 50-56, app side;
 * docs/GAME_LAUNCH.md section 2) on top of the wave 1/2 modules:
 *   prepare: runtime check -> install record -> licence -> appinfo + PE
 *            analysis + executable choice (pe_image, game_profile) ->
 *            SteamStub detection and licence-gated unwrap on a copy ->
 *            Steamworks layer (owned DLC, steam_api swap with backup) ->
 *            prefix from the runtime template -> input presets + .profile
 *   start:   profiles.lst (game first) -> runtime_launch_start
 *   finish:  after the return: last played + compatibility from the outcome
 *   release: download manager hook before verify/update/move/uninstall
 *   forget:  download manager hook after a logout / account change
 *   tile:    per-game Home tile (psfwd_tile + ShadowMountPlus)
 * Steam Cloud before/after the session is run by the UI flow through the
 * download manager hooks (between prepare and start / after the result).
 * Everything here blocks (file IO, CM through ops->app_info, SMP over
 * 127.0.0.1): worker threads only. Calls are serialised by a process-wide
 * lock so a launch never races the download thread's release hook on the
 * same game folder. Console-only calls (sceLncUtil*, SystemService) sit
 * behind ops->backend (runtime_launch_native_backend() in the native app,
 * injected fakes on the host). Diagnostics: runtime.stage/failed 800-849,
 * codes only (no names, paths or ids). */

#define GAME_LAUNCH_REASON 96            /* deprecated built-in Polish detail line (reason, notes), bytes incl. NUL */
#define GAME_LAUNCH_EXE_MAX 1024u        /* .exe files of the manifests considered (and Unity's marker files) */
#define GAME_LAUNCH_EXE_ARENA (128u*1024u)
#define GAME_LAUNCH_MARKER_FILES 8u      /* shipped SDL / Unity Input System / Rewired files read for content hints */
#define GAME_LAUNCH_LIST_MAX 128u        /* appids passed to profiles.lst */

enum {GAME_LAUNCH_STAGE_NONE=0,GAME_LAUNCH_STAGE_RUNTIME=1,GAME_LAUNCH_STAGE_INSTALL=2,GAME_LAUNCH_STAGE_LICENSE=3,
      GAME_LAUNCH_STAGE_EXECUTABLE=4,GAME_LAUNCH_STAGE_DRM=5,GAME_LAUNCH_STAGE_STEAMWORKS=6,GAME_LAUNCH_STAGE_PREFIX=7,
      GAME_LAUNCH_STAGE_PROFILE=8,GAME_LAUNCH_STAGE_START=9,GAME_LAUNCH_STAGE_COUNT};
enum {GAME_LAUNCH_OK=0,
      GAME_LAUNCH_E_UNAVAILABLE=1,     /* no console launch backend in this build */
      GAME_LAUNCH_E_RUNTIME_MISSING=2, /* /data/homebrew/PPSA99995 or its manifest absent */
      GAME_LAUNCH_E_RUNTIME_DAMAGED=3, /* manifest check failed, prefix template or gbe DLLs missing */
      GAME_LAUNCH_E_NO_DATA=4,         /* private root is not on /data (no Lapy grant) */
      GAME_LAUNCH_E_NOT_INSTALLED=5,   /* no complete install record / drive missing */
      GAME_LAUNCH_E_BUSY=6,            /* an unfinished queue operation of this game */
      GAME_LAUNCH_E_LICENSE=7,         /* the signed-in account does not own the game */
      GAME_LAUNCH_E_OFFLINE=8,         /* licence or appinfo cannot be confirmed (signed out, CM error) */
      GAME_LAUNCH_E_EXECUTABLE=9,      /* no Windows executable found */
      GAME_LAUNCH_E_UNSUPPORTED=10,    /* anti-cheat, launcher, architecture, D3D12 without VKD3D, user */
      GAME_LAUNCH_E_DRM=11,            /* SteamStub variant that cannot be removed / copy failed verification */
      GAME_LAUNCH_E_STEAMWORKS=12,     /* steam_api swap or steam_settings failed */
      GAME_LAUNCH_E_PREFIX=13,         /* prefix copy failed */
      GAME_LAUNCH_E_SPACE=14,          /* not enough space on /data for the prefix */
      GAME_LAUNCH_E_PROFILE=15,        /* game profile unreadable or refused by the generator */
      GAME_LAUNCH_E_LIBRARY_FULL=16,   /* profiles.lst full of foreign entries */
      GAME_LAUNCH_E_REFUSED=17,        /* every launch method refused */
      GAME_LAUNCH_E_CANCELLED=18,
      GAME_LAUNCH_E_FAILED=19,         /* IO or internal error (errno in sys_errno) */
      GAME_LAUNCH_E_COUNT};

/* One validated launcher command, carried in memory from return to the immediate launch only. */
typedef struct {
    uint32_t appid;
    char exe[GAME_PROFILE_PATH],args[GAME_PROFILE_ARGUMENTS],wd[GAME_PROFILE_PATH];
    int epic_words;
} GameLaunchHandoff;

typedef struct {
    void *context;
    const GameLaunchHandoff *handoff;   /* immediate continuation, NULL for an ordinary launch */
    /* Installed game folder (non-blocking): 0 found, 1 not installed, 2 an
     * unfinished queue operation of this game, 3 its drive is unavailable. */
    int (*locate)(void *context,uint32_t appid,char *game_dir,size_t capacity);
    /* Licence from the signed-in account's catalog synchronized in this session:
     * 1 personal, 2 shared, 0 absent, -1 unknown, -2 saved or retained.
     * Shared rows are rechecked through steam_access. */
    int (*owns)(void *context,uint32_t appid);
    /* SteamID64 of the signed-in account, 0 none. */
    uint64_t (*steamid)(void *context);
    /* Appinfo of appid with per-depot DLC ownership (CM, blocking; download_app_info).
     * Also returns info->branch when offline for cache selection. STEAM_BRANCH_UNAVAILABLE is terminal. */
    int (*app_info)(void *context,uint32_t appid,SteamAppInstallInfo *info,uint8_t dlc_owned[STEAM_APPINFO_DEPOTS],atomic_int *cancel);
    /* Optional: display name ("" unknown) for the .profile and the tile. */
    int (*name)(void *context,uint32_t appid,char *out,size_t capacity);
    /* Optional (worker, blocking; download_app_dlc): owned DLC of appid from its
     * listofdlc, DLC without depots included; added to the depot DLC for the
     * Steamworks layer. 0 ok (*count), otherwise ignored (depot DLC only). */
    int (*owned_dlc)(void *context,uint32_t appid,uint32_t *dlc,unsigned capacity,unsigned *count,atomic_int *cancel);
    /* Optional: installed appids (profiles.lst keeps their entries). */
    unsigned (*installed)(void *context,uint32_t *appids,unsigned capacity);
    /* Optional: progress of the running stage (GAME_LAUNCH_STAGE_*, bytes; total 0 = none). */
    void (*progress)(void *context,int stage,uint64_t done,uint64_t total);
    const RuntimeLaunchBackend *backend; /* runtime_launch_native_backend(); NULL = GAME_LAUNCH_E_UNAVAILABLE at start */
    const char *runtime_dir;             /* NULL = selected runtime package */
    const char *language;                /* default game language ("Język gier", Steam name), NULL/unknown = console
                                          * language (steamworks_language_resolve); the profile's "Język gry" wins,
                                          * then the game's languages decide (game_launch_languages) */
    /* Runtime .37 (docs/PERF_OVERLAY.md), Ustawienia's defaults: fps_limit GAME_FPS_LIMIT_* for a profile's GLOBAL (0 = none, as
     * OFF), hud_corner RUNTIME_HUD_* and hud_small (1: 1x, else 2x) of the performance overlay. */
    uint8_t fps_limit,hud_corner,hud_small,hud_xl;
    /* 1.4.3 UX round: Ustawienia's "Klawisze po Create + trójkąt" (GAME_SWITCH_PRESET_*) for a profile on GAME_SWITCH_PRESET_PROFILE */
    uint8_t switch_preset;
    /* 1.4.4: Ustawienia's "Wyjście 120 Hz" (1 on) for a profile on GAME_REFRESH_DEFAULT (game_refresh_effective_120) */
    uint8_t refresh_120;
    /* 1.4.5 (docs/GAME_PAD.md "Light bar w kolorze okładki"): the colour (0x00RRGGBB) the menu's light bar showed for the cover
     * of game cover_light_appid (pad_lightbar.c; Ustawienia's "Podświetlenie pada" on), GAME_COVER_LIGHT_NONE none. A game on
     * "Light bar: Jak konsola" whose appid it is gets it as [input] light_bar (ds_extras); 0 / any other appid: none. */
    uint32_t cover_light_appid,cover_light;
    const LocalNetOps *net;              /* tiles/SMP, NULL = local_net_default() */
    const char *tile_template;           /* psfwd template, NULL = <app0>/psfwd */
    /* Epic games (docs/EPIC_LAUNCH.md; NULL: Epic games are not launched). epic_session: copy of the signed-in Epic
     * session (non-blocking; 0 or -1). epic_exchange: one-time exchange code for that session's token (blocking, at most
     * once per start, right before the runtime starts the game). epic_ownership (optional): ownership token bytes of
     * namespace:catalog (managed memory) for OwnershipToken games. Secrets: never logged, wiped after use. */
    int (*epic_session)(void *context,EpicSession *out);
    int (*epic_exchange)(void *context,const EpicSession *session,char *code,size_t capacity,atomic_int *cancel);
    int (*epic_ownership)(void *context,const EpicSession *session,const char *ns,const char *catalog,unsigned char **token,size_t *size,atomic_int *cancel);
    /* EOS overlay (optional, src/epic_overlay.h): installs/updates the overlay in dir with the session's token (blocking,
     * best effort; epic_overlay_ensure codes). NULL: only an overlay already in dir is used. */
    int (*epic_overlay)(void *context,const EpicSession *session,const char *dir,atomic_int *cancel);
    /* R2 (optional, docs/EPIC_LAUNCH.md section 7): the deployment id of the installed game (assets/v2 sidecar
     * "deploymentId", Legendary's -epicdeploymentid) into out (EPIC_DEPLOYMENT_MAX+1 bytes); blocking, best effort.
     * 0 found, 1 none named, else a failure code (the start goes on without it). Never logged. */
    int (*epic_deployment)(void *context,const EpicSession *session,const char *ns,const char *catalog,const char *app,
                           char *out,size_t capacity,atomic_int *cancel);
    /* Steam presence payload (optional, docs/PLAYTIME.md section 2): called right before runtime_launch_start of a Steam
     * game when steamid() names a signed-in account; appid 0 = the launch was refused, drop the request. 0 started,
     * -1 failed (never blocks the launch: runtime.failed 854 only). game_launch_presence_native on the console. */
    int (*presence)(void *context,uint32_t appid,uint32_t player,uint32_t owner);
    /* Revalidate shared access on the CM worker, also immediately before handoff. */
    int (*steam_access)(void *,uint32_t appid,uint64_t player,uint32_t *owner,int *family,atomic_int *cancel);
    /* Optional (worker, blocking; download_app_languages): languages listed by a Steam game's appinfo
     * (common/languages, supported_languages) as a steamworks_language_bit mask, 0 = no list. 0 ok, otherwise
     * unavailable (the language depots and the stored list of the last online start decide). */
    int (*app_languages)(void *context,uint32_t appid,uint32_t *mask,atomic_int *cancel);
    /* Local games (docs/LOCAL_GAMES.md; NULL: local games are not launched): the scan's entry of id - its chosen
     * executable (relative, '/'; "" none), architecture and LOCAL_PROBLEM_*. Non-blocking. 0 or -1. */
    int (*local_info)(void *context,uint32_t id,char *exe,size_t capacity,uint8_t *arch,uint8_t *problem);
    /* Item 33b (optional, non-blocking): the Steam AppID the library gives local game id (local_library_steam_appid: its
     * steam_appid.txt, else the player's or the automatic cover match), 0 none. A copy of a Steam game the signed-in
     * account owns then gets the Steamworks layer (docs/STEAMWORKS_LAYER.md "Lokalne kopie gier Steam"). */
    uint32_t (*local_steam_appid)(void *context,uint32_t id);
    /* GOG games (docs/GOG_LAUNCH.md) launch without an account (DRM-free): the install's gog-game.bin decides. gog_session
     * (optional, non-blocking; 0 or -1): copy of the signed-in GOG session, used only for the playtime report of the
     * session (gog_playtime); NULL or no session: the session is queued without an account and dropped. */
    int (*gog_session)(void *context,GogToken *out);
    /* Night 2026-11-15 L2 (optional; docs/STEAM_INSTALL_L2.md section 4): folders of a Steam game's save rules before it starts
     * (steam_cloud_prepare_folders: prefix, and the game folder for GameInstall), even with Cloud off. Worker, blocking, no
     * network. 0 (*created), -1 errno (the launch goes on: runtime.failed 882). */
    int (*cloud_folders)(void *context,uint32_t appid,uint64_t steamid,const char *game_dir,const char *prefix_dir,
                         const SteamAppInstallInfo *info,unsigned *created);
#if PS5PCGL_STEAM_ONLINE
    OnlineCall online_call;
    int (*online_reserve)(void *,int);
    int tile,polish;
#endif
} GameLaunchOps;

typedef struct {
    int stage;                           /* stage reached (failing stage on error) */
    int error;                           /* GAME_LAUNCH_E_* */
    int sys_errno;                       /* errno of the failing step, 0 none */
    char reason[GAME_LAUNCH_REASON];     /* deprecated: built-in Polish text of reason_code ("niewspierane: SteamStub 2.1 (x86)"), "" none */
    char runtime_version[32];
    uint32_t caps;                       /* RUNTIME_CAP_* of the installed runtime */
    uint8_t online;                      /* suppress the separate presence payload */
    uint8_t online_stage;                /* SO_STAGE_* on an online failure, 0 otherwise */
    uint8_t online_ceg,online_scan_hint;  /* report only the effective mode and incomplete non-CEG scan */
    uint8_t pad_switch;                  /* installed runtime accepts [overlay] pad_switch */
    uint8_t hud_xl;                      /* manifest accepts [hud] size = 3 */
    uint8_t stall_hint;                  /* installed runtime accepts [stall] text_hint */
    char profile_sha256[65];             /* digest of the installed .profile (launch journal) */
    uint8_t drm,compat,stub_variant,unwrapped; /* GAME_DRM_*, GAME_COMPAT_*, STEAMSTUB_*, 1 = copy used */
    uint8_t input_fallback;              /* DualSense asked but the runtime lacks it: XInput used */
    uint8_t graphics_fallback;           /* Direct3D 12 detected, the runtime lacks VKD3D, the game imports an older D3D: DXVK */
    uint8_t tuning;                      /* pad keys written: 1 dead zone / rumble (RUNTIME_CAP_DEADZONE), 2 trigger effects / light
                                            bar (RUNTIME_CAP_DS_EXTRAS), 4 in-game switch (RUNTIME_CAP_INPUT_SWITCH), 8 mouse side
                                            buttons / wheel bindings (RUNTIME_CAP_MOUSE_WHEEL), 16 (1.4.5) the light bar is the
                                            cover's colour (with 2) */
    uint8_t mouse_dropped;               /* bindings to the mouse side buttons / wheel left out: the runtime lacks mouse_wheel */
    uint8_t overlay;                     /* "Nakładka wydajności": 0 off, 1 the runtime's FPS counter, 2 DXVK's HUD ([debug] env), 3 the cursor-plane
                                            overlay of runtime .37 ([hud] show = on, every renderer) */
    uint8_t menu;                        /* runtime .19 "Nakładka w grze": [overlay] menu = on written (capability overlay) */
    uint8_t fps_limit;                   /* runtime .37: [display] fps_limit written (frames a second, 0 none) */
    uint8_t fps_limit_dropped;           /* runtime .37: 40 asked without 120 Hz output, or the runtime lacks hud: none written */
    unsigned steamworks_dlls;            /* steam_api DLLs handled by the layer */
    uint8_t steam_client;                /* 1: gbe steamclient mode (the game's own steam_api kept) */
    uint8_t steam_client_fallback;       /* steamclient wanted, the runtime bundle lacks it: library mode used */
    uint32_t steam_player;               /* preflight binding only, never persisted */
    uint8_t licence_cached;              /* Steam: licence from the library saved by an earlier session (offline / not refreshed) */
    uint8_t appinfo_cached;              /* Steam: launch data from the game's .ps5steam/appinfo.bin (Steam unreachable) */
    uint8_t epic_offline;                /* Epic: started without the account's login words (no Epic session) */
    uint8_t aow3_launcher;               /* show the guest hint for this launch only */
    GameLaunchHandoff handoff;           /* also used when Epic rebuilds the command at start */
    uint8_t gog_galaxy;                  /* GOG: the executable imports Galaxy(64).dll - achievements and GOG online play unavailable */
    char language[16];                   /* effective game language (Steam name: gbe configs.user.ini / -epiclocale) */
    uint8_t language_reason;             /* STEAMWORKS_LANGUAGE_*: 2/3 = the wanted language is not in the game */
    char language_note[GAME_LAUNCH_REASON]; /* deprecated built-in Polish "polski niedostępny — angielski", "" when used as chosen
                                          * (the UI: language_reason + the names of steamworks_language_label) */
    RuntimePrefixProgress prefix;
    RuntimeLaunchResult launch;          /* start only */
    I18nCode reason_code;                /* the failure detail as key + parameters (resolved on the UI thread:
                                          * i18n_code_text), id 0 = none; reason holds its built-in Polish text */
    GameProfileDetected handoff_detection; /* Epic start fallback if the hand-off repair could not be saved */
    char handoff_previous[GAME_PROFILE_PATH];
} GameLaunchReport;

/* Stages 1-8. 0 ready (report filled: caps, digest), -1 with report->error.
 * The detection result is saved in the game profile even when a later step
 * fails, so the details screen shows the DRM/compatibility status. It is
 * merged into the newest stored record under the store lock. This preserves
 * the player's choices and can clear launch overrides left by a helper hand-off. */
int game_launch_prepare(const GameLaunchOps *ops,uint32_t appid,atomic_int *cancel,GameLaunchReport *report);
/* Local games (PROVIDER_LOCAL, docs/LOCAL_GAMES.md section 5) run in place from their folder (USB or <private>/local):
 * no install record, no licence (stage 3 only refuses a scan marked unsupported), the scan's executable unless the
 * player chose one, stages 5-6 skipped (no SteamStub removal, no Steam layer), nothing written in the game folder.
 * Epic games (GAME_ID_PROVIDER == PROVIDER_EPIC) run the same stages from the install's epic-game.bin: stage 3 checks
 * the Epic session (or CanRunOffline), stage 4 takes the manifest's launch executable, stages 5-6 are skipped (no
 * SteamStub, no Steam layer) and stage 8 writes the .profile without the account arguments. The start fetches the
 * exchange code (and the ownership token) and rewrites the .profile with the full command line (DESIGN_H section 3);
 * game_launch_finish and the start-up cleanup rewrite it without them again.
 * Stage 9: profiles.lst (appid first, then installed games that have a
 * .profile) and runtime_launch_start(origin, digest of prepare). 0 accepted
 * (the system closes the app), -1 with report->error. caps/digest come from
 * the prepare report (prepared may be NULL: runtime checked again). */
int game_launch_start(const GameLaunchOps *ops,uint32_t appid,int origin,const GameLaunchReport *prepared,GameLaunchReport *report);
/* After a session (runtime_launch_recover): last played = journal start,
 * compatibility (unless the user set it): clean -> works, crash/no
 * frame/start failure -> problems with a note. console_model (optional) receives SESSION_STATE_MODEL_* or 0.
 * changes (optional) receives SESSION_CHANGE_* for successful writes that affect the next launch.
 * handoff (optional) receives a one-time continuation on return from the automatic AoW3 launcher.
 * 0 saved, 1 nothing to do, -1 errno. */
int game_launch_finish(const RuntimeJournal *journal,const RuntimeSessionReport *session,uint8_t *console_model,uint8_t *changes,
                       GameLaunchHandoff *handoff);
/* 1.4.5 memory fix offer (docs/GAME_PROFILES.md): call before game_launch_finish. 1 when the result screen should ask whether the
 * game's profile gets PW_PS5_HIGH_RESERVE_SHIFT=1 + PW_PS5_VIRTUAL_LIMIT=1: the session log's last write is within
 * SESSION_MEMFIX_WINDOW_S of its head time (else of the hand-off), its log tail has Wine 1260's refusal (status 0xc0000018), the runtime has Wine 1266 (0.2.0-ps5pcgl.38+), the player has
 * not answered for this game yet and neither the profile nor a rule names the shift. 0 otherwise. */
int game_launch_memory_offer(const GameLaunchOps *ops,const RuntimeJournal *journal,const RuntimeSessionReport *session);
/* The player's answer: accept 1 adds both env lines to the profile (a name it has stays as it is; ENOSPC: no free line for the
 * shift: nothing kept), 0 changes nothing; the answer is kept (<private>/launch/<stem>.memfix) and the game is not asked again
 * (until its profile is reset). 0 or -1 errno. */
int game_launch_memory_fix(uint32_t appid,int accept);
/* Reason of the game's last session (session_reason.h; stored by game_launch_finish). 0, 1 none yet, -1 errno. */
int game_launch_last_session(uint32_t appid,SessionReason *out);
/* "Reset Windows" (docs/WINDOWS_RESET.md, confirmed by the player): the game's prefix becomes <prefix>.reset-old under the
 * launch lock; the next launch makes a new prefix and carries the kept folders over (prefix_reset.h). 0 begun, 1 nothing
 * to reset (no prefix yet / a reset already waits), -1 errno. Blocking (a rename); worker threads only. */
int game_launch_reset_windows(uint32_t appid);
/* Console GameLaunchOps.presence: presence.req in the /data private root + the embedded presence payload to elfldr
 * (steam_presence_start; no /data root or no embedded payload: -1). game_launch_presence_stop: the app is back
 * (start-up): a running payload reports "not playing", logs off and exits (steam_presence_stop). */
int game_launch_presence_native(void *context,uint32_t appid,uint32_t player,uint32_t owner);
int game_launch_presence_stop(void); /* 1: the payload saw playing_blocked */
#if PS5PCGL_STEAM_ONLINE
void game_launch_abandon(const GameLaunchOps *,uint32_t);
#endif
/* DownloadConfig.prepare_game hook (download thread): restores the
 * original steam_api DLLs (steamworks_restore) and removes the SteamStub-free
 * copy before verify/update/move/uninstall; uninstall also removes the Home
 * tile, the prospero-win .profile and its profiles.lst line. ctx: const
 * GameLaunchOps * or NULL. reason = DownloadOp. Returns -1 if an online
 * handoff could not be revoked. Offline Steamworks repair remains best effort. */
int game_launch_release(void *ctx,uint32_t appid,const char *game_dir,int reason);
/* DownloadConfig.forget_account hook (download thread): after a logout or an
 * account change, removes the per-account Steamworks files (steamworks_forget:
 * configs.user.ini with the SteamID, ownership ticket) and the licence-bound
 * SteamStub-free copy of every installed game. */
void game_launch_forget(void *ctx,uint32_t appid,const char *game_dir);
/* DownloadConfig.purge_game hook and "Wyczyść dane odinstalowanych gier" (docs/GAME_DATA_CLEANUP.md): under the launch
 * lock, removes appid's data outside its folder (game_data_purge: Wine prefix, prospero-win .profile and its profiles.lst
 * line, our profile, Cloud state). 0, or -1 errno of the first part that stayed. */
int game_launch_purge(void *ctx,uint32_t appid);
/* The same for "Wyczyść dane odinstalowanych gier" with what was removed (r may be NULL). */
int game_launch_data_purge(uint32_t appid,GameDataResult *r);
/* App start (worker, after the download manager's install table is ready):
 * drops our steam-<appid>.profile lines of profiles.lst whose .profile is gone
 * or whose game is not in ops->installed (when given), so the runtime never
 * lists a game it cannot start. Foreign lines are untouched; nothing is
 * written when nothing is stale, nor when the runtime cannot be checked (its
 * list limit is unknown). 0 (dropped = lines removed), 1 skipped (no /data
 * root), -1 errno. Diagnostics: runtime.stage 843 (count). */
int game_launch_profiles_cleanup(const GameLaunchOps *ops,unsigned *dropped);
/* Profile editor save (ui-io worker): under the lock of the launch and the
 * release/forget hooks, the stored profile is re-read and only the editor's
 * fields (input mode, preset, mouse stick/speed, dead zone, bindings, the
 * input override bit, "Język gry") are replaced. 0 or -1 errno (EINVAL, ENOTSUP newer). */
int game_launch_profile_edit(const GameProfile *edit);
/* "Profil gry" pickers (ui-io worker): the .exe files of the installed game from its stored
 * manifests (path normalised with '/', size, role from the name, architecture read from the
 * file's PE header; 0 = not a readable PE) ranked game, launcher, others, tools last (then
 * shallow before deep, larger first), and its folders ("" = the game folder first, then the
 * folders holding .exe files, then the others shallow first). *_total = entries found (the
 * lists keep the first GAME_LAUNCH_PICK_MAX). 0 listed, 1 not installed (or a queue operation
 * of the game is unfinished), -1 errno. */
#define GAME_LAUNCH_PICK_MAX 31u
typedef struct {char path[GAME_PROFILE_PATH];uint64_t size;uint8_t role,arch;} GameLaunchFile;
typedef struct {
    unsigned file_count,dir_count,files_total,dirs_total;
    GameLaunchFile files[GAME_LAUNCH_PICK_MAX];
    char dirs[GAME_LAUNCH_PICK_MAX][GAME_PROFILE_PATH];
} GameLaunchFiles;
int game_launch_list_files(const GameLaunchOps *ops,uint32_t appid,GameLaunchFiles *out);
/* "Język gry" (docs/GAME_PROFILES.md): languages of a game and the language a launch would use. Worker threads only
 * (file IO; with network != 0 and no stored list also ops->app_languages, blocking). Sources, in order: the list stored
 * by the last online start (<game>/.ps5steam/languages.bin), the language depots of the launch data cache
 * (appinfo.bin), ops->app_languages. Epic games: no language list (supported 0, -epiclocale as chosen). The picker
 * offers choices[0..choice_count) (settings indices, settings order; every language when unknown; the profile's
 * own choice always listed) plus "Domyślny" (index 0, not in the list). 0 filled (also with an unknown list),
 * -1 errno (EINVAL; the profile unreadable: EINVAL/ENOTSUP). */
enum {GAME_LANGUAGES_APPINFO=1,GAME_LANGUAGES_DEPOTS=2};
typedef struct {
    uint32_t supported;                  /* steamworks_language_bit mask of the game, 0 = unknown */
    uint8_t source;                      /* GAME_LANGUAGES_* bits, 0 unknown */
    uint8_t choice;                      /* profile "Język gry": settings index, 0 = "Domyślny" */
    uint8_t reason;                      /* STEAMWORKS_LANGUAGE_* of effective */
    uint8_t choice_count;
    uint8_t choices[GAME_LANGUAGE_CHOICES]; /* picker: settings indices (1..30) */
    char wanted[16];                     /* Steam name asked for: the profile's choice, else ops->language/console */
    char effective[16];                  /* Steam name used: gbe language, depot language, -epiclocale source */
    char note[GAME_LAUNCH_REASON];       /* deprecated built-in Polish "polski niedostępny — angielski", "" when as chosen */
} GameLanguageInfo;
int game_launch_languages(const GameLaunchOps *ops,uint32_t appid,int network,GameLanguageInfo *out);
/* DownloadConfig.game_language (any worker thread, blocking file IO): the profile's "Język gry" of appid (settings
 * index), 0 = none / no profile / unreadable. ctx unused (GameLaunchOps * or NULL). */
unsigned game_launch_language_choice(void *ctx,uint32_t appid);
/* Removes the stored profile of appid (damaged or written by a newer version):
 * the next load gives the defaults. 0 (also when absent) or -1 errno. */
int game_launch_profile_reset(uint32_t appid);
/* Home tile for appid (psfwd_tile_install + ShadowMountPlus). cover: 0x00RRGGBB
 * width x height or NULL (placeholder icon). 0 created and registered, 1
 * created (SMP registration pending/uncertain), -1 errno (EACCES no /data). */
int game_launch_tile(const GameLaunchOps *ops,uint32_t appid,const char *name,const uint32_t *cover,unsigned width,unsigned height,
                     PsfwdTileReport *report);
/* Text of an error code: catalogue key (any thread; I18N_KEY_COUNT for OK) and its text in the active language (UI thread
 * only; never NULL). */
unsigned game_launch_error_key(int error);
const char *game_launch_error_text(int error);
#ifdef GAME_LAUNCH_TEST
void game_launch_start_files_hook_for_test(void (*fn)(const char *game));   /* O8: called between the key and reading the list */
#endif
#endif
