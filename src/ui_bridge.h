/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_BRIDGE_H
#define PS5PCGL_UI_BRIDGE_H
#include <stddef.h>
#include <stdint.h>
#include "ui_model.h"
#include <stdatomic.h>
#include "network_client.h"
#include "draw_cpu.h"
#include "game_profile.h"
#include "install_store.h"
#include "memory_budget.h"
#include "session_reason.h"
/* UI bridge (docs/UI_2.md section 5): fills UiModel from the application
 * services and turns UI intents into service calls.
 *
 * The core (ui_bridge.c) is backend-neutral: services are reached through
 * UiBridgeOps so the logic is testable with fakes. ui_bridge_net.c provides
 * the console operations (NetworkClient, storage_targets, install_store,
 * PrivateStore); calls whose service API does not exist yet are stubs marked
 * "INTEGRATION:" there.
 *
 * Threads: every ui_bridge_* function runs on the UI thread and never blocks
 * on IO. Blocking operations (ops marked "worker") run on the bridge's own
 * "ui-io" thread; their results are picked up by ui_bridge_sync. Covers: the
 * existing single-selection cover API is driven round-robin over the wanted
 * AppIDs (focused first, then visible, then the next row) and every decoded
 * cover is copied into one of the texture slots (LRU, pinned while wanted; how many
 * follows the budget, ui_bridge_cover_slots). Memory: bridge state ~0.4 MiB + slots x 194 400 B.
 * Favourites: per-account set of up to UI_FAVORITES_MAX AppIDs with their
 * names, file "favorites-<owner hash>.bin" in the private root.
 *
 * Wave 4: installs come from the download manager's install table
 * (install_table op; the drive scan is only a fallback for glue without it),
 * the game language preference (ui-prefs.bin v2, applied through the language
 * op), an install size that never arrives turns into "Rozmiar nieznany" after
 * UI_SIZE_TIMEOUT_MS, and a one-time start-up upkeep job (launch_cleanup).
 *
 * WP-J2 (docs/UI_2.md section 5a): UI preferences (default drive, renderer,
 * tile option; file ui-prefs.bin through the favourites file ops), the
 * control profile editor (GameProfile loaded/saved on the worker, edited on
 * the UI thread), the Steam Cloud status/decision of the download manager
 * and the launch flow state machine (checks -> Cloud before the game ->
 * runtime start -> wait to be closed; after the return: result + Cloud
 * upload). Every new op is optional: a missing one makes its feature
 * "not available" instead of failing. */

/* Thumbnail texture slots (docs/GAME_COVERS.md "Pamięć"): the table holds UI_COVER_SLOTS, the slots in use
 * follow the managed budget (ui_bridge_cover_slots): 32 with the 64 MiB minimum, up to 128 MiB of 180x270
 * thumbnails (all of UI_COVER_SLOTS) with the 512 MiB maximum - visible rows, the next and previous page and
 * the Start carousel stay decoded. */
#define UI_COVER_SLOTS 640u
#define UI_COVER_SLOTS_MIN 32u
#define UI_COVER_BYTES_MAX (128u * 1024u * 1024u)
/* High-resolution covers (docs/GAME_COVERS.md "Okładki w pełnej jakości"): decoded at the display size by the
 * images worker (details 420x630, carousel 300x450, hero 960x310) and kept here in an LRU bounded by slots and
 * bytes. The byte cap follows the budget: 7 MiB with the 64 MiB minimum (6 carousel + 1 details + 1 hero =
 * 5.5 MB at most at once), up to 64 MiB; while a download runs 3 MiB .. 32 MiB. */
#define UI_LARGE_SLOTS 64u
#define UI_LARGE_BYTES memory_share(7u * 1024u * 1024u, 1u, 7u, 64u * 1024u * 1024u)
#define UI_LARGE_BYTES_DOWNLOADING memory_share(3u * 1024u * 1024u, 1u, 14u, 32u * 1024u * 1024u)
#define UI_LARGE_TIMEOUT_MS 15000u   /* give up waiting for one large cover (network + 2x JPEG decode) */
#define UI_COVER_WANT_MAX 192u
#define UI_COVER_TIMEOUT_MS 6000u     /* give up waiting for one cover */
#define UI_COVER_RETRY_MS 30000u      /* do not ask again for an unavailable cover */
#define UI_COVER_TEXTURE_BASE 0x00100000u
#define UI_FAVORITES_MAX 256u
#define UI_INSTALLED_MAX 256u
#define UI_FAVORITES_MAGIC "PS5FAVS1"
#define UI_FAVORITES_HEADER 24u
#define UI_FAVORITES_FILE_MAX (UI_FAVORITES_HEADER+UI_FAVORITES_MAX*(6u+(UI_NAME_BYTES-1u)))
#define UI_STORAGE_REFRESH_MS 5000u   /* while the install dialog is open */
#define UI_NOTICE_MS 3000u
#define UI_BRIDGE_IDLE_SYNC_MS 16u   /* PEERS O7: idle fallback deadline, checked at each poll */
#define UI_PROFILE_MAX (UI_INSTALLED_MAX + 1u) /* installed games + the game on screen */
/* catalog_filter value for the "DLC i inne" tab: every type except games. */
#define UI_FILTER_NOT_GAMES (-2)
/* WP-J2 */
#define UI_PREFS_FILE "ui-prefs.bin"
#define UI_PREFS_MAGIC "PS5UIPR1"
#define UI_PREFS_FILE_SIZE 24u
/* Runtime .37 (docs/PERF_OVERLAY.md): Ustawienia's frame limit and performance overlay, a file of the same size beside ui-prefs.bin */
#define UI_PREFS_PERF_FILE "ui-perf.bin"
#define UI_PREFS_PERF_MAGIC "PS5UIPF1"
/* 1.4.4 (docs/GAME_PROFILES.md "Wyjście 120 Hz"): Ustawienia's "Wyjście 120 Hz", a third file of that size (1.4.3 never opens it) */
#define UI_PREFS_HZ_FILE "ui-hz.bin"
#define UI_PREFS_HZ_MAGIC "PS5UIHZ1"
/* 1.4.5 (docs/LIGHT_BAR.md): app settings newer than 1.4.4 (UiPrefs.ext_flags), a fourth file of that size (1.4.4 never opens it) */
#define UI_PREFS_EXT_FILE "ui-ext.bin"
#define UI_PREFS_EXT_MAGIC "PS5UIEX1"
/* ops.perf's value: UI_FPS_LIMIT_* | UI_HUD_* << 4 | hud_small << 8 | switch_keys (GAME_SWITCH_PRESET_*) << 9 | refresh_120 << 11 | HUD XL << 12 */
#define UI_PERF_PACK(fps_limit, corner, small) ((unsigned)(fps_limit) | (unsigned)(corner) << 4 | (unsigned)(small) << 8)
#define UI_PERF_PACK_KEYS(fps_limit, corner, small, keys) (UI_PERF_PACK(fps_limit, corner, small) | (unsigned)(keys) << 9)
#define UI_PERF_PACK_ALL(fps_limit, corner, small, keys, hz) (UI_PERF_PACK_KEYS(fps_limit, corner, small, keys) | (unsigned)((hz) ? 1u : 0u) << 11)
/* Ustawienia's UiPrefs packed for ops.perf (out-of-range values as their defaults) */
#define UI_PERF_PACK_PREFS(p) (UI_PERF_PACK_ALL((p)->fps_limit < UI_FPS_LIMIT_PREF_COUNT ? (p)->fps_limit : 0, (p)->hud_corner < UI_HUD_PREF_COUNT ? (p)->hud_corner : 0, \
                                               (p)->hud_small ? 1 : 0, (p)->switch_keys < UI_SWITCH_KEYS_COUNT ? (p)->switch_keys : 0, (p)->refresh_120) | ((p)->ext_flags & UI_EXT_HUD_XL ? 1u << 12 : 0u))
#define UI_LAUNCH_CLOSE_WAIT_MS 20000u   /* RUNTIME_LAUNCH_CLOSE_WAIT_MS: still running after this = did not start */
#define UI_LAN_WEB_STOP_WAIT_MS 10000u  /* fail the launch if the LAN writer has not acknowledged stop */
#define UI_CLOUD_START_WAIT_MS 10000u    /* Cloud sync busy (another sync) for longer: the Cloud step fails */
#define UI_AFTER_CLOUD_RETRY_MS 2000u    /* after a session: retry starting the upload (sign-in pending) */
#define UI_AFTER_CLOUD_GIVE_UP_MS 120000u
#define UI_PENDING_CLOUD_DELAY_MS 5000u  /* between automatic retries of pending uploads (one game at a time) */
#define UI_PENDING_CLOUD_MAX 32u         /* DOWNLOAD_CLOUD_PENDING_MAX */
#define UI_SGDB_KEY_MAX UI_SGDB_KEY_MAX_CHARS  /* SGDB_KEY_MAX: SteamGridDB key characters */
#define UI_SGDB_KEY_MIN UI_SGDB_KEY_MIN_CHARS
/* wave 4 */
#define UI_SIZE_TIMEOUT_MS 20000u        /* install size query without an answer: "Rozmiar nieznany" */
#define UI_CLEANUP_RETRY_MS 1000u        /* start-up upkeep waits for the install table */
/* 2026-10-28 */
#define UI_PREFETCH_MAX 64u              /* NETWORK_PREFETCH_MAX: covers handed to the parallel fetchers */

/* Outcome of the last game session (runtime_launch_recover), for the result screen. */
typedef struct {
    uint32_t appid;
    uint8_t outcome;                    /* UI_OUTCOME_* */
    uint64_t started_at, ended_at;      /* UTC seconds, 0 unknown */
    uint8_t cloud_off;                  /* filled by the bridge: the game's profile turns cloud sync off */
    uint8_t cloud_on;                   /* filled by the bridge: the game's profile turns it on (over Ustawienia's default) */
    uint8_t console_model;              /* SESSION_STATE_MODEL_* if known */
    uint8_t memory_offer;               /* 1.4.5: 1 = ask about the memory fix (game_launch_memory_offer) */
    uint8_t session_changes;            /* SESSION_CHANGE_* saved by game_launch_finish */
    uint8_t continuation;               /* intermediate launcher exit, launch_auto will resume the game */
    uint8_t online_start_stage;       /* validated or inferred title startup stage, separate from host codes */
    uint8_t online_failure,playing_blocked;
    uint8_t launcher_exit;              /* Wine ended the launcher after the hand-off */
    uint8_t content;                    /* runtime reported a presented frame or completed loading */
} UiLaunchReport;

/* Launch preparation progress (integration, game_launch.c through ui_bridge_net.c). */
typedef struct {
    uint8_t stage;                      /* UI_LAUNCH_STAGE_* running (or failed), 0 none */
    uint64_t done, total;               /* bytes of the stage, total 0 = no bar */
    char reason[UI_LAUNCH_REASON];      /* deprecated: built-in Polish detail of the last failure, "" none */
    uint8_t note;                       /* UI_LAUNCH_NOTE_* of the last successful preflight/start */
    I18nCode reason_code;               /* the detail of the last failure as key + parameters, id 0 = none */
    uint8_t online_stage;
} UiLaunchProgress;

/* Night 2026-11-15 L3 "Moje presety": one command for UiBridgeOps.preset_run (UI_PRESET_CMD_*) and its outcome. */
typedef struct {
    int command;                          /* UI_PRESET_CMD_* */
    uint32_t appid, preset, target;       /* game; preset id; drive (STORAGE_ID_*) of an export / import */
    char name[UI_PRESET_NAME_BYTES];      /* SAVE / RENAME */
    char path[UI_PRESET_PATH_BYTES];      /* IMPORT: the scanned file */
} UiPresetJob;
typedef struct {
    int rc, error;                        /* 0 / -1 + errno (EEXIST name taken, ENOSPC full, EINVAL/ENOTSUP damaged file, ...) */
    uint32_t preset;                      /* SAVE / IMPORT: the new preset's id */
    unsigned followers, failed;           /* APPLY / UPDATE: games written / not written */
    uint8_t game_changed, import_kind, import_other, reserved; /* the game's stored profile changed; IMPORT: UI_PRESET_FILE_*, other game */
} UiPresetReport;
/* Game profile fields the UI shows (game_profile.h codes). */
typedef struct {
    uint32_t appid;
    uint8_t compat, drm, input_mode, valid; /* valid 0: no profile yet (defaults) */
    uint8_t input_default;                  /* default pad (game_profile_input_default): the per-game default */
    uint8_t dualsense_native;               /* game_profile_dualsense_native: the default pad is DualSense with the runtime capability */
    uint8_t input_chosen;                   /* GAME_OVERRIDE_INPUT: the player chose the controls */
    uint64_t last_played;                   /* UTC seconds, 0 never */
    uint8_t cloud_off;                      /* GameProfile.cloud_off: cloud synchronisation off (the game's choice) */
    uint8_t cloud_on;                       /* GameProfile.cloud_on: on (the game's choice); both 0 = Ustawienia's default */
    /* Night 2026-11-15 P1 (docs/SESSION_REASON.md): reason of the last session (game_launch_last_session), code 0 = none */
    uint8_t last_code;                      /* SESSION_REASON_* */
    uint16_t last_vc;                       /* MISSING_MFC: Visual C++ first year */
    uint32_t last_seconds;                  /* GUARD_NO_FRAME: the limit */
    uint64_t last_offset;                   /* CRASH_AT: offset in the module */
    char last_name[SESSION_REASON_NAME];    /* DLL / program / module base name (log text: untrusted, never logged) */
    IssueReportProfile report_profile;
    uint8_t attention;                     /* UI_CHECK_* from the profile worker */
} UiProfileSummary;

typedef struct {
    void *context;
    /* ---- UI thread, non-blocking ---- */
    /* Selects the type filter of the shared catalog (-1 all, 0..5 app_type,
     * UI_FILTER_NOT_GAMES). 0 ok, -1 catalog not ready. */
    int (*catalog_filter)(void *context, int filter);
    /* Optional (item 66): provider selection of the catalog (bit = PROVIDER_*, LIBRARY_PROVIDERS_ALL every
     * platform), set with the filter. 0 ok, -1 not ready. NULL together with catalog_select: no platform tabs. */
    int (*catalog_providers)(void *context, unsigned providers);
    /* Optional (O14): filter and provider selection in one call, one recompute of the selection when both change (a
     * tab change); used instead of the two above when set. 0 ok, -1 not ready. */
    int (*catalog_select)(void *context, int filter, unsigned providers);
    /* Rows [first, first+count) of the current selection (query, filter,
     * sort): number of rows copied, *total = matches; -1 when not ready. */
    int (*catalog_window)(void *context, uint32_t first, uint32_t count, ContractApp *out, uint32_t *total);
    /* Position of appid in the current selection, -1 when absent/unknown. */
    int (*catalog_find)(void *context, uint32_t appid);
    /* Record of an owned app by AppID (any filter). 0 found, 1 absent. */
    int (*catalog_lookup)(void *context, uint32_t appid, ContractApp *out);
    /* Existing cover API (network_cover_update / network_cover_view). */
    void (*cover_request)(void *context, const NetworkStatus *account, uint32_t appid);
    void (*cover_view)(void *context, CoverView *view);
    /* Download manager state: downloads_feature, downloads[], download_count,
     * and per-game install overlays come from here. */
    void (*downloads)(void *context, UiModel *model);
    void (*updates)(void *context, GameUpdates *out);
    void (*cdn)(void *context, unsigned provider, CdnView *out);
    /* UI-thread activity from the latest service snapshot, including work outside the current view. */
    int (*background_busy)(void *context);
    /* Availability of install/launch/manage/cloud/tile actions (UI_FEATURE_*). */
    void (*features)(void *context, UiModel *model);
    /* Executes an intent that needs a service (install, play, pause...).
     * name: display name of the game ("" unknown). 0 accepted, -1 with
     * errno (ENOSYS not integrated yet, EEXIST/EBUSY another operation,
     * ENODEV target missing, ENOSPC no space/queue full). */
    int (*action)(void *context, const UiIntent *intent, const char *name);
    /* Service data of the game on screen (sizes, update state, install
     * record of the download manager); may start asynchronous queries. */
    void (*detail)(void *context, uint32_t appid, UiGameDetail *detail);
    /* Preferred install target id from the settings (0 = none). */
    uint32_t (*preferred_target)(void *context);
    /* ---- "ui-io" worker thread, blocking ---- */
    int (*favorites_read)(void *context, const char *name, unsigned char *buffer, size_t capacity, size_t *size);
    int (*favorites_write)(void *context, const char *name, const unsigned char *buffer, size_t size);
    int (*storage_refresh)(void *context, StorageTargetList *list);
    int (*install_scan)(void *context, const StorageTargetList *list, InstallScanEntry *out, unsigned capacity,
                        unsigned *count);
    /* 0 loaded, 1 no profile (out->valid 0), -1 errno. */
    int (*profile_read)(void *context, uint32_t appid, UiProfileSummary *out);
    /* Called by ui_bridge_destroy after the worker stopped (may be NULL). */
    void (*release)(void *context);
    /* ---- WP-J2, UI thread, non-blocking (all optional) ---- */
    /* Steam Cloud status of the download manager (state, decision summary, message). */
    void (*cloud)(void *context, UiCloud *out);
    /* Starts a sync (UI_CLOUD_PHASE_*): 0 started, 1 busy, -1 errno (ENOENT not
     * installed, ENOTCONN signed out, ENOSYS). */
    int (*cloud_sync)(void *context, uint32_t appid, int phase);
    /* Optional: 1 when the account of appid's provider is signed in for network work (download manager's view; used for
     * providers without their own UiModel state, e.g. GOG: the after-session Cloud upload waits for it), else 0. */
    int (*provider_ready)(void *context, uint32_t appid);
    /* Decision for a pending check: UI_CLOUD_KEEP_* / AUTOMATIC, confirm 1 = this account may upload. */
    int (*cloud_resolve)(void *context, int resolution, int confirm_account);
    void (*cloud_dismiss)(void *context);
    /* game_profile_apply_preset (pure). 0 or -1 EINVAL. */
    int (*profile_preset)(void *context, GameProfile *profile, int preset);
    /* ---- WP-J2, "ui-io" worker thread, blocking (all optional) ---- */
    /* game_profile_load: 0 loaded, 1 none yet (defaults in *out), -1 errno (EINVAL corrupt, ENOTSUP newer). */
    int (*profile_load)(void *context, uint32_t appid, GameProfile *out);
    int (*profile_save)(void *context, const GameProfile *profile);
    /* Launch checks (runtime, game files, profile, licence/DRM, prefix): 0 ready,
     * -1 with *error = UI_LAUNCH_E_*. */
    int (*launch_preflight)(void *context, uint32_t appid, int continuation, int *error);
    /* Hands the game to the runtime (runtime_launch_start): 0 accepted (the
     * system closes the app), -1 with *error = UI_LAUNCH_E_*. */
    int (*launch_start)(void *context, uint32_t appid, int *error);
    /* Result of the last session after a return (runtime_launch_recover): 0
     * resolved, 1 nothing pending, -1 errno. Called once at start-up. */
    int (*launch_recover)(void *context, UiLaunchReport *out);
    /* ---- integration: launch pipeline and Home tiles (all optional) ---- */
    /* UI thread: progress of the running launch_preflight/launch_start and the
     * detail line of the last failure. */
    void (*launch_progress)(void *context, UiLaunchProgress *out);
    /* UI thread: asks a running launch_preflight to stop (prefix copy, CM wait);
     * it then returns UI_LAUNCH_E_CANCELLED. */
    void (*launch_cancel)(void *context);
    /* Worker, under the bridge lock, right before a launch job of a live
     * session starts: clears the cancel request of an earlier session (a
     * cancel issued while the job waited in the queue is never cleared: the
     * job is then not run at all). */
    void (*launch_arm)(void *context);
    /* UI thread: AppID of a continuation or a launch requested by the app's arguments (psfwd tile
     * "--launch steam:<appid>"), returned once when it should start (account
     * ready or after a timeout); 0 none. */
    uint32_t (*launch_auto)(void *context, const NetworkStatus *network, uint64_t now_ms);
    /* Worker: creates/updates the Home tile of appid. cover: COVER_WIDTH x
     * COVER_HEIGHT 0x00RRGGBB pixels or NULL. user 1: the player chose "Utwórz kafelek" (clears a
     * "Usuń kafelek" opt-out), 0: "tile after install" (refused with ECANCELED while opted out,
     * docs/GAME_TILES.md). 0 created and registered, 1 created (ShadowMountPlus registration
     * pending), -1 errno (EACCES no /data, ECANCELED opted out). */
    int (*tile_create)(void *context, uint32_t appid, const char *name, const uint32_t *cover, int user);
    /* UI thread: AppID whose install just finished (each once) for the
     * "tile after install" preference; 0 none. */
    uint32_t (*tile_wanted)(void *context);
    /* ---- wave 4 (all optional) ---- */
    /* UI thread, non-blocking: the download manager's install table
     * (download_install_table). *revision = last seen. 0 copied (*count),
     * 2 unchanged, 1 not ready yet. When present it replaces install_scan
     * (the bridge never scans the drives for installs itself). */
    int (*install_table)(void *context, uint32_t *revision, InstallScanEntry *out, unsigned capacity, unsigned *count);
    /* UI thread: the install manager's last drive snapshot, NULL until the queue is ready. No probe. */
    const StorageTargetList *(*install_targets)(void *context);
    /* UI thread: game language in effect for depots and Steamworks (Steam
     * name, NULL = console language); called after the preferences load and
     * on every change. */
    void (*language)(void *context, const char *language);
    /* UI thread (runtime .37, docs/PERF_OVERLAY.md): Ustawienia's "Limit klatek (domyślny)" and the performance overlay's corner and
     * size for the next launches, packed as UI_PERF_PACK; called after the preferences load and on every change. NULL: none. */
    void (*perf)(void *context, unsigned packed);
    /* Worker, once at start-up: runtime check and profiles.lst upkeep
     * (game_launch_profiles_cleanup). 0 done, 1 not ready yet (retried after
     * UI_CLEANUP_RETRY_MS), -1 failed (not retried). */
    int (*launch_cleanup)(void *context);
    /* ---- wave 4 review fixes (optional) ---- */
    /* Worker: removes the stored profile of a game (damaged or written by a
     * newer version) so the editor starts from the defaults. 0 or -1 errno. */
    int (*profile_reset)(void *context, uint32_t appid);
    /* ---- "Profil gry" (optional) ---- */
    /* Worker: the installed game's .exe files and folders for the pickers (game_launch_list_files).
     * 0 listed, 1 not installed, -1 errno. */
    int (*profile_files)(void *context, uint32_t appid, UiProfileFiles *out);
    /* Pure "Profil gry" change of a GameProfile (game_profile_set_* / reset of the controls; the bridge has no
     * link dependency on game_profile.c, which the non-interactive payload leaves out). change: UI_PCHANGE_*;
     * text NULL = automatic / from Steam / remove; value = arch (EXECUTABLE) or slot (ENV). 0 or -1 EINVAL. */
    int (*profile_change)(void *context, GameProfile *profile, int change, const char *text, uint32_t value);
    /* ---- high-resolution covers (optional; network_large_update / network_large_take) ---- */
    /* UI thread: selects the large cover to fetch (appid 0 = none); debounced, shares the images worker. */
    void (*large_request)(void *context, const NetworkStatus *account, uint32_t appid, int kind);
    /* UI thread: COVER_* of the selected cover; READY hands *pixels (memory_alloc, 0x00RRGGBB) over once. */
    int (*large_take)(void *context, uint32_t appid, int kind, uint32_t **pixels, unsigned *width, unsigned *height);
    /* ---- durable Steam Cloud uploads (optional; download_cloud_pending / download_cloud_pending_add) ---- */
    /* UI thread: games whose upload after a session still waits (signed-in account), count returned. */
    unsigned (*cloud_pending)(void *context, uint32_t *out, unsigned capacity);
    /* Worker: records that the session of appid just ended and its saves wait for the upload. 0 or -1. */
    int (*cloud_pending_add)(void *context, uint32_t appid);
    /* ---- custom covers (optional; network_cover_pick / network_cover_apply, docs/GAME_COVERS.md) ---- */
    /* UI thread: opens (appid) / closes (0) the picker; status; a READY preview (COVER_PIXELS) copied; apply a
     * candidate (index) or UI_COVER_RESTORE (0 queued, -1 errno); state of the last apply + change counter. */
    void (*cover_pick)(void *context, const NetworkStatus *account, uint32_t appid);
    void (*cover_pick_status)(void *context, NetworkPickStatus *out);
    int (*cover_pick_pixels)(void *context, unsigned index, uint32_t *pixels);
    int (*cover_apply)(void *context, const NetworkStatus *account, uint32_t appid, uint32_t index);
    int (*cover_apply_state)(void *context, uint32_t *appid, uint32_t *epoch, uint32_t *changed);
    /* Worker: the SteamGridDB key file (sgdb_key_*): state 0 saved / 1 none / -1 errno; save (key wiped by the
     * caller afterwards) and remove 0 or -1 errno. The key never reaches the model, the logs or diagnostics. */
    int (*sgdb_key_state)(void *context);
    int (*sgdb_key_save)(void *context, const char *key);
    int (*sgdb_key_remove)(void *context);
    /* Optional (2026-10-29, network_cover_pick_query / network_cover_sgdb_auto): "Szukaj inną nazwą…" of the open picker
     * (UI thread, non-blocking: 0, -1 errno) and the setting "Okładki SteamGridDB dla GOG i Epic" (every frame; cheap
     * when unchanged). */
    int (*cover_pick_query)(void *context, uint32_t appid, const char *query);
    void (*cover_sgdb_auto)(void *context, int on);
    /* ---- Epic Games account (optional; epic_account.h through ui_bridge_net.c, docs/EPIC_ACCOUNT.md) ---- */
    /* UI thread, non-blocking: account summary with the QR codes (generated by the op; shown, never logged). */
    void (*epic_status)(void *context, UiEpic *out);
    /* UI thread, non-blocking: UI_EPIC_CMD_* for the account worker; text = the typed authorization code (CODE only, the
     * caller wipes its copy). 0 queued, -1 errno. */
    int (*epic_command)(void *context, int command, const char *text);
    /* ---- GOG account (optional; gog_account.h through ui_bridge_net.c, docs/GOG.md) ---- */
    /* UI thread, non-blocking: account summary with the LAN page and login QR codes (shown, never logged). */
    void (*gog_status)(void *context, UiGog *out);
    /* UI thread, non-blocking: UI_GOG_CMD_*; text = the typed address/code (CODE only, the caller wipes its copy). 0 / -1 errno. */
    int (*gog_command)(void *context, int command, const char *text);
    /* ---- 2026-10-28 (all optional; docs/UI_2.md section 5c) ---- */
    /* UI thread: covers the screens still lack, priority first (network_cover_prefetch: parallel fetchers; count 0 empties
     * the list). Called when the list changes. */
    void (*cover_prefetch)(void *context, const NetworkStatus *account, const uint32_t *appids, unsigned count);
    /* UI thread, non-blocking: "Pobierz wszystkie okładki" (network_cover_fetch_all: 0 started, -1 errno ENOENT no games,
     * EBUSY running, ENOMEM, EAGAIN, ENOSYS), its interruption and progress. */
    int (*cover_fetch_all)(void *context, const NetworkStatus *account);
    void (*cover_fetch_cancel)(void *context);
    void (*cover_fetch_status)(void *context, UiCoverBulk *out);
    /* UI thread, non-blocking: "Wyczyść cache" of every provider (0 queued, -1 errno EBUSY/ENOSYS) and its state
     * (UI_CLEAR_*, the providers' parts together). */
    int (*cache_clear)(void *context);
    int (*cache_clear_state)(void *context);
    /* UI thread, non-blocking: the display record of appid when the library does not list it - the kept title of an
     * installed game of a signed-out platform (network_title_lookup). 0 found, 1 none. */
    int (*title_lookup)(void *context, uint32_t appid, ContractApp *out);
    /* Worker: keeps the titles of the installed games (network_titles_keep) after every install change and every new
     * library of a provider. 0 or -1 errno. */
    int (*titles_keep)(void *context, const uint32_t *appids, unsigned count);
    /* Worker (ShadowMountPlus may answer in up to 5 s): UI_TILE_* of appid's Home tile, -1 errno. */
    int (*tile_status)(void *context, uint32_t appid);
    /* Worker: "Usuń kafelek" (psfwd_tile_remove_user): 0 removed, 1 nothing left to remove, -1 errno (EACCES no /data). */
    int (*tile_remove)(void *context, uint32_t appid);
    /* Worker: the game's languages for "Język gry" (game_launch_languages; blocking, may ask Steam for its appinfo).
     * 0 (out->supported 0 = unknown) or -1 errno. */
    int (*game_languages)(void *context, uint32_t appid, UiGameLanguages *out);
    /* UI thread, non-blocking: a saved "Język gry" changed (download_game_language_changed: update check again). */
    void (*language_changed)(void *context, uint32_t appid);
    /* Local games (docs/LOCAL_GAMES.md; NULL: no "Lokalne" worker). UI thread, non-blocking: the worker's state, and
     * a new scan (LOCAL_CMD_RESCAN). 0 or -1 errno. */
    void (*local_status)(void *context, UiLocal *out);
    int (*local_rescan)(void *context);
    unsigned (*offline_rows)(void *context,OfflineRow *rows,unsigned cap,int *scanning);
    /* "Dostęp przez sieć": UI-thread-only status, start (1) or request stop (0). */
    void (*lan_web_status)(void *context, unsigned theme, UiLanWeb *out);
    int (*lan_web_set)(void *context, int on);
    /* UI thread before queueing runtime handoff. Requests stop and returns 1 while the server is still draining. */
    int (*lan_web_stop_for_launch)(void *context);
    /* Local games, stage 2 and descriptions (docs/LOCAL_GAMES.md section 11, docs/GAME_DESCRIPTIONS.md; NULL: none). UI thread,
     * non-blocking: the search/change state; the player's query and new name (copied). 0 queued or -1 errno. The pick,
     * "Usuń dopasowanie", closing the results and the copy/move/removal go through action (UI_INTENT_META_*, LOCAL_*); the
     * description of the game on screen comes with detail. */
    void (*meta_status)(void *context, UiMetaSearch *out);
    int (*meta_search)(void *context, uint32_t appid, const char *query);
    int (*meta_rename)(void *context, uint32_t appid, const char *name);
    /* "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md; all three or none: no row). UI thread, non-blocking:
     * start the scan (data of games no longer installed: count, size) / the removal of what the last scan found (checked
     * again first: a game installed or queued meanwhile stays). 0 started, -1 errno (EBUSY running, ENOENT nothing found).
     * The state (UI_DATA_*, counts and sizes) is copied without IO. */
    int (*data_scan)(void *context);
    int (*data_clean)(void *context);
    void (*data_status)(void *context, UiDataClean *out);
    /* Night 2026-11-15 P3 "Resetuj Windows…" (docs/WINDOWS_RESET.md; NULL: no row). Worker thread, blocking (a rename under the
     * launch lock): 0 the next launch rebuilds the prefix, 1 nothing to reset, -1 errno. */
    void (*online_menu)(void *,uint32_t,unsigned,UiOnline *,atomic_int *,atomic_uint *);
    void (*launch_abandon)(void *,uint32_t);
    int (*windows_reset)(void *context, uint32_t appid);
    /* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md; all four or none: no rows). UI thread, non-blocking: ask for the DLC list of
     * an installed Steam game (download_query_dlc: 0 started, 1 busy, -1 errno), copy the last list with the library's names
     * (no IO), turn one DLC on/off (download_set_dlc: queued as an update; 0 or -1 errno) and set "Ścieżka Steam"
     * (download_set_steam_path; 0 or -1 errno). */
    int (*dlc_query)(void *context, uint32_t appid);
    void (*dlc_status)(void *context, UiDlcList *out);
    int (*dlc_set)(void *context, uint32_t appid, uint32_t dlc, int enabled);
    int (*steam_path_set)(void *context, uint32_t appid, int on);
    /* Game version. LIST, PREVIEW (row) and SET (preview token) are all non-blocking. */
    int (*branch_command)(void *context, const UiIntent *in);
    void (*branch_status)(void *context, SteamBranchView *out);
    /* Night 2026-11-15 L3 "Moje presety" (docs/GAME_PRESETS.md). Worker (ui-io), blocking file IO: runs one command
     * (game_preset_run) for job->appid; profile = the editor's copy of that game (SAVE / UPDATE / EXPORT_GAME; NULL: the
     * stored profile). Always fills *out with the presets as stored afterwards (and the scan for SCAN) and *report.
     * 0 or -1 (report->error). Missing: no "Moje presety" row. */
    int (*preset_run)(void *context, const UiPresetJob *job, const GameProfile *profile, UiPresets *out, UiPresetReport *report);
    /* One configuration file command on ui-io. The editor is exclusively owned by this call until it returns. */
    int (*config_run)(void *context, GameConfig *editor, const GameConfigJob *job);
    /* 2026-12-13 Ustawienia "Runtime" / "Aktualizacja aplikacji" (system_update.c through ui_bridge_net.c; both or none: no rows).
     * UI thread, non-blocking: copy the state (no IO) / run a command (UI_SYS_CMD(UI_SYS_CMD_*, channel)): 0 started, -1 errno
     * (EBUSY a job runs, ENOENT nothing to install / no backup, EINVAL). */
    void (*system_status)(void *context, UiSysUpdate *out);
    int (*system_command)(void *context, uint32_t value);
    /* UI thread: install exactly the update the question showed (version string + SHA-256); -1 ESTALE when it changed. */
    int (*system_install)(void *context, const char *version, const char *sha256);
    /* 1.4.5, worker (optional): the result screen's memory fix answer (game_launch_memory_fix): accept 1 Yes, 0 No. 0 or -1 errno. */
    int (*memory_fix)(void *context, uint32_t appid, int accept);
    /* 1.4.5 (docs/GAME_PAD.md "Light bar w kolorze okładki", optional): UI thread, non-blocking - the colour (0x00RRGGBB, or
     * GAME_COVER_LIGHT_NONE) the menu's light bar computed for the cover of appid (0: none), for the next launches; called by
     * ui_bridge_cover_light on a change only. */
    void (*cover_light)(void *context, uint32_t appid, uint32_t rgb);
} UiBridgeOps;

typedef struct UiBridge UiBridge;

/* NULL with errno (ENOMEM, EINVAL for missing mandatory ops, or the
 * pthread error). Only catalog_window and cover_* are mandatory. */
UiBridge *ui_bridge_create(const UiBridgeOps *ops);
/* Stops the worker (waits for an in-flight write) and frees everything. */
void ui_bridge_destroy(UiBridge *bridge);
/* Once per frame: account/library state, worker results, current window,
 * details, downloads, notices. now_ms: monotonic clock. */
void ui_bridge_sync(UiBridge *bridge, const NetworkStatus *network, const UiViewRequest *request, uint64_t now_ms);
/* PEERS O7: UI_SYNC_IDLE begins each poll and checks for dirty inputs, activity and deadlines.
 * UI_SYNC_ACT ensures a sync before input. UI_SYNC_DRAW ensures a sync before drawing, repeating
 * it only if the request, network/i18n state or bridge inputs changed since the iteration's sync. */
enum { UI_SYNC_IDLE = 0, UI_SYNC_ACT = 1, UI_SYNC_DRAW = 2 };
int ui_bridge_sync_due(UiBridge *bridge, const NetworkStatus *network, const UiViewRequest *request, uint64_t now_ms, int act);
/* A UI 2.0 frame containing the current notice reached the display. */
void ui_bridge_frame_presented(UiBridge *bridge);
const UiModel *ui_bridge_model(const UiBridge *bridge);
/* Executes an intent: 0 done/accepted, 1 refused (notice set), -1 EINVAL. */
int ui_bridge_intent(UiBridge *bridge, const UiIntent *intent, uint64_t now_ms);
/* "Profil gry" text field (AppActions.text_field): UI_PTEXT_ARGUMENTS or UI_PTEXT_ENV + slot ("" removes the
 * variable). Checked against the runtime's rules again: 0 applied, 1 refused (notice), -1 EINVAL. */
int ui_bridge_profile_text(UiBridge *bridge, uint32_t appid, unsigned field, const char *text, uint64_t now_ms);
/* 1 when key could be a SteamGridDB API key (as sgdb_key_valid; the bridge has no link dependency on it). */
int ui_sgdb_key_valid(const char *key);
/* Shows a notice (UI_NOTICE_*) for UI_NOTICE_MS. */
void ui_bridge_notice(UiBridge *bridge, int notice, uint64_t now_ms);
/* Renderer in use (UI_BACKEND_*, -1 unknown) and whether the build has Vulkan (settings screen). */
void ui_bridge_set_renderer(UiBridge *bridge, int backend, int gpu_build);
/* Library index helpers for app_shell (current tab, query and sort). */
int ui_bridge_find(UiBridge *bridge, uint32_t appid);
/* The library order or selection changed outside an intent (sort): until the
 * next ui_bridge_sync rebuilds the list, ui_bridge_find answers -1. */
void ui_bridge_view_changed(UiBridge *bridge);
/* L2/R2: start of the next/previous first-letter group when sorted by name,
 * otherwise +-page entries. direction -1/+1. Returns the new index. */
uint32_t ui_bridge_jump(UiBridge *bridge, uint32_t from, int direction, uint32_t page);
/* First letter of a name as shown by the jump overlay ('A'..'Z', '#'). */
uint32_t ui_bridge_letter(const char *name);

/* Covers: priority list of wanted AppIDs for this frame (focused first). */
void ui_bridge_covers(UiBridge *bridge, const NetworkStatus *network, const uint32_t *appids, unsigned count,
                      uint64_t now_ms);
/* COVER_NONE/LOADING/READY/UNAVAILABLE for appid; *texture set when READY. */
int ui_bridge_cover(const UiBridge *bridge, uint32_t appid, uint32_t *texture);
/* 1.4.5, UI thread: the focused game's cover colour as the menu's light bar shows it (pad_lightbar.c), or appid 0 / rgb
 * GAME_COVER_LIGHT_NONE (Ustawienia's "Podświetlenie pada" off, a grey cover); a game started next gets it as its light bar
 * when its profile says "Jak konsola" (game_launch). Forwarded to ops.cover_light only when it changed. */
void ui_bridge_cover_light(UiBridge *bridge, uint32_t appid, uint32_t rgb);
/* DrawCpuTextureLookup over the cover slots (context = bridge). */
int ui_bridge_texture(void *bridge, uint32_t texture, DlTexture *out);
/* Caps the cover slots (e.g. while downloads need memory); 0..UI_COVER_SLOTS. */
void ui_bridge_cover_limit(UiBridge *bridge, unsigned slots);
/* Thumbnail slots for the managed budget in force: memory_share(32 x 194 400 B, 2, 7, UI_COVER_BYTES_MAX)
 * / 194 400 B, clamped to UI_COVER_SLOTS_MIN..UI_COVER_SLOTS (the default slot limit of a new bridge). */
unsigned ui_bridge_cover_slots(void);
/* High-resolution covers wanted this frame (ui_view_large_covers, priority first). Thumbnails still being
 * fetched go first (the images worker has one job slot), so the grid never waits for a large cover. */
void ui_bridge_large_covers(UiBridge *bridge, const NetworkStatus *network, const UiLargeWant *wants, unsigned count, uint64_t now_ms);
/* COVER_NONE/LOADING/READY/UNAVAILABLE of a large cover; *texture set when READY (ui_bridge_texture knows it). */
int ui_bridge_large_cover(const UiBridge *bridge, uint32_t appid, int kind, uint32_t *texture);
typedef struct { uint32_t slots_used, slots_limit, fetched, unavailable, evictions, switches; size_t bytes;
                 uint32_t large_used, large_fetched, large_unavailable, large_evictions; size_t large_bytes; } UiCoverStats;
void ui_bridge_cover_stats(const UiBridge *bridge, UiCoverStats *out);

/* Favourites file codec (pure; also used by tests). Entries are sorted by
 * AppID, unique, names valid UTF-8 without NUL (<= 256 bytes). */
typedef struct { uint32_t appid; char name[UI_NAME_BYTES]; } UiFavorite;
int ui_favorites_encode(const UiFavorite *entries, uint32_t count, unsigned char *out, size_t capacity, size_t *size);
/* 0 ok, -1 errno EINVAL (corrupt) / ENOTSUP (newer version). */
int ui_favorites_decode(const unsigned char *data, size_t size, UiFavorite *entries, uint32_t capacity, uint32_t *count);
/* "favorites-<16 hex>.bin" for a SteamID (FNV-1a 64 of the decimal text). */
int ui_favorites_name(const char *steam_id, char out[40]);
/* UI preferences file (24 bytes): "PS5UIPR1", u32 version @8, u32
 * default_target @12, u8 renderer @16, u8 tiles @17, u8 language @18 (version
 * 2; 0 in version 1), u8 @19 (0 before version 3; v3: sync_start 0/1; v4: bit 0
 * sync_start, bit 1 sgdb_covers; v5: bit 2 show_dlc_tab; v6: bit 3 sounds_off; v7: bit 4, the test channel of 1.4.0-1.4.7, ignored), u32 CRC-32 of bytes 0..19
 * @20 (little endian). encode writes the lowest version holding the values (older builds
 * keep reading the file): 1, 2 with a language, 3 with sync_start, 4 with sgdb_covers, 5 with show_dlc_tab, 6 with sounds_off.
 * decode: 0 ok, -1
 * errno EINVAL (corrupt, out-of-range values) / ENOTSUP (newer version).
 * state is not stored. */
int ui_prefs_encode(const UiPrefs *prefs, unsigned char out[UI_PREFS_FILE_SIZE]);
int ui_prefs_decode(const unsigned char *data, size_t size, UiPrefs *prefs);
/* ui-perf.bin (runtime .37): fps_limit, hud_corner, hud_small only; decode sets only those (0, or -1 with errno and prefs unchanged). */
int ui_prefs_perf_encode(const UiPrefs *prefs, unsigned char out[UI_PREFS_FILE_SIZE]);
int ui_prefs_perf_decode(const unsigned char *data, size_t size, UiPrefs *prefs);
/* ui-hz.bin: sets only refresh_120; -1 EINVAL corrupt / ENOTSUP newer (the caller keeps off). */
int ui_prefs_hz_encode(const UiPrefs *prefs, unsigned char out[UI_PREFS_FILE_SIZE]);
int ui_prefs_hz_decode(const unsigned char *data, size_t size, UiPrefs *prefs);
/* ui-ext.bin: sets only ext_flags (every bit as read); -1 EINVAL corrupt / ENOTSUP newer (the caller keeps the defaults). */
int ui_prefs_ext_encode(const UiPrefs *prefs, unsigned char out[UI_PREFS_FILE_SIZE]);
int ui_prefs_ext_decode(const unsigned char *data, size_t size, UiPrefs *prefs);

/* Console operations (ui_bridge_net.c, interactive builds). images and
 * downloads may be NULL (covers unavailable / install actions disabled).
 * Sets the RAM cover cache of images to UI_NET_IMAGE_SLOTS (the bridge
 * keeps its own decoded copies). */
#define UI_NET_IMAGE_SLOTS 16u
struct DownloadManager;
UiBridge *ui_bridge_net_create(NetworkClient *network, NetworkClient *images, struct DownloadManager *downloads);
/* Start-up, before ui_render_create (blocking file read in the private
 * root): 0 read, 1 absent/unreadable (defaults in *out), -1 EINVAL. */
int ui_bridge_net_prefs_load(UiPrefs *out);
/* Return arguments of the patched runtime ("from=prospero-win session=<uuid>
 * exit=<n>", runtime_launch_parse_return in main.c) for the result screen;
 * call before ui_bridge_net_create. Without it the newest pending journal
 * entry is used. */
void ui_bridge_net_set_return(int from_runtime, const char *session, int has_exit, int exit_code);
/* Launch requested by the app's own arguments ("--launch steam:<appid>
 * [--exit-after-game]", runtime_launch_parse_app_args in main.c): the bridge
 * starts it once the account is ready; exit_after_game launches with
 * origin TILE (the runtime returns to Home). Call before ui_bridge_net_create. */
void ui_bridge_net_set_launch(uint32_t appid, int exit_after_game);
/* Epic Games account of the app (epic_account.h; NULL = none: "Konto Epic Games" unavailable). Call before
 * ui_bridge_net_create; the account outlives the bridge. */
struct EpicAccount;
void ui_bridge_net_set_epic(struct EpicAccount *epic);
/* GOG account of the app (gog_account.h; NULL = none: "Konto GOG" unavailable). Call before ui_bridge_net_create; the
 * account outlives the bridge. */
struct GogAccount;
void ui_bridge_net_set_gog(struct GogAccount *gog);
/* "Lokalne" worker of the app (docs/LOCAL_GAMES.md; set once before the bridge exists, NULL none). */
struct LocalLibrary;
void ui_bridge_net_set_local(struct LocalLibrary *local);
/* "Dane gier" worker (game_meta.h; descriptions, "Wyszukaj dane gry…"; set once before the bridge exists, NULL none). */
struct GameMeta;
void ui_bridge_net_set_meta(struct GameMeta *meta);
/* Ustawienia "Runtime" / "Aktualizacja aplikacji" (system_update.c; set once before the bridge exists, NULL none: no rows).
 * The bridge never links system_update.c itself (host tests of the glue run without it). */
typedef struct {
    void (*status)(UiSysUpdate *out);
    int (*command)(uint32_t value);
    int (*install)(const char *version, const char *sha256);
    void (*stop)(void);       /* bridge release: cancel and join the job (bounded, system_update.h) */
} UiSystemService;
void ui_bridge_net_set_system(const UiSystemService *service);
#ifdef UI_BRIDGE_NET_TEST
/* which: 0 launch_preflight, 1 launch_start (with a fresh NetOps over the test download manager). */
int ui_bridge_net_test_launch(int which, uint32_t appid, int *error);
unsigned ui_bridge_net_test_attention(uint32_t appid);
/* launch_auto (Home tile) of appid with a fresh NetOps over local (may be NULL), first asked at now: the id or 0 (waits). */
uint32_t ui_bridge_net_test_auto(struct LocalLibrary *local, uint32_t appid, const NetworkStatus *n, uint64_t now);
#endif
#endif
