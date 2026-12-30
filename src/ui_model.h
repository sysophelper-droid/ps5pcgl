/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_MODEL_H
#define PS5PCGL_UI_MODEL_H
#include <stdint.h>
#include "game_updates.h"
#include "steam_appinfo.h"
#include "ui_theme.h"
#include "ui_online.h"
#include "library_search.h"
#include "storage_targets.h"
#include "game_id.h"
#include "game_config.h"
#include "qr_code.h"
#include "issue_report.h"
#include "i18n.h"
#include "i18n_code.h"
#include "offline_install.h"
/* Data the UI 2.0 screens draw (docs/UI_2.md section 4). Plain old data,
 * filled on the UI thread by ui_bridge from NetworkClient, the download
 * manager, game profiles, storage targets and the runtime; screens and
 * app_shell only read it. Names are untrusted UTF-8 (never logged). Missing
 * data is explicit (UI_UNKNOWN / has_* flags), never zero. */

#define UI_NAME_BYTES 257u
#define UI_WINDOW_MAX 96u      /* library entries per window (visible rows + a page before and after) */
#define UI_CAROUSEL_MAX 12u
#define UI_DOWNLOAD_MAX 32u     /* the whole download queue (DOWNLOAD_QUEUE_MAX) */
#define UI_TARGET_MAX STORAGE_TARGET_MAX
#define UI_LIST_MAX 16u        /* rows of a generated menu (context, actions) */
#define UI_UNKNOWN UINT32_MAX
#define UI_PROGRESS_UNKNOWN 255u
#define UI_DESC_BYTES 1024u    /* STEAM_STORE_DESCRIPTION_MAX: a short description incl. NUL */
#define UI_DESC_FULL_BYTES 16384u /* GAME_META_FULL_MAX: a full description incl. NUL (the details tab "Opis") */
#define UI_META_RESULTS 10u    /* STEAM_STORE_RESULTS_MAX */
#define UI_META_QUERY_BYTES 129u /* GAME_META_QUERY_MAX + 1 */

/* Library tabs (L1/R1). Platform tabs (item 66: games of one provider, UI_TAB_STEAM + PROVIDER_*) come after
 * "Ulubione" on screen (ui_tab_order) and are shown only when the library holds entries of two or more platforms
 * (ui_tab_visible): with one platform such a tab would repeat "Wszystkie". "DLC i inne" only with the setting on. */
enum { UI_TAB_ALL, UI_TAB_INSTALLED, UI_TAB_FAVORITES, UI_TAB_OTHER, UI_TAB_STEAM, UI_TAB_EPIC, UI_TAB_GOG, UI_TAB_LOCAL,
       UI_TAB_ATTENTION, UI_TAB_COUNT };
#define UI_TAB_PLATFORM(tab) ((tab) >= UI_TAB_STEAM && (tab) < UI_TAB_STEAM + PROVIDER_COUNT)
/* Library availability (same meaning as renderer.c LIBRARY_*). */
enum { UI_LIBRARY_SIGNED_OUT, UI_LIBRARY_LOADING, UI_LIBRARY_FAILED, UI_LIBRARY_EMPTY, UI_LIBRARY_READY };
/* Account summary for the top bar. */
enum { UI_ACCOUNT_SIGNED_OUT, UI_ACCOUNT_CONNECTING, UI_ACCOUNT_READY, UI_ACCOUNT_RECONNECTING,
       UI_ACCOUNT_ERROR, UI_ACCOUNT_LOGOUT_PENDING };
/* Install state of one game (union of install_store records and the download queue). */
/* Local phases of a running download entry (verification, commit, copies) shown with their own progress. */
enum { UI_LOCAL_NONE, UI_LOCAL_REUSE, UI_LOCAL_VALIDATE, UI_LOCAL_COMMIT, UI_LOCAL_CHECK, UI_LOCAL_MOVE, UI_LOCAL_COUNT };
enum { UI_INSTALL_NONE, UI_INSTALL_QUEUED, UI_INSTALL_DOWNLOADING, UI_INSTALL_PAUSED, UI_INSTALL_VERIFYING,
       UI_INSTALL_INSTALLED, UI_INSTALL_UPDATE, UI_INSTALL_BROKEN, UI_INSTALL_REMOVING, UI_INSTALL_UNKNOWN,
       UI_INSTALL_STATE_COUNT };
/* Short reason on each card in the conditional library tab. */
enum { UI_CHECK_NONE, UI_CHECK_INSTALL, UI_CHECK_UPDATE, UI_CHECK_VERIFY, UI_CHECK_DAMAGED, UI_CHECK_MISSING,
       UI_CHECK_PROFILE, UI_CHECK_PREFIX, UI_CHECK_COUNT };
/* Carousel source on Start. */
enum { UI_CAROUSEL_NONE, UI_CAROUSEL_RECENT, UI_CAROUSEL_INSTALLED, UI_CAROUSEL_FAVORITES, UI_CAROUSEL_LIBRARY };
/* Runtime (prospero-win) availability. */
enum { UI_RUNTIME_UNKNOWN, UI_RUNTIME_MISSING, UI_RUNTIME_READY, UI_RUNTIME_OUTDATED };
/* Runtime capabilities the UI explains (RUNTIME_CAP_* of runtime_prospero.h). */
#define UI_RUNTIME_CAP_STICK_KEYS (1u << 2)
#define UI_RUNTIME_CAP_DUALSENSE (1u << 3)   /* [input] mode = dualsense: the default pad of games */
#define UI_RUNTIME_CAP_VKD3D (1u << 6)
#define UI_RUNTIME_CAP_DEADZONE (1u << 8)
#define UI_RUNTIME_CAP_WINE_DEBUG (1u << 9)   /* [debug] winedebug: "Log diagnostyczny Wine" reaches the runtime */
#define UI_RUNTIME_CAP_DS_EXTRAS (1u << 12)   /* runtime .5: trigger effects and light bar rows of "Sterowanie" */
#define UI_RUNTIME_CAP_INPUT_SWITCH (1u << 14) /* runtime .5: "Przełączanie w grze" (Create + Triangle) rows */
#define UI_RUNTIME_CAP_MOUSE_WHEEL (1u << 15) /* runtime .6: mouse side buttons and wheel notches on the key picker */
/* Runtime .19 (== RUNTIME_CAP_* bits, docs/RUNTIME_INTEGRATION_19.md): the rows of these settings are shown only for a runtime
 * declaring them (a .18 parser refuses the keys; the app writes them only then). */
#define UI_RUNTIME_CAP_MEMORY_GUARD (1u << 18)   /* "Ochrona pamięci", "Zamknij po braku klatek" */
#define UI_RUNTIME_CAP_AUDIO_SURROUND (1u << 19) /* "Wyjście dźwięku" */
#define UI_RUNTIME_CAP_REFRESH_120 (1u << 20)    /* "Wyjście 120 Hz" */
#define UI_RUNTIME_CAP_PLAYERS4 (1u << 21)       /* "Gracze" (Sterowanie) */
#define UI_RUNTIME_CAP_PAD_PLAYSTATION (1u << 22) /* "PlayStation (DualShock 4)" in the controller modes */
#define UI_RUNTIME_CAP_OVERLAY (1u << 23)        /* "Nakładka w grze (Options + Create)" */
/* Runtime .23 (night 2026-11-16/17, == RUNTIME_CAP_* bits): "Procesy pomocnicze" shown only with child_processes; the WineD3D graphics
 * modes are always offered, with a note when the runtime lacks wine_d3d_config. */
#define UI_RUNTIME_CAP_GAME_LOCALE (1u << 28)
#define UI_RUNTIME_CAP_CHILD_PROCESSES (1u << 29)
#define UI_RUNTIME_CAP_WINE_D3D_CONFIG (1u << 30)
#define UI_RUNTIME_CAP_DXVK3 (1u << 31)          /* "DXVK" (C37: DXVK 3.1.1 per game) shown only with dxvk3 */
/* Runtime .37 (== RUNTIME_CAP_HUD, docs/PERF_OVERLAY.md): "Limit klatek" shown only with hud; "Nakładka wydajności" draws on the cursor
 * plane (every renderer) instead of DXVK's HUD. */
#define UI_RUNTIME_CAP_HUD (1u << 7)
/* Feature availability for actions whose backend is not integrated yet. */
enum { UI_FEATURE_MISSING, UI_FEATURE_READY };
/* Short notices shown in the toast row (fixed Polish texts, ui_notice_text). */
enum { UI_NOTICE_NONE, UI_NOTICE_UNAVAILABLE, UI_NOTICE_FAVORITE_ADDED, UI_NOTICE_FAVORITE_REMOVED,
       UI_NOTICE_FAVORITES_FULL, UI_NOTICE_SAVE_FAILED, UI_NOTICE_QUEUED, UI_NOTICE_NO_TARGET,
       UI_NOTICE_NO_SPACE, UI_NOTICE_FAILED, UI_NOTICE_REFRESHING, UI_NOTICE_STARTED, UI_NOTICE_DLC,
       UI_NOTICE_BUSY, UI_NOTICE_PAUSED, UI_NOTICE_RESUMED, UI_NOTICE_CANCELLED,
       /* WP-J2 */
       UI_NOTICE_PROFILE_SAVED, UI_NOTICE_PROFILE_FAILED, UI_NOTICE_SETTINGS_SAVED, UI_NOTICE_SETTINGS_FAILED,
       UI_NOTICE_RESTART, UI_NOTICE_CLOUD_STARTED, UI_NOTICE_CLOUD_DONE, UI_NOTICE_CLOUD_FAILED, UI_NOTICE_NOT_INSTALLED,
       UI_NOTICE_OFFLINE,
       /* integration: Home tiles (psfwd_tile + ShadowMountPlus) */
       UI_NOTICE_TILE_CREATED, UI_NOTICE_TILE_PENDING, UI_NOTICE_TILE_FAILED, UI_NOTICE_TILE_NO_DATA,
       /* wave 4 review fixes */
       UI_NOTICE_SAME_TARGET, UI_NOTICE_PROFILE_RESET,
       /* "Profil gry" */
       UI_NOTICE_PROFILE_INVALID, UI_NOTICE_FPS_HUD, UI_NOTICE_FILES_MISSING,
       /* custom covers / SteamGridDB key */
       UI_NOTICE_COVER_SAVED, UI_NOTICE_COVER_RESTORED, UI_NOTICE_COVER_FAILED, UI_NOTICE_SGDB_SAVED, UI_NOTICE_SGDB_REMOVED,
       UI_NOTICE_SGDB_FAILED,
       /* Epic games: the same Cloud notices worded for Epic */
       UI_NOTICE_EPIC_CLOUD_STARTED, UI_NOTICE_EPIC_CLOUD_DONE, UI_NOTICE_EPIC_CLOUD_FAILED,
       /* 2026-10-28: Ustawienia "Pobierz wszystkie okładki" / "Wyczyść cache", the sign-in gate of an installed game of a
        * signed-out platform, "Usuń kafelek" (docs/GAME_TILES.md section 2) */
       UI_NOTICE_COVERS_STARTED, UI_NOTICE_COVERS_DONE, UI_NOTICE_COVERS_CANCELLED, UI_NOTICE_COVERS_EMPTY,
       UI_NOTICE_CACHE_CLEARED, UI_NOTICE_CACHE_FAILED, UI_NOTICE_SIGN_IN_STEAM, UI_NOTICE_SIGN_IN_EPIC,
       UI_NOTICE_TILE_REMOVED, UI_NOTICE_TILE_GONE, UI_NOTICE_TILE_REMOVE_FAILED,
       /* local games, stage 2 (docs/LOCAL_GAMES.md section 11): metadata saved / failed, a copy/move/removal queued */
       UI_NOTICE_META_SAVED, UI_NOTICE_META_FAILED, UI_NOTICE_LOCAL_QUEUED,
       /* GOG (docs/GOG.md) */
       UI_NOTICE_SIGN_IN_GOG, UI_NOTICE_GOG_SOON,
       /* GOG games: the same Cloud notices worded for GOG (docs/GOG_CLOUD.md) */
       UI_NOTICE_GOG_CLOUD_STARTED, UI_NOTICE_GOG_CLOUD_DONE, UI_NOTICE_GOG_CLOUD_FAILED,
       /* "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md): done (the toast adds the freed size), failed, nothing found */
       UI_NOTICE_DATA_CLEANED, UI_NOTICE_DATA_FAILED, UI_NOTICE_DATA_EMPTY,
       /* Night 2026-11-15 P3 "Resetuj Windows…" (docs/WINDOWS_RESET.md): prepared for the next launch / no prefix yet / failed */
       UI_NOTICE_WINDOWS_RESET, UI_NOTICE_WINDOWS_RESET_NONE, UI_NOTICE_WINDOWS_RESET_FAILED,
       /* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): a DLC change queued as an update / "Ścieżka Steam" changed (next start) */
       UI_NOTICE_DLC_QUEUED, UI_NOTICE_STEAM_PATH,
       /* Night 2026-11-15 L3 "Moje presety" (docs/GAME_PRESETS.md): saved, used for the game, updated (linked games followed),
        * updated with games that could not be written, renamed, deleted, the game left its preset, file written, file read
        * (preset added / settings of the game applied), the name is taken, 32 presets already, failed, damaged/newer presets file */
       UI_NOTICE_PRESET_SAVED, UI_NOTICE_PRESET_APPLIED, UI_NOTICE_PRESET_UPDATED, UI_NOTICE_PRESET_PARTIAL, UI_NOTICE_PRESET_RENAMED,
       UI_NOTICE_PRESET_DELETED, UI_NOTICE_PRESET_UNLINKED, UI_NOTICE_PRESET_EXPORTED, UI_NOTICE_PRESET_IMPORTED,
       UI_NOTICE_PRESET_IMPORTED_GAME, UI_NOTICE_PRESET_EXISTS, UI_NOTICE_PRESET_FULL, UI_NOTICE_PRESET_FAILED, UI_NOTICE_PRESET_DAMAGED,
       /* 2026-12-13 (system_update.c): a newer app version found at start (see Ustawienia), the runtime download finished / failed,
        * the update check / install / rollback failed (the row says why) */
       UI_NOTICE_UPDATE_AVAILABLE, UI_NOTICE_RUNTIME_INSTALLED, UI_NOTICE_RUNTIME_FAILED, UI_NOTICE_UPDATE_FAILED,
       /* games wait for the restart; the update offered changed under its question (asked again) */
       UI_NOTICE_RESTART_REQUIRED, UI_NOTICE_UPDATE_CHANGED,
       /* 1.4.2: the runtime job finished without needing a restart (only the prefix template was installed) */
       UI_NOTICE_RUNTIME_READY,
       /* 1.4.3 review: ui-perf.bin unreadable - automatic cloud sync of games on Domyślnie paused */
       UI_NOTICE_CLOUD_PREFS_UNREADABLE,
       UI_NOTICE_VALVE_DONE, UI_NOTICE_VALVE_UNSUPPORTED, UI_NOTICE_VALVE_RESTORED, UI_NOTICE_VALVE_LOAD_FAILED, UI_NOTICE_VALVE_INCOMPATIBLE, UI_NOTICE_VALVE_FAILED, UI_NOTICE_VALVE_CURRENT,
       UI_NOTICE_COUNT };
/* Cloud service of a game's provider for labels ("Steam Cloud", Epic / GOG Cloud; catalogue text: UI thread only). */
static inline const char *ui_cloud_name(uint32_t appid){unsigned p=GAME_ID_PROVIDER(appid);
    return i18n_text(p==PROVIDER_EPIC?I18N_BRIDGE_CLOUD_NAME_EPIC:p==PROVIDER_GOG?I18N_BRIDGE_CLOUD_NAME_GOG:I18N_BRIDGE_CLOUD_NAME_STEAM);}
/* UI_NOTICE_CLOUD_STARTED/DONE/FAILED in the wording of appid's provider. */
static inline int ui_cloud_notice(uint32_t appid,int notice){
    int off=notice==UI_NOTICE_CLOUD_STARTED?0:notice==UI_NOTICE_CLOUD_DONE?1:notice==UI_NOTICE_CLOUD_FAILED?2:-1;if(off<0)return notice;
    unsigned p=GAME_ID_PROVIDER(appid);return p==PROVIDER_EPIC?UI_NOTICE_EPIC_CLOUD_STARTED+off:p==PROVIDER_GOG?UI_NOTICE_GOG_CLOUD_STARTED+off:notice;}

typedef struct {
    uint32_t appid, playtime_minutes;
    uint8_t app_type;    /* ContractApp app_type 0..5 */
    uint8_t has_playtime, favorite;
    uint8_t install;     /* UI_INSTALL_* */
    uint8_t progress;    /* 0..100 while downloading, UI_PROGRESS_UNKNOWN otherwise */
    uint8_t family, no_access, attention; /* UI_CHECK_* */
    char name[UI_NAME_BYTES];
} UiGame;

typedef struct {
    uint32_t appid;
    uint8_t state;       /* UI_INSTALL_* */
    uint8_t progress;    /* 0..100, UI_PROGRESS_UNKNOWN */
    uint8_t op;          /* DownloadOp (download_manager.h), 0 unknown */
    uint8_t active;      /* 1: the entry the download thread works on */
    uint8_t local;       /* UI_LOCAL_*: a long local phase - bytes, progress, rate and ETA describe that phase */
    uint8_t stopping;    /* 1 pause / 2 cancel requested, the running job is still stopping */
    uint32_t target_id;  /* STORAGE_ID_* */
    uint64_t bytes_done, bytes_total; /* bytes_total 0 = unknown */
    uint64_t rate;       /* bytes per second, 0 = unknown */
    uint32_t eta_seconds;/* UI_UNKNOWN when unknown */
    uint32_t retry_seconds; /* waiting for an automatic retry, 0 none */
    int error;           /* DownloadError code, 0 none */
    char status[64];     /* operation · state/phase in the app language (made by the bridge on the UI thread at every sync) */
    char hint[192];      /* error text + advice / skipped depots in the app language (as status), "" none */
    char name[UI_NAME_BYTES];
    /* Codes of status/hint (docs/I18N.md): DownloadState, DownloadPhase, DownloadHint of the entry (op and error above);
     * texts: download_*_key / download_error_key_for / download_hint_key_for (appid decides the platform wording). */
    uint8_t dl_state, dl_phase, dl_hint, verify_failed; /* terminal failure during verification */
} UiDownload;

typedef struct {
    uint32_t id;         /* STORAGE_ID_* */
    uint8_t kind, status, fs, is_default;
    uint8_t access_denied; /* permission failure at this mount, distinct from a device error */
    uint64_t free_bytes, total_bytes;
    char label[32];      /* "Pamięć wewnętrzna", "USB 1" (no volume names) */
    uint64_t reserve_bytes;
    uint32_t block_size;
} UiTarget;
static inline uint64_t ui_target_usable(const UiTarget *t){
    return t->free_bytes>t->reserve_bytes?t->free_bytes-t->reserve_bytes:0;
}

typedef struct {
    UiGame game;
    int valid;
    uint32_t target_id;  /* where it is installed, 0 = not installed */
    uint64_t size_on_disk;   /* 0 = unknown */
    uint64_t required_bytes; /* install size estimate, 0 = unknown */
    uint64_t synchronized_at; int has_sync, cached;
    uint8_t compat, drm, input_mode, has_profile; /* game_profile codes; has_profile 0 = defaults */
    uint8_t input_auto;  /* 1: no player's choice of controls (input_mode = the per-game default) */
    uint8_t cloud;       /* 0 unknown, 1 synchronized, 2 conflict, 3 unavailable */
    uint8_t update;      /* 0 unknown, 1 up to date, 2 update available */
    uint8_t size_pending;/* 1: install size query running */
    uint8_t size_unknown;/* 1: no size after UI_SIZE_TIMEOUT_MS ("Rozmiar nieznany") */
    uint64_t last_played;    /* UTC, 0 = never/unknown */
    uint8_t cloud_pending;   /* 1: an upload after a session still waits ("Zapis do chmury oczekuje") */
    uint8_t cloud_off;       /* 1: no cloud sync for this game (its profile's choice, or "Domyślnie" with Ustawienia's default off) */
    uint8_t unsupported;     /* 1 Epic game managed by its publisher's launcher: "Nieobsługiwane: wymaga launchera wydawcy";
                              * 2 GOG game without a Windows version: "Nieobsługiwane: brak wersji dla Windows" */
    uint8_t eos;             /* installed Epic game: 1 needs Epic Online Services (network), 2 EOS Easy Anti-Cheat, 0 none/unknown */
    uint8_t tile;            /* UI_TILE_*: Home tile of the game (psfwd_tile_status on the worker), UNKNOWN when not asked */
    uint8_t tile_busy;       /* a "Utwórz kafelek" / "Usuń kafelek" job of this game runs */
    uint8_t kept_title;      /* the name is the kept title of a signed-out platform (titles.bin), not its library */
    /* Game descriptions (docs/GAME_DESCRIPTIONS.md): UI_DESC_* and the plain text when READY (untrusted, never logged). */
    uint8_t desc_state;
    char description[UI_DESC_BYTES];
    /* 2026-10-30, the details tab "Opis": the full description (UI_DESC_*; READY: plain text, '\n' between lines and paragraphs,
     * "– " list items) and its revision (copied only when it changes; 0 none). */
    uint8_t full_state;
    uint32_t full_revision;
    char full_description[UI_DESC_FULL_BYTES];
    /* Local games (docs/LOCAL_GAMES.md section 11): source of the Steam AppID in effect (UI_LOCAL_MATCH_*), the player's
     * name/"no match" choices and the root of the folder (0 console, 1 USB). */
    uint8_t local_match, local_renamed, local_no_match, local_root;
    uint32_t local_steam_appid;
    uint8_t galaxy;          /* installed GOG game importing the GOG Galaxy SDK (PE_IMPORT_GOG_GALAXY; filled by the GOG install
                              * facts of part B): "Gra korzysta z GOG Galaxy..." (GOG_DESIGN 4.3), 0 none/unknown */
    /* Night 2026-11-15 P1 (docs/SESSION_REASON.md): "Ostatnia sesja: ..." from the profile summary (codes + names, the text is
     * resolved by the screen in the active language); last_code 0 = no line. */
    uint8_t last_code;
    uint16_t last_vc;
    uint32_t last_seconds;
    uint64_t last_offset;
    char last_name[48];
    /* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): installed Steam game's "Ścieżka Steam" (INSTALL_STEAM_PATH_*: 1 on,
     * 0/2 off) from its options.bin. */
    uint8_t steam_path;
    char branch[STEAM_BRANCH_BYTES];
    uint8_t branch_missing;
    uint8_t public_local_title;  /* current name comes from a public match, not a local alias or folder */
    IssueReportProfile report_profile;
} UiGameDetail;
/* L2: DLC of an installed Steam game (DownloadDlcStatus + names from the library; "" = not in the library). */
#define UI_DLC_MAX 38u   /* rows of the "DLC" menu (APP_MENU_MAX - 2) */
enum { UI_DLC_IDLE, UI_DLC_LOADING, UI_DLC_READY, UI_DLC_FAILED };   /* = DL_DLC_* */
#define UI_DLC_ENABLE 0x80000000u   /* UI_INTENT_DLC_SET value: dlc | UI_DLC_ENABLE turns it on, dlc alone off */
typedef struct { uint32_t appid; uint8_t enabled, installed, reserved[2]; uint64_t size; char name[UI_NAME_BYTES]; } UiDlcEntry;
typedef struct {
    uint32_t appid;          /* game of the list (0 none) */
    uint8_t state;           /* UI_DLC_* */
    uint8_t pending;         /* an update of the game waits in the queue: the choices are not applied yet */
    uint8_t cut;             /* more DLC than UI_DLC_MAX rows */
    uint8_t reserved;
    uint32_t count;
    UiDlcEntry entries[UI_DLC_MAX];
} UiDlcList;
/* Night 2026-11-15 L3 "Moje presety" (docs/GAME_PRESETS.md): the presets, the one the game of the menu uses and the exchange
 * files found for "Importuj z pliku…" (sizes = game_preset.h, asserted in ui_bridge_net.c). */
#define UI_PRESET_MAX 32u          /* GAME_PRESET_MAX */
#define UI_PRESET_NAME_BYTES 48u   /* GAME_PRESET_NAME: 1..47 bytes */
#define UI_PRESET_FILES 24u        /* GAME_PRESET_SCAN_MAX */
#define UI_PRESET_PATH_BYTES 96u   /* GAME_PRESET_PATH */
enum { UI_PRESETS_NONE, UI_PRESETS_LOADING, UI_PRESETS_READY, UI_PRESETS_FAILED };
/* Commands of UI_INTENT_PRESET (= GAME_PRESET_CMD_*): LIST (menu opened), APPLY/UPDATE/DELETE/EXPORT_PRESET (index = row of
 * UiPresets.entries), UNLINK, EXPORT_GAME (target = drive), SCAN, IMPORT (index = row of UiPresets.files). SAVE and RENAME
 * carry the typed name through ui_bridge_profile_text (UI_PTEXT_PRESET_NAME, UI_PTEXT_PRESET_RENAME + row). */
enum { UI_PRESET_CMD_LIST = 1, UI_PRESET_CMD_SAVE, UI_PRESET_CMD_APPLY, UI_PRESET_CMD_UNLINK, UI_PRESET_CMD_UPDATE, UI_PRESET_CMD_RENAME,
       UI_PRESET_CMD_DELETE, UI_PRESET_CMD_EXPORT_PRESET, UI_PRESET_CMD_EXPORT_GAME, UI_PRESET_CMD_SCAN, UI_PRESET_CMD_IMPORT,
       UI_PRESET_CMD_COUNT };
#define UI_PRESET_VALUE(cmd, index, target) ((uint32_t)(cmd) | ((uint32_t)(index) & 0xffu) << 8 | ((uint32_t)(target) & 0xffffu) << 16)
enum { UI_PRESET_FILE_PRESET = 1, UI_PRESET_FILE_GAME = 2 };   /* GAME_PRESET_FILE_* */
typedef struct { uint32_t id; uint16_t games; uint8_t reserved[2]; char name[UI_PRESET_NAME_BYTES]; } UiPresetEntry;
typedef struct { char path[UI_PRESET_PATH_BYTES]; char name[UI_PRESET_NAME_BYTES]; uint32_t game, target; uint8_t kind, reserved[3]; } UiPresetFile;
typedef struct {
    uint32_t appid;          /* game of the menus (0 none) */
    uint8_t state;           /* UI_PRESETS_* of the list */
    uint8_t busy;            /* a command runs on the worker */
    uint8_t files_state;     /* UI_PRESETS_* of the last "Importuj z pliku…" scan */
    uint8_t damaged;         /* presets.bin unreadable (damaged / newer version): nothing is changed */
    uint32_t linked;         /* preset id the game uses, 0 none */
    uint32_t count;
    UiPresetEntry entries[UI_PRESET_MAX];
    uint32_t file_count;
    UiPresetFile files[UI_PRESET_FILES];
} UiPresets;
enum { UI_DESC_NONE, UI_DESC_LOADING, UI_DESC_READY, UI_DESC_MISSING, UI_DESC_ERROR };   /* = GAME_META_DESC_* */
enum { UI_LOCAL_MATCH_NONE, UI_LOCAL_MATCH_FILE, UI_LOCAL_MATCH_AUTO, UI_LOCAL_MATCH_MANUAL };   /* = LOCAL_MATCH_* */
/* Home tile of a game (docs/GAME_TILES.md section 2; PSFWD_TILE_* mapped by ui_bridge_net.c). */
enum { UI_TILE_UNKNOWN, UI_TILE_CHECKING, UI_TILE_NONE, UI_TILE_READY, UI_TILE_PENDING, UI_TILE_SILENT, UI_TILE_COLLISION,
       UI_TILE_LEFTOVER, UI_TILE_REMOVED, UI_TILE_COUNT };
/* 1 when "Usuń kafelek" has something to remove (a folder of ours or a registration left behind). */
static inline int ui_tile_present(int tile) { return tile >= UI_TILE_READY && tile <= UI_TILE_LEFTOVER; }
/* "Pobierz wszystkie okładki" (NET_BULK_*) and "Wyczyść cache" (NET_CLEAR_* with EPIC_CLEAR_*). */
enum { UI_BULK_IDLE, UI_BULK_RUNNING, UI_BULK_DONE, UI_BULK_CANCELLED };
typedef struct { uint8_t state, reserved[3]; uint32_t total, done, failed, skipped; } UiCoverBulk;   /* progress (done+failed)/total */
enum { UI_CLEAR_NONE, UI_CLEAR_RUNNING, UI_CLEAR_DONE, UI_CLEAR_FAILED };
/* Ustawienia -> "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md): scan, confirmation ("N gier, X GB"), removal. */
enum { UI_DATA_IDLE, UI_DATA_SCANNING, UI_DATA_READY, UI_DATA_CLEANING, UI_DATA_DONE, UI_DATA_FAILED };
typedef struct {
    uint8_t state;           /* UI_DATA_* */
    uint8_t at_least;        /* the size walk hit its limit: "co najmniej X" */
    uint8_t more;            /* more games than one run takes (the rest: the next run) */
    uint8_t error;           /* FAILED of the scan: 1 install list not ready, 2 too many installs to be sure, 3 other */
    uint32_t games;          /* READY: games found; CLEANING/DONE: games of the run */
    uint32_t done, failed;   /* CLEANING/DONE: games finished / with something left */
    uint64_t bytes;          /* READY: size found */
    uint64_t freed;          /* CLEANING/DONE: bytes removed */
} UiDataClean;
/* Value of UI_INTENT_UNINSTALL / UI_INTENT_LOCAL_DELETE: "Usuń grę i dane" (saves, settings, Wine prefix go too). */
#define UI_REMOVE_PURGE 1u

/* ---- WP-J2: settings preferences, profile editor, Steam Cloud, launch ---- */
/* UI preferences (file ui-prefs.bin in the private root, ui_bridge). */
enum { UI_RENDERER_AUTO, UI_RENDERER_CPU, UI_RENDERER_PREF_COUNT };
enum { UI_TILES_NEVER, UI_TILES_AFTER_INSTALL, UI_TILES_PREF_COUNT };
enum { UI_PREFS_LOADING, UI_PREFS_LOADED, UI_PREFS_READONLY };
/* Game language (depots + Steamworks): 0 = console language, 1..UI_LANGUAGE_CHOICES-1 =
 * steamworks_language_choice() index (stable, stored in ui-prefs.bin). */
#define UI_LANGUAGE_CHOICES 31u
typedef struct {
    uint32_t default_target; /* STORAGE_ID_*, 0 = automatic (most free space) */
    uint8_t renderer;        /* UI_RENDERER_* (applies at the next start) */
    uint8_t tiles;           /* UI_TILES_* */
    uint8_t state;           /* UI_PREFS_* */
    uint8_t language;        /* 0 automatic, else steamworks_language_choice index */
    uint8_t sync_start;      /* 1: "Synchronizuj biblioteki przy starcie" (ui-prefs.bin v3, byte 19; default 0) */
    uint8_t sgdb_covers;     /* 1: "Okładki SteamGridDB dla GOG i Epic" (ui-prefs.bin v4, byte 19 bit 1; default 0) */
    uint8_t show_dlc_tab;    /* 1: "Pokaż zakładkę DLC i inne" (ui-prefs.bin v5, byte 19 bit 2; default 0 = tab hidden) */
    uint8_t sounds_off;      /* 1: "Dźwięki interfejsu" off (ui-prefs.bin v6, byte 19 bit 3; default 0 = sounds on; docs/UI_SOUNDS.md) */
    /* ui-perf.bin beside ui-prefs.bin (runtime .37, docs/PERF_OVERLAY.md; the previous app reads ui-prefs.bin as before) */
    uint8_t fps_limit;       /* "Limit klatek (domyślny)": UI_FPS_LIMIT_* (default off) */
    uint8_t hud_corner;      /* "Nakładka wydajności: róg": UI_HUD_* (default top left) */
    uint8_t hud_small;       /* 1: "Nakładka wydajności: rozmiar" 1x (default 0 = 2x) */
    /* ui-perf.bin v2 (1.4.3 UX round; docs/APP_NAVIGATION.md "Ustawienia"): Domyślne ustawienia gier */
    uint8_t cloud_off;       /* 1: "Zapisy w chmurze" off for every game on its default (default 0 = on; game_profile cloud_off/cloud_on win) */
    uint8_t switch_keys;     /* "Klawisze po Create + trójkąt": GAME_SWITCH_PRESET_* for games on their default (default 0 = from the profile) */
    uint8_t cloud_unknown;   /* 1.4.3 review (not in a file): ui-perf.bin exists but could not be read or decoded - cloud_off is 1 then
                              * (automatic sync paused for games on Domyślnie, "Wstrzymane"), re-read in the background, a choice resolves it */
    uint8_t refresh_120;     /* ui-hz.bin (1.4.4): 1 = "Wyjście 120 Hz" on for every game on its default (default 0 = 60 Hz;
                              * game_profile refresh 120 / OFF wins, game_refresh_effective_120) */
    uint32_t ext_flags;      /* ui-ext.bin (1.4.5): UI_EXT_* bits (default 0); bits this app does not know are kept as read */
} UiPrefs;
#define UI_EXT_LIGHTBAR_OFF 1u   /* "Podświetlenie pada" off (docs/LIGHT_BAR.md; default on) */
#define UI_EXT_HUD_XL 2u   /* larger digits on the 128 px cursor (runtime .40) */
/* ui-ext.bin bits 2..3. An absent file selects Steam and older builds preserve both bits. */
#define UI_EXT_THEME_SHIFT 2u
#define UI_EXT_THEME_MASK (3u << UI_EXT_THEME_SHIFT)
#define UI_EXT_HIDE_FAMILY (1u << 4)
#define UI_EXT_KNOWN (UI_EXT_HIDE_FAMILY | UI_EXT_LIGHTBAR_OFF | UI_EXT_HUD_XL | UI_EXT_THEME_MASK)
_Static_assert(UI_THEME_COUNT == (UI_EXT_THEME_MASK >> UI_EXT_THEME_SHIFT) + 1, "ui-ext theme field");
static inline unsigned ui_prefs_theme(const UiPrefs *p) { return (p->ext_flags & UI_EXT_THEME_MASK) >> UI_EXT_THEME_SHIFT; }
#define UI_SWITCH_KEYS_COUNT 3u   /* GAME_SWITCH_PRESET_PROFILE, ARROWS, WASD */
/* Cloud saves of a game: its mode (GAME_CLOUD_DEFAULT / OFF / ON, game_profile.h) over Ustawienia's default; 1 = no download before
 * the launch and no upload after the session (Steam Cloud, Epic, GOG alike; the manual sync of the details stays). */
static inline int ui_cloud_effective_off(unsigned mode, int default_off) { return mode == 1u ? 1 : mode == 2u ? 0 : default_off != 0; }
enum { UI_FPS_LIMIT_OFF, UI_FPS_LIMIT_30, UI_FPS_LIMIT_40, UI_FPS_LIMIT_60, UI_FPS_LIMIT_PREF_COUNT };
enum { UI_HUD_TOP_LEFT, UI_HUD_TOP_RIGHT, UI_HUD_BOTTOM_LEFT, UI_HUD_BOTTOM_RIGHT, UI_HUD_PREF_COUNT };

/* ---- 2026-12-13: Ustawienia "Runtime" and "Aktualizacja aplikacji" (system_update.c; docs/NIGHT_PLAN_2026-12-13.md row 2) ---- */
/* State of the pinned runtime (runtime_fetch_status) and of the last job. */
enum { UI_RTF_UNKNOWN, UI_RTF_CHECKING, UI_RTF_OK, UI_RTF_MISSING, UI_RTF_CORRUPT, UI_RTF_OTHER, UI_RTF_UNAVAILABLE /* no /data root */,
       UI_RTF_RUNNING /* download / repair */, UI_RTF_FAILED, UI_RTF_CANCELLED };
/* App update: never checked, checking, up to date, update available, check failed, installing, installed, rolling back, rolled
 * back, install / rollback failed, unavailable (no /data root). Installed / rolled back also set UiSysUpdate.restart_pending. */
enum { UI_UPD_IDLE, UI_UPD_CHECKING, UI_UPD_CURRENT, UI_UPD_AVAILABLE, UI_UPD_FAILED, UI_UPD_INSTALLING, UI_UPD_INSTALLED,
       UI_UPD_ROLLING_BACK, UI_UPD_ROLLED_BACK, UI_UPD_JOB_FAILED, UI_UPD_UNAVAILABLE };
/* Error classes shown as short texts (system_update_error_class); the code is shown with OTHER. */
enum { UI_SYSERR_NONE, UI_SYSERR_NETWORK, UI_SYSERR_SPACE, UI_SYSERR_CHECKSUM, UI_SYSERR_LIMIT, UI_SYSERR_CANCELLED,
       UI_SYSERR_BUSY /* another runtime install job runs: "already in progress" */, UI_SYSERR_OTHER };
/* Why the app has to restart before games start again (UiSysUpdate.restart_pending bits): a runtime installed or repaired (the
 * runtime selection runs only at start), the app updated / rolled back (the running program is the old one), an interrupted
 * update swap that could not be finished at start (app_update_resume_on_start failed). */
#define UI_RESTART_RUNTIME 1u
#define UI_RESTART_APP 2u
#define UI_RESTART_RESUME 4u
/* Commands of UI_INTENT_SYSTEM (value) / system_update_command: the start-up check (runtime state, backup, app update; value =
 * channel), "Sprawdź teraz" (value = channel), install (system_update_install with the version and SHA-256 the question showed), roll back, runtime
 * download / full repair, cancel the running job, restart into the app (after the normal teardown), runtime state again. */
enum { UI_SYS_CMD_STARTUP = 1, UI_SYS_CMD_CHECK, UI_SYS_CMD_INSTALL, UI_SYS_CMD_ROLLBACK, UI_SYS_CMD_RUNTIME, UI_SYS_CMD_REPAIR,
       UI_SYS_CMD_CANCEL, UI_SYS_CMD_RESTART, UI_SYS_CMD_RUNTIME_STATUS, UI_SYS_CMD_RUNTIME_AUTO,
       UI_SYS_CMD_VALVE_AUTO, UI_SYS_CMD_VALVE_LOCAL, UI_SYS_CMD_VALVE_CHECK, UI_SYS_CMD_VALVE_TOGGLE,
       UI_SYS_CMD_VALVE_FALLBACK, UI_SYS_CMD_VALVE_INSTALL, UI_SYS_CMD_VALVE_SKIP, UI_SYS_CMD_COUNT };
/* The worker retains the whole descriptor. Decisions identify one immutable
 * offer by its 24-bit generation, never a version typed into a URL. */
#define UI_VALVE_DECISION(cmd,seq) ((uint32_t)(cmd)|((uint32_t)(seq)<<8))
typedef struct {
    uint8_t enabled,off,available,fallback,untested,repair,failed_before;
    uint32_t seq,end_seq,notice;
    uint64_t size,done;
    char installed[24],version[24];
} UiValveUpdate;
/* UI_PTEXT_UPDATE_INSTALL text (the confirmed install, AppActions.text): "<version> <sha256>" of the update the question showed. */
#define UI_SYS_CMD(command, channel) ((uint32_t)(command) | (uint32_t)(channel) << 8)
#define UI_UPD_NOTES_BYTES 1024u   /* release notes shown in the install question (plain text, cut) */
/* Startup result, retained across status polls. The firmware string is the validated BCD projection only. */
typedef struct {
    unsigned stage, key; /* runtime.failed 200..203, zero stage when no access failure was observed */
    int error;
    char firmware[8];
} UiDataAccess;
static inline int ui_data_access_text(const UiDataAccess *a,int lang,char *out,size_t cap)
{
    if(!a->stage){if(out&&cap)out[0]=0;return 0;}
    I18nCode message;
    i18n_code_set(&message,a->key);
    if(a->firmware[0])i18n_code_str(&message,"firmware",a->firmware);
    else i18n_code_key_arg(&message,"firmware",I18N_STATE_STORAGE_FW_UNKNOWN);
    i18n_code_int(&message,"stage",a->stage);
    i18n_code_int(&message,"error",a->error);
    return lang<0?i18n_code_text(&message,out,cap):i18n_code_builtin(lang,&message,out,cap);
}
typedef struct {
    UiDataAccess data_access;
    uint8_t feature;         /* UI_FEATURE_*: the service exists (interactive build) */
    uint8_t busy;            /* a job runs (one at a time: runtime or app) */
    uint8_t job;             /* UI_SYS_CMD_* of the running job, 0 none */
    uint8_t can_cancel;      /* the running job may still be cancelled (before its commit stage, not asked yet) */
    uint8_t cancelling;      /* cancel asked, the job has not ended yet */
    uint8_t restart_pending; /* UI_RESTART_* bits: games refuse to start until the app restarts */
    uint8_t restart_requested; /* "Uruchom ponownie" accepted: the frame loop ends, the teardown runs, then LoadExec */
    uint8_t version_mismatch; /* the version on the disk differs from this program's without a swap of this start: shown
                               * (up_installed), a restart offered, games not blocked (a deploy, an interrupted copy) */
    uint32_t restart_seq;    /* grows when a restart reason is added (the restart question opens once per value) */
    uint32_t cancelled_seq;  /* grows when a job ended cancelled (the only source of the "cancelled" notice) */
    int16_t resume_error;    /* APP_UPDATE_E_* of a failed resume at start / an update that failed after its commit, 0 none */
    /* runtime */
    uint8_t rt_state;        /* UI_RTF_* */
    uint8_t rt_stage;        /* RUNTIME_FETCH_STAGE_* while RUNNING / of a failure */
    uint8_t rt_error_class;  /* UI_SYSERR_* of FAILED */
    uint8_t rt_part;         /* 1.4.3: RUNTIME_FETCH_PART_* the download / extract works on (1 runtime, 2 Windows template), 0 not known */
    int16_t rt_error;        /* RELEASE_FETCH_E_* / RUNTIME_FETCH_E_* of FAILED, 0 none */
    /* 1.4.3 review: how the last runtime download / repair ended, kept apart from rt_state (a later state check rewrites that):
     * the bridge consumes each end by its sequence number, also when it never saw the job RUNNING (a fast failure) */
    uint32_t rt_end_seq;     /* grows when a runtime download / repair job ends (any result) */
    uint8_t rt_end_state;    /* UI_RTF_OK / FAILED / CANCELLED of that job, 0 none yet */
    uint8_t rt_end_class;    /* UI_SYSERR_* of its failure */
    uint8_t rt_end_recover;  /* it failed after its commit point: the restart runs the recovery (UI_RESTART_RUNTIME) */
    uint8_t rt_auto_error;   /* UI_SYSERR_* from the startup preflight (no IO on the UI thread) */
    int16_t rt_end_error;    /* RELEASE_FETCH_E_* / RUNTIME_FETCH_E_* of its failure, 0 none */
    uint64_t rt_done, rt_total;     /* bytes of the running stage (total 0 = unknown) */
    uint64_t rt_zip, rt_unpacked;   /* pinned download size / size after unpacking */
    char rt_version[32];     /* pinned runtime version */
    /* app update */
    uint8_t up_state;        /* UI_UPD_* */
    uint8_t up_stage;        /* APP_UPDATE_STAGE_* while INSTALLING / ROLLING_BACK / of a failure */
    uint8_t up_error_class;  /* UI_SYSERR_* of FAILED / JOB_FAILED */
    int16_t up_error;        /* APP_UPDATE_E_* of FAILED / JOB_FAILED */
    uint16_t up_http;        /* HTTP status of the failure, 0 none */
    uint64_t up_done, up_total;
    char up_version[16];     /* update found ("1.3.1"), "" none */
    char up_sha256[65];      /* its SHA-256 (hex): the install question is bound to version + digest (system_update_install) */
    char up_installed[16];   /* version an install / rollback / start-up swap left on the disk (the restart question), "" none */
    char up_current[16];     /* installed version compared against */
    char up_prev[16];        /* version a rollback leads to, "" no backup */
    uint32_t up_found_seq;   /* grows with every check that found an update */
    UiValveUpdate valve;
    char notes[UI_UPD_NOTES_BYTES]; /* release notes of up_version (untrusted text: shown, never logged) */
} UiSysUpdate;
/* Game starts wait for the jobs and for a restart (a new runtime or app is used only after it; docs/NIGHT_PLAN_2026-12-13.md). */
static inline int ui_system_blocks_launch(const UiSysUpdate *y)
{
    return y->feature == UI_FEATURE_READY && ((y->busy && y->job != UI_SYS_CMD_VALVE_AUTO && y->job != UI_SYS_CMD_VALVE_LOCAL) || y->restart_pending || y->restart_requested);
}

/* Game profile ("Profil gry": NAV_GAME_PROFILE hub, NAV_PICK, NAV_RUNTIME, NAV_TEXT) and its
 * controls editor (NAV_PROFILE): 17 buttons in game_profile order, then the 8 stick
 * directions (left up/down/left/right, right ...). Sizes equal game_profile.h (asserted in ui_bridge.c). */
#define UI_PATH_BYTES 260u     /* GAME_PROFILE_PATH */
#define UI_ARGS_BYTES 512u     /* GAME_PROFILE_ARGUMENTS */
#define UI_ENV_MAX 5u          /* GAME_PROFILE_ENV */
#define UI_ENV_BYTES 144u      /* GAME_PROFILE_ENV_ENTRY */
#define UI_WINE_CHANNELS_BYTES 96u /* GAME_WINE_CHANNELS: "Własne kanały Wine", up to 95 characters [a-z0-9_+-,] */
#define UI_PICK_MAX 31u        /* GAME_LAUNCH_PICK_MAX: .exe files / folders offered */
#define UI_DESKTOP_CHOICES 9u  /* automatic + the sizes of ui_desktop_size */
#define UI_BIND_BUTTONS 17u
#define UI_BIND_STICKS 8u
#define UI_BIND_COUNT (UI_BIND_BUTTONS + UI_BIND_STICKS)
enum { UI_PROFILE_NONE, UI_PROFILE_LOADING, UI_PROFILE_READY, UI_PROFILE_FAILED, UI_PROFILE_SAVING };
typedef struct {
    uint32_t appid;
    uint8_t state;           /* UI_PROFILE_* */
    uint8_t dirty;           /* unsaved edits (saved when the editor closes) */
    uint8_t mode;            /* GAME_INPUT_* */
    uint8_t preset;          /* GAME_PRESET_* (0 custom) */
    uint8_t mouse_stick;     /* GAME_MOUSE_* */
    uint8_t deadzone;        /* stick dead zone percent 0..50 (0 = the game's own) */
    uint8_t existed;         /* a saved profile was loaded (0: defaults) */
    uint8_t graphics;        /* 0 automatic (no override), GAME_GRAPHICS_DXVK..2D chosen by the player */
    uint16_t mouse_speed;    /* px/s */
    uint16_t bindings[UI_BIND_COUNT]; /* GAME_BIND_* values */
    uint8_t detected;        /* a launch check stored its detection */
    uint8_t detected_graphics; /* GAME_GRAPHICS_* of that detection ("Automatycznie (wykryto: ...)") */
    uint8_t ddraw;           /* GAME_DDRAW_* */
    /* "Profil gry" */
    uint8_t input_auto;      /* no player's choice of controls: the mode follows the game (auto_mode) */
    uint8_t auto_mode;       /* GAME_INPUT_* of that default (DualSense only with the runtime capability and native support) */
    uint8_t arch;            /* 32/64 of the executable, 0 unknown */
    uint8_t exe_auto, args_auto, dir_auto; /* 1: value of the last launch check (no player's override) */
    char executable[UI_PATH_BYTES], arguments[UI_ARGS_BYTES], working_dir[UI_PATH_BYTES];
    char detected_executable[UI_PATH_BYTES], detected_arguments[UI_ARGS_BYTES], detected_dir[UI_PATH_BYTES];
    uint16_t desktop_width, desktop_height; /* 0x0 = automatic (1920x1080) */
    uint8_t scaling, view, show_fps, cpu, thread_scheduling, shared_input, fast_clock, env_count;
    char env[UI_ENV_MAX][UI_ENV_BYTES];   /* "NAME=VALUE" */
    uint8_t cloud_off;       /* "Synchronizacja z chmurą": 1 Wyłączona (the game's choice) */
    uint8_t cloud_on;        /* 1 Włączona (the game's choice); both 0 = Domyślnie (UiPrefs.cloud_off) */
    uint8_t steam_mode;      /* "Emulacja Steam": GAME_STEAM_* (0 automatic) */
    uint8_t steam_detected;  /* automatic would use the steamclient (last check: the game verifies steam_api's signature) */
    uint8_t steam_api;       /* last check: the executable imports steam_api(64) or carries Steamworks/SteamStub (a local game
                              * then shows "Emulacja Steam"; 1.4.3, app_shell_game_profile_shown) */
    uint8_t wine_debug;      /* "Log diagnostyczny Wine": GAME_WINE_DEBUG_* (0 off) */
    char wine_channels[UI_WINE_CHANNELS_BYTES]; /* "Własne kanały Wine" ("" none; set, it wins over wine_debug) */
    uint8_t trigger_deadzone; /* L2/R2 dead zone percent 0..50 (0 = the game's own) */
    uint8_t rumble;          /* rumble strength percent 0..100 (100 = the game's own) */
    /* Runtime .5 (record version 9, rows shown only with UI_RUNTIME_CAP_DS_EXTRAS / UI_RUNTIME_CAP_INPUT_SWITCH) */
    uint8_t trigger_rumble, trigger_resistance; /* percent 0..100, 0 = off */
    uint8_t light_bar;       /* GAME_LIGHT_* */
    uint8_t pad_switch;      /* runtime .40, per game, opt in */
    uint8_t input_switch;    /* 0/1 */
    uint8_t switch_preset;   /* GAME_SWITCH_PRESET_* */
    /* Runtime .19 (record version 12, rows shown only with their UI_RUNTIME_CAP_*): players 0/1..4, GAME_AUDIO_*, GAME_REFRESH_*,
     * GAME_OVERLAY_*, GAME_GUARD_*, GAME_NO_FRAME_* */
    uint8_t players, audio, refresh, overlay, guard, no_frame;
    uint8_t children;        /* runtime .23 (record version 13, row only with UI_RUNTIME_CAP_CHILD_PROCESSES): GAME_CHILDREN_* */
    uint8_t dxvk;            /* runtime .23 (record version 14, row only with UI_RUNTIME_CAP_DXVK3): GAME_DXVK_* */
    uint8_t d3dx;            /* 1.2.8 (record version 15): "Natywny D3DX", GAME_D3DX_* */
    uint8_t fps_limit;       /* runtime .37 (profile sidecar <stem>.x.bin, row only with UI_RUNTIME_CAP_HUD): "Limit klatek", GAME_FPS_LIMIT_* */
    uint8_t sud;             /* 1.4.5 (<stem>.d.bin, docs/DENUVO.md): "Denuvo: bezpośrednie wywołania", GAME_SUD_* */
    uint8_t cpu_cores;       /* 1.4.5 (<stem>.d.bin): "Rdzenie CPU", GAME_CPU_CORES_* */
    uint8_t denuvo;          /* 1.4.5: 1 when detection found Denuvo in the program (PE_HINT_DENUVO): the row's note says so */
    /* "Język gry" (docs/GAME_PROFILES.md): the profile's choice (settings index, 0 = Automatycznie: Ustawienia -> Język gier),
     * the game's languages (game_launch_languages on the worker) and what a launch would use (steamworks_language_effective) */
    uint8_t language;        /* 0..UI_LANGUAGE_CHOICES-1 */
    uint8_t windows_language; /* game_windows_language_index, independent of the store */
    uint8_t language_state;  /* UI_GAME_LANG_* of the game's language list */
    uint8_t language_wanted; /* settings index asked for (the choice, else the settings default, else the console's), 0 unknown */
    uint8_t language_effective; /* settings index a launch uses, 0 unknown */
    uint8_t language_reason; /* STEAMWORKS_LANGUAGE_* of language_effective */
    uint8_t language_count;  /* picker rows after "Automatycznie" */
    uint8_t language_choices[UI_LANGUAGE_CHOICES]; /* settings indices (the game's languages, every one when unknown) */
} UiProfileEdit;
enum { UI_GAME_LANG_NONE, UI_GAME_LANG_LOADING, UI_GAME_LANG_READY, UI_GAME_LANG_FAILED };
/* The game's languages (UiBridgeOps.game_languages): supported = steamworks_language_bit mask, 0 unknown. */
typedef struct { uint32_t appid, supported; uint8_t state, source, reserved[2]; } UiGameLanguages;
/* .exe files and folders of the installed game for the pickers (worker, game_launch_list_files). */
enum { UI_FILES_NONE, UI_FILES_LOADING, UI_FILES_READY, UI_FILES_MISSING, UI_FILES_FAILED };
typedef struct { char path[UI_PATH_BYTES]; uint64_t size; uint8_t role, arch, reserved[2]; } UiProfileFile;
typedef struct {
    uint32_t appid;
    uint8_t state;           /* UI_FILES_* (MISSING: not installed) */
    uint8_t reserved[3];
    uint32_t file_count, dir_count, files_total, dirs_total;
    UiProfileFile files[UI_PICK_MAX];          /* role PE_ROLE_*, arch 32/64 (0 unknown) */
    char dirs[UI_PICK_MAX][UI_PATH_BYTES];     /* "" = the game folder */
} UiProfileFiles;

/* Steam Cloud (download manager Cloud hooks). */
enum { UI_CLOUD_IDLE, UI_CLOUD_RUNNING, UI_CLOUD_DECISION, UI_CLOUD_DONE, UI_CLOUD_FAILED };
enum { UI_CLOUD_PHASE_BEFORE = 1, UI_CLOUD_PHASE_AFTER = 2 };   /* DL_CLOUD_BEFORE_LAUNCH / AFTER_SESSION */
enum { UI_CLOUD_CHOICE_NONE, UI_CLOUD_CHOICE_CONFLICT, UI_CLOUD_CHOICE_ACCOUNT };
enum { UI_CLOUD_AUTOMATIC, UI_CLOUD_KEEP_LOCAL, UI_CLOUD_KEEP_CLOUD };       /* STEAM_CLOUD_* resolutions */
typedef struct {
    int state;               /* UI_CLOUD_* */
    uint32_t appid, revision;
    uint8_t phase;           /* UI_CLOUD_PHASE_* */
    uint8_t choice;          /* DECISION: UI_CLOUD_CHOICE_* */
    uint8_t needs_account;   /* uploads wait for this account's confirmation */
    uint8_t first_overwrite; /* uploads would replace Cloud saves this console never uploaded */
    uint32_t local_files, remote_files, conflicts, downloads, uploads;
    uint64_t local_bytes, remote_bytes;
    uint64_t local_latest, remote_latest; /* newest file, UTC seconds; 0 = none/unknown */
    uint64_t done, total;    /* transfer bytes while RUNNING */
    uint32_t pending_remote; /* other devices' pending operations (launch intent) */
    char message[128];       /* deprecated: result/failure sentence, "" none (use message_code) */
    uint8_t offline;         /* FAILED for lack of connection (transport / not signed in): a launch goes on without it */
    I18nCode message_code;   /* message as a catalogue key (download_cloud_message_key), id 0 = none; i18n_code_text */
} UiCloud;

/* Custom cover picker (NAV_COVER, docs/GAME_COVERS.md "Własna okładka"): Steam's library assets of the
 * game and SteamGridDB grids, each with a 180x270 preview texture (ui_bridge_texture). */
#define UI_PICK_COVERS 18u      /* NETWORK_PICK_MAX */
#define UI_SGDB_KEY_MIN_CHARS 16u  /* SteamGridDB API key: 16..64 letters/digits (SGDB_KEY_MIN/MAX) */
#define UI_SGDB_KEY_MAX_CHARS 64u
enum { UI_PICK_NONE, UI_PICK_LISTING, UI_PICK_READY, UI_PICK_FAILED };
enum { UI_SGDB_NO_KEY, UI_SGDB_OK, UI_SGDB_KEY_REFUSED, UI_SGDB_ERROR, UI_SGDB_EMPTY, UI_SGDB_LISTING, UI_SGDB_NO_MATCH, UI_SGDB_RATE };
#define UI_SGDB_TITLE_BYTES 128u   /* NETWORK_SGDB_TITLE */
#define UI_SGDB_QUERY_BYTES 101u   /* NETWORK_SGDB_QUERY: "Szukaj inną nazwą…" */
enum { UI_SGDB_KEY_UNKNOWN, UI_SGDB_KEY_NONE, UI_SGDB_KEY_SAVED, UI_SGDB_KEY_BUSY };
enum { UI_PICK_KIND_STEAM_2X, UI_PICK_KIND_STEAM_1X, UI_PICK_KIND_STEAM_PICS, UI_PICK_KIND_STEAM_HEADER,
       UI_PICK_KIND_STEAM_CAPSULE, UI_PICK_KIND_STEAM_HERO, UI_PICK_KIND_SGDB, UI_PICK_KIND_COUNT };
enum { UI_APPLY_NONE, UI_APPLY_RUNNING, UI_APPLY_DONE, UI_APPLY_FAILED };
typedef struct { uint8_t kind, state, chosen, reserved; uint16_t width, height; uint32_t texture; } UiCoverCandidate;
typedef struct {
    uint32_t appid;          /* game of the open picker, 0 closed */
    uint8_t state;           /* UI_PICK_* */
    uint8_t sgdb;            /* UI_SGDB_* of the SteamGridDB part */
    uint8_t custom;          /* the game has a chosen cover */
    uint8_t apply;           /* UI_APPLY_* of the last choice made here */
    uint32_t count;
    UiCoverCandidate items[UI_PICK_COVERS];
    /* 2026-10-29, SteamGridDB for games outside Steam: the part came from a title search, the SteamGridDB game it matched
     * (shown, never logged), the name typed in "Szukaj inną nazwą…" for this game in this run ("" none) */
    uint8_t sgdb_search, reserved_search[3];
    char sgdb_title[UI_SGDB_TITLE_BYTES];
    char query[UI_SGDB_QUERY_BYTES];
} UiCoverPick;

/* Epic Games account (Ustawienia -> Konto Epic Games, NAV_EPIC; docs/EPIC_ACCOUNT.md): epic_account.c through
 * ui_bridge_net.c. The QR payloads, the user code and the display name are shown on screen, never logged. */
enum { UI_EPIC_CMD_LOGIN = 1, UI_EPIC_CMD_CANCEL, UI_EPIC_CMD_CODE, UI_EPIC_CMD_LOGOUT, UI_EPIC_CMD_SYNC };   /* EPIC_CMD_* */
enum { UI_EPIC_PHASE_IDLE, UI_EPIC_PHASE_RESTORE, UI_EPIC_PHASE_LOGIN, UI_EPIC_PHASE_CODE, UI_EPIC_PHASE_SYNC, UI_EPIC_PHASE_LOGOUT };
enum { UI_EPIC_SYNC_NONE, UI_EPIC_SYNC_LOADING, UI_EPIC_SYNC_READY, UI_EPIC_SYNC_FAILED };
enum { UI_EPIC_ERR_NONE, UI_EPIC_ERR_NETWORK, UI_EPIC_ERR_CERTIFICATE, UI_EPIC_ERR_SERVICE, UI_EPIC_ERR_SESSION, UI_EPIC_ERR_CODE,
       UI_EPIC_ERR_STORAGE, UI_EPIC_ERR_LIBRARY, UI_EPIC_ERR_MEMORY, UI_EPIC_ERR_CORRECTIVE, UI_EPIC_ERR_COUNT };
/* Account states (contract auth_states, PROVIDER_AUTH_*). */
enum { UI_EPIC_SIGNED_OUT, UI_EPIC_WAITING, UI_EPIC_CONNECTING, UI_EPIC_SIGNED_IN, UI_EPIC_DENIED, UI_EPIC_CANCELLED, UI_EPIC_EXPIRED,
       UI_EPIC_RECONNECTING, UI_EPIC_INVALID, UI_EPIC_FAILED };
#define UI_EPIC_NAME_BYTES 129u
#define UI_EPIC_CODE_CHARS 32u   /* authorization code: 32 hexadecimal characters */
typedef struct {
    uint8_t feature;         /* UI_FEATURE_* */
    uint8_t state, phase, error, sync, storage; /* UI_EPIC_* / PROVIDER_STORE_* */
    uint8_t session_ready, reserved; /* live Epic session after login or refresh this run */
    uint64_t expires_at;     /* WAITING: Unix seconds when the device code expires */
    uint64_t synchronized_at;
    uint32_t games, dlc, unsupported, attached;
    uint32_t sync_step, sync_done, sync_total; /* sync LOADING: 1 lista, 2 wersje Windows, 3 katalog (done/total) */
    char user_code[33];      /* WAITING: code typed on epicgames.com/activate */
    char display_name[UI_EPIC_NAME_BYTES];
    SteamQRCode qr;          /* WAITING: device activation page (size 0 = none) */
    SteamQRCode code_qr;     /* fallback: authorization-code login page (size 0 = none) */
} UiEpic;

/* GOG account (Ustawienia -> Konto GOG, NAV_GOG; docs/GOG.md): gog_account.c through ui_bridge_net.c. The LAN page address,
 * both QR codes and the username are shown on screen, never logged. States are PROVIDER_AUTH_* (= UI_EPIC_* values). */
enum { UI_GOG_CMD_LOGIN = 1, UI_GOG_CMD_CANCEL, UI_GOG_CMD_CODE, UI_GOG_CMD_LOGOUT, UI_GOG_CMD_SYNC };   /* GOG_CMD_* */
enum { UI_GOG_PHASE_IDLE, UI_GOG_PHASE_RESTORE, UI_GOG_PHASE_LOGIN, UI_GOG_PHASE_CODE, UI_GOG_PHASE_SYNC, UI_GOG_PHASE_LOGOUT };
enum { UI_GOG_SYNC_NONE, UI_GOG_SYNC_LOADING, UI_GOG_SYNC_READY, UI_GOG_SYNC_FAILED };
enum { UI_GOG_ERR_NONE, UI_GOG_ERR_NETWORK, UI_GOG_ERR_CERTIFICATE, UI_GOG_ERR_SERVICE, UI_GOG_ERR_SESSION, UI_GOG_ERR_CODE,
       UI_GOG_ERR_ADDRESS, UI_GOG_ERR_STORAGE, UI_GOG_ERR_LIBRARY, UI_GOG_ERR_MEMORY, UI_GOG_ERR_LAN, UI_GOG_ERR_LOCKED, UI_GOG_ERR_COUNT };
#define UI_GOG_NAME_BYTES 129u
#define UI_GOG_URL_BYTES 64u
/* Part B switch (docs/GOG.md "Instalacja i uruchamianie"): 0 = GOG games cannot be installed or started yet ("Zainstaluj…"
 * shown disabled with "wkrótce", Graj refused); the install/launch/Cloud agent flips it to 1 once download_manager and
 * game_launch handle PROVIDER_GOG. The only place to change. */
#define UI_GOG_INSTALL_READY 1
typedef struct {
    uint8_t feature;         /* UI_FEATURE_* */
    uint8_t state, phase, error, sync, storage; /* PROVIDER_AUTH_* / UI_GOG_* / PROVIDER_STORE_* */
    uint8_t lan_posts, session_ready;  /* refused LAN posts (0..5), live GOG session after login or refresh */
    uint64_t expires_at;     /* WAITING: Unix seconds when the LAN page closes */
    uint64_t synchronized_at;
    uint32_t games, dlc, unsupported, attached;
    uint32_t sync_step, sync_done, sync_total; /* sync LOADING: 1 lista gier, 2 posiadane DLC, 3 opisy (done/total) */
    char lan_url[UI_GOG_URL_BYTES];   /* WAITING: the LAN page address (also as text under the QR) */
    char display_name[UI_GOG_NAME_BYTES];
    SteamQRCode qr;          /* WAITING: the LAN page (size 0 = none) */
    SteamQRCode login_qr;    /* GOG login page (auth.gog.com; size 0 = none): on the LAN screen and the code fallback */
} UiGog;

/* Steam library sync (Konto Steam "Synchronizuj bibliotekę", docs/STEAM_LIBRARY_SYNC.md): NetworkStatus through ui_bridge
 * (model_account) while Steam's account is known (READY / RECONNECTING), else zero. Counts and dates only, never ids. */
enum { UI_STEAM_SYNC_NONE, UI_STEAM_SYNC_LOADING, UI_STEAM_SYNC_READY, UI_STEAM_SYNC_FAILED };
/* Step while LOADING (= NET_SYNC_* of network_client.h): 1 łączenie, 2 licencje, 3 dane aplikacji (PICS), 4 czas gry, 5 lista
 * posiadanych gier, 6 zapis biblioteki. */
enum { UI_STEAM_STEP_NONE, UI_STEAM_STEP_CONNECT, UI_STEAM_STEP_LICENSES, UI_STEAM_STEP_APPS, UI_STEAM_STEP_PLAYTIME, UI_STEAM_STEP_OWNED,
       UI_STEAM_STEP_SAVE, UI_STEAM_STEP_COUNT };
typedef struct {
    uint8_t state, step, from_disk, reserved; /* UI_STEAM_SYNC_*, UI_STEAM_STEP_*, 1: the library came from metadata.bin */
    int failure;              /* LIBERR_* of the failure (FAILED, or LOADING while an automatic retry waits) */
    uint32_t done, total;     /* LICENSES / APPS: handled of all (total 0 = no count) */
    uint32_t games;           /* Steam games (app_type 0) of the committed library, UI_UNKNOWN when none */
    uint32_t retry_seconds;   /* LOADING: the automatic retry after a network error in that many seconds, 0 none */
    uint64_t synchronized_at; /* Unix seconds of the committed Steam library, 0 unknown */
} UiSteamSync;

/* Local games (docs/LOCAL_GAMES.md): the "Lokalne" worker's state (ui_bridge_net.c over local_library.c). No account. */
typedef struct {
    uint8_t feature;         /* UI_FEATURE_* */
    uint8_t scanning, ready; /* a scan runs / at least one finished */
    uint8_t reserved;
    uint32_t games, roots_usb, no_exe, unsupported;
    uint32_t overflow;       /* present games left out of the install table (UI_INSTALLED_MAX): no "Graj" for them */
} UiLocal;

/* "Dostęp przez sieć" (docs/LAN_ACCESS.md, lan_web.c through ui_bridge_net.c): the switch of this run (never saved), the
 * address + QR and the pairing code while the server runs. The code is shown, never logged. */
enum { UI_LAN_WEB_OFF, UI_LAN_WEB_ON, UI_LAN_WEB_FAILED, UI_LAN_WEB_STOPPING };
typedef struct {
    uint8_t feature;         /* UI_FEATURE_* */
    uint8_t state;           /* UI_LAN_WEB_* */
    uint8_t uploading;       /* a file is being received */
    uint8_t locked;          /* too many wrong codes: entry locked for a minute */
    char url[40];            /* "http://<ip>:<port>/" while ON */
    char ftp_url[40];        /* passive FTP control address while ON */
    uint8_t ftp_uploading, ftp_unavailable;
    char code[8];            /* 6 digits while ON */
    uint32_t files, adds;    /* files stored / folders added as local games in this run */
    SteamQRCode qr;          /* of url (size 0: none) */
} UiLanWeb;

/* "Wyszukaj dane gry…" (NAV_META) and the changes of a local game's metadata (game_meta.c through ui_bridge_net.c). */
enum { UI_META_NONE, UI_META_SEARCHING, UI_META_READY, UI_META_FAILED };   /* = GAME_META_SEARCH_* */
typedef struct { uint32_t appid; char name[UI_NAME_BYTES]; } UiMetaResult;
typedef struct {
    uint8_t state;           /* UI_META_* of the search */
    uint8_t busy;            /* a pick / "Usuń dopasowanie" / "Zmień nazwę" runs */
    uint8_t reserved[2];
    uint32_t appid, count;   /* the local game searched for, results */
    uint32_t job_epoch;      /* moves when a change finished */
    uint8_t job_failed;      /* the last change failed */
    char query[UI_META_QUERY_BYTES];
    UiMetaResult results[UI_META_RESULTS];
} UiMetaSearch;

/* Epic's account counts as known for launching (2026-10-28 sign-in gate, network_launch_sign_in): signed in, reconnecting
 * or restoring its saved session; a build without the Epic account (feature missing) never asks to sign in to it. */
static inline int ui_epic_known(const UiEpic *e)
{
    return e->feature != UI_FEATURE_READY || e->state == UI_EPIC_SIGNED_IN || e->state == UI_EPIC_RECONNECTING || e->phase == UI_EPIC_PHASE_RESTORE;
}

/* GOG's account counts as known for launching like Epic's (signed in, reconnecting or restoring); no GOG account: not asked. */
static inline int ui_gog_known(const UiGog *g)
{
    return g->feature != UI_FEATURE_READY || g->state == UI_EPIC_SIGNED_IN || g->state == UI_EPIC_RECONNECTING || g->phase == UI_GOG_PHASE_RESTORE;
}

/* Launch flow (NAV_LAUNCH): checks -> Cloud before the game -> runtime start
 * -> (the system closes the app) ; after the return: result + Cloud upload. */
enum { UI_LAUNCH_IDLE, UI_LAUNCH_PREFLIGHT, UI_LAUNCH_CLOUD, UI_LAUNCH_STARTING, UI_LAUNCH_WAITING, UI_LAUNCH_FAILED,
       UI_LAUNCH_RESULT };
enum { UI_STEP_PENDING, UI_STEP_ACTIVE, UI_STEP_DONE, UI_STEP_SKIPPED, UI_STEP_FAILED };
enum { UI_LAUNCH_STEP_CHECK, UI_LAUNCH_STEP_CLOUD, UI_LAUNCH_STEP_START, UI_LAUNCH_STEPS };
enum { UI_LAUNCH_OK, UI_LAUNCH_E_UNAVAILABLE, UI_LAUNCH_E_RUNTIME_MISSING, UI_LAUNCH_E_RUNTIME_DAMAGED, UI_LAUNCH_E_NO_DATA,
       UI_LAUNCH_E_NOT_INSTALLED, UI_LAUNCH_E_PROFILE, UI_LAUNCH_E_LICENSE, UI_LAUNCH_E_DRM, UI_LAUNCH_E_LIBRARY_FULL,
       UI_LAUNCH_E_PREFIX, UI_LAUNCH_E_CLOUD, UI_LAUNCH_E_REFUSED, UI_LAUNCH_E_NO_CLOSE, UI_LAUNCH_E_FAILED,
       /* integration: launch pipeline (game_launch.c) */
       UI_LAUNCH_E_BUSY, UI_LAUNCH_E_OFFLINE, UI_LAUNCH_E_EXECUTABLE, UI_LAUNCH_E_UNSUPPORTED, UI_LAUNCH_E_STEAMWORKS,
       UI_LAUNCH_E_SPACE, UI_LAUNCH_E_CANCELLED,
       UI_LAUNCH_E_COUNT };
/* Preparation stage shown under the first step (GAME_LAUNCH_STAGE_* of game_launch.h). */
enum { UI_LAUNCH_STAGE_NONE, UI_LAUNCH_STAGE_RUNTIME, UI_LAUNCH_STAGE_INSTALL, UI_LAUNCH_STAGE_LICENSE, UI_LAUNCH_STAGE_EXECUTABLE,
       UI_LAUNCH_STAGE_DRM, UI_LAUNCH_STAGE_STEAMWORKS, UI_LAUNCH_STAGE_PREFIX, UI_LAUNCH_STAGE_PROFILE, UI_LAUNCH_STAGE_START,
       UI_LAUNCH_STAGE_COUNT };
#define UI_LAUNCH_REASON 96
enum { UI_OUTCOME_NONE, UI_OUTCOME_UNKNOWN, UI_OUTCOME_CLEAN, UI_OUTCOME_CRASH, UI_OUTCOME_NO_FRAME,
       UI_OUTCOME_CLOSE_TIMEOUT, UI_OUTCOME_START_FAILED, UI_OUTCOME_NO_LOG, UI_OUTCOME_COUNT };
typedef struct {
    int state;               /* UI_LAUNCH_* */
    uint32_t appid;
    uint32_t session;        /* new value for every flow/result: app_shell opens NAV_LAUNCH once per value */
    uint8_t steps[UI_LAUNCH_STEPS]; /* UI_STEP_* */
    uint8_t error;           /* UI_LAUNCH_E_* while FAILED */
    uint8_t outcome;         /* UI_OUTCOME_* while RESULT */
    uint8_t cloud_failed;    /* FAILED at the Cloud step: launching without the sync is offered */
    uint8_t after_cloud;     /* RESULT: Cloud upload after the session (UI_STEP_*) */
    uint32_t wait_seconds;   /* WAITING: seconds left before "did not start" */
    uint64_t started_at, ended_at; /* RESULT: session times (UTC seconds, 0 unknown) */
    char name[UI_NAME_BYTES];
    /* integration: preparation progress (PREFLIGHT/STARTING) and the detail of a failure */
    uint8_t stage;           /* UI_LAUNCH_STAGE_*, 0 none */
    uint64_t stage_done, stage_total; /* bytes of the stage (prefix copy), total 0 = no bar */
    char reason[UI_LAUNCH_REASON];    /* deprecated: FAILED detail in built-in Polish ("niewspierane: SteamStub 2.1 (x86)"), "" none */
    uint8_t cloud_off;       /* cloud sync off for this game (profile or Ustawienia's default): no download before, no upload after */
    uint8_t cloud_offline;   /* the Cloud step was skipped: no connection (saves not synchronized, upload pending) */
    uint8_t note;            /* UI_LAUNCH_NOTE_*: offline start notes */
    I18nCode reason_code;    /* FAILED: the detail as key + parameters (GameLaunchReport.reason_code), id 0 = none;
                                drawn with i18n_code_text (active language) */
    uint8_t memory_fix;      /* 1.4.5 RESULT: UI_MEMFIX_* - the memory fix question for this game (game_launch_memory_offer) */
    uint8_t online_failure,online_stage,playing_blocked;
    uint8_t relaunch_changes; /* RESULT with saved hand-off changes: SESSION_CHANGE_* */
} UiLaunch;
static inline int ui_launch_upload_pending(const UiLaunch *launch){
    return launch->after_cloud==UI_STEP_PENDING||launch->after_cloud==UI_STEP_ACTIVE;
}
/* 1.4.5 memory fix question on the result screen (docs/GAME_PROFILES.md "Poprawka pamięci po awarii"). */
enum { UI_MEMFIX_NONE, UI_MEMFIX_ASK, UI_MEMFIX_SAVING, UI_MEMFIX_ENABLED, UI_MEMFIX_DECLINED, UI_MEMFIX_FAILED };
/* Offline start notes (game_launch report): Epic without login words, Steam licence from the saved library. */
enum { UI_LAUNCH_NOTE_NONE, UI_LAUNCH_NOTE_EPIC_OFFLINE, UI_LAUNCH_NOTE_CACHED_LICENCE,
       UI_LAUNCH_NOTE_CEG, UI_LAUNCH_NOTE_SCAN, UI_LAUNCH_NOTE_AOW3_GUEST };

#define UI_UPDATES_ACTIONS 3u
#define UI_UPDATES_ROWS 7u
#define UI_CDN_ACTIONS 3u
static inline unsigned ui_updates_first(unsigned count,unsigned focus){
    unsigned first=focus+2>UI_UPDATES_ROWS?focus+2-UI_UPDATES_ROWS:0;
    unsigned last=count>UI_UPDATES_ROWS?count-UI_UPDATES_ROWS:0;
    return first<last?first:last;
}
typedef struct {
    uint32_t revision;   /* changes whenever anything drawn changes */
    /* top bar */
    int account, online;
    char steam_name[UI_EPIC_NAME_BYTES]; /* B1: Steam persona name while READY/RECONNECTING, "" unknown (shown, never logged) */
    UiSteamSync steam_sync;  /* Konto Steam: the library sync */
    /* library */
    int library;         /* UI_LIBRARY_* */
    int library_failure; /* LIBERR_* while FAILED */
    uint32_t retry_seconds;
    int tab, sort;       /* UI_TAB_*, SORT_* */
    char query[SEARCH_MAX_BYTES+1];
    uint32_t total;      /* entries in the current tab after the query */
    uint32_t tab_counts[UI_TAB_COUNT]; /* UI_UNKNOWN when unknown */
    uint32_t family_games;
    unsigned providers;  /* item 66: platforms in the library (bit = PROVIDER_*), 0 while unknown */
    uint32_t window_first, window_count;
    UiGame window[UI_WINDOW_MAX];
    /* Start */
    int carousel_kind;
    uint32_t carousel_count;
    UiGame carousel[UI_CAROUSEL_MAX];
    /* downloads */
    int downloads_feature; /* UI_FEATURE_* */
    uint32_t download_count;
    UiDownload downloads[UI_DOWNLOAD_MAX];
    int updates_feature;
    GameUpdates updates;
    unsigned updates_first;
    char update_names[UI_UPDATES_ROWS][UI_NAME_BYTES];
    unsigned cdn_provider;                    /* provider + 1, 0 when the view is closed */
    CdnView cdn;
    /* install targets */
    int storage_ready;   /* 0 = never probed yet */
    uint32_t target_count, default_target;
    UiTarget targets[UI_TARGET_MAX];
    /* game details (detail.game.appid == 0 when none) */
    UiGameDetail detail;
    int runtime;         /* UI_RUNTIME_* */
    int install_feature, launch_feature, manage_feature, cloud_feature, tile_feature; /* UI_FEATURE_* */
    int favorites_loaded;
    /* WP-J2 */
    int profile_feature;     /* UI_FEATURE_*: game profiles readable/writable */
    int renderer_backend;    /* UI_BACKEND_* in use (ui_render), -1 unknown */
    int gpu_build;           /* 1: this build can use Vulkan */
    char data_root[64];      /* active private root (storage diagnostics), "" unknown */
    char language_label[64]; /* game language row: "Automatycznie (polski)" / "niemiecki" (app language, made at every sync) */
    uint32_t runtime_caps;   /* UI_RUNTIME_CAP_* of the installed runtime (valid when runtime_caps_known) */
    uint8_t runtime_caps_known, runtime_pad_switch, steam_online, online_warning;
    UiOnline steam_panel;
    char report_runtime_version[32];
    uint8_t report_console_model;  /* SESSION_STATE_MODEL_* when a session supplied the hardware model */
    UiPrefs prefs;
    UiProfileEdit profile;
    UiProfileFiles profile_files;
    UiCloud cloud;
    UiLaunch launch;
    IssueReportCodes last_launch_codes;
    uint32_t last_launch_appid;  /* internal match only, never included in an issue */
    /* custom covers (NAV_COVER) and the SteamGridDB key (Ustawienia) */
    int cover_feature;       /* UI_FEATURE_*: the cover picker works */
    uint8_t sgdb_key;        /* UI_SGDB_KEY_*: whether a key is saved (never the key itself) */
    uint8_t reserved_sgdb[3];
    UiCoverPick cover_pick;
    /* Epic Games account (Ustawienia -> Konto Epic Games) */
    UiEpic epic;
    /* GOG account (Ustawienia -> Konto GOG) */
    UiGog gog;
    /* 2026-10-28: accounts known for launching (bit = PROVIDER_*: Steam signed in or offline with its saved session, Epic
     * signed in or reconnecting); an installed game of another platform asks to sign in first (network_launch_sign_in) */
    uint32_t accounts_known;
    /* Local games ("Lokalne"): always known for launching (no account) */
    UiLocal local;
    struct {OfflineRow rows[OFFLINE_INSTALL_MAX];unsigned count;int feature,scanning;} offline;
    UiLanWeb lan_web;        /* Ustawienia "Dostęp przez sieć" */
    int meta_feature;        /* UI_FEATURE_*: "Wyszukaj dane gry…", "Zmień nazwę…", descriptions (game_meta.c) */
    UiMetaSearch meta;
    /* Ustawienia: "Pobierz wszystkie okładki", "Wyczyść cache" (UI_FEATURE_* when the ops exist) */
    int covers_feature, cache_feature;
    UiCoverBulk cover_bulk;
    uint8_t cache_clear;     /* UI_CLEAR_* of the last "Wyczyść cache" of this run */
    uint8_t reserved_cache[3];
    /* Ustawienia: "Wyczyść dane odinstalowanych gier…" (UI_FEATURE_* when the ops exist) */
    int data_feature;
    UiDataClean data_clean;
    /* Names of the game languages by settings index (steamworks_language_label; [0] = ""), filled at the start and again
     * when i18n_generation() changes (docs/I18N.md) */
    char language_names[UI_LANGUAGE_CHOICES][40];
    /* i18n_generation() of this model (docs/I18N.md): a language change makes the model differ, so the frame is redrawn */
    uint32_t i18n_generation;
    /* last notice */
    int notice;          /* UI_NOTICE_* */
    uint64_t notice_at;  /* ms clock of the notice */
    int windows_reset_feature;   /* UI_FEATURE_*: "Resetuj Windows…" (ops.windows_reset; docs/WINDOWS_RESET.md) */
    int branch_feature;
    SteamBranchView branches;
    int dlc_feature;             /* UI_FEATURE_*: L2 "DLC…" and "Ścieżka Steam" of installed Steam games (ops.dlc_*; docs/STEAM_INSTALL_L2.md) */
    UiDlcList dlc;               /* L2: the last DLC list asked for */
    int preset_feature;          /* UI_FEATURE_*: L3 "Moje presety" (ops.preset_run; docs/GAME_PRESETS.md) */
    UiPresets presets;           /* L3: the presets as the last command left them */
    unsigned config_epoch;              /* an edit can change the text with the same counts and status */
    int config_feature, config_busy, config_status;
    unsigned config_files, config_lines; /* retain list focus while ui-io owns config */
    const GameConfig *config;            /* borrowed only between commands */
    UiSysUpdate system;          /* 2026-12-13: Ustawienia "Runtime" / "Aktualizacja aplikacji" (ops.system_*) */
    uint32_t system_stale;       /* grows when an install was refused because the update offered changed (app_shell asks again) */
    uint8_t system_rt_ended;     /* 1.4.3: UI_RT_ENDED_* of a runtime job that ended less than UI_RT_ENDED_MS ago (top bar), 0 none */
    uint8_t reserved_rt_ended[3];
} UiModel;
/* 1.4.3 (docs/RUNTIME_FETCH.md "Postęp na każdym ekranie"): the end of a runtime job, shown for a while in the top bar (a restart it
 * needs stays there from UiSysUpdate.restart_pending until the restart). */
enum { UI_RT_ENDED_NONE, UI_RT_ENDED_READY, UI_RT_ENDED_FAILED };
#define UI_RT_ENDED_MS 10000u

/* Intents produced by app_shell, executed by ui_bridge. */
enum { UI_INTENT_NONE, UI_INTENT_TAB, UI_INTENT_FAVORITE, UI_INTENT_DETAIL, UI_INTENT_INSTALL, UI_INTENT_PLAY,
       UI_INTENT_VERIFY, UI_INTENT_UPDATE, UI_INTENT_MOVE, UI_INTENT_UNINSTALL, UI_INTENT_TILE, UI_INTENT_CLOUD,
       UI_INTENT_PAUSE, UI_INTENT_RESUME, UI_INTENT_CANCEL, UI_INTENT_REFRESH_TARGETS, UI_INTENT_DEFAULT_TARGET,
       UI_INTENT_PROFILE,
       /* WP-J2 */
       UI_INTENT_PROFILE_SET,      /* value = UI_PROFILE_VALUE(field, v) */
       UI_INTENT_PROFILE_CLOSE,    /* editor left: save when edited */
       UI_INTENT_CLOUD_RESOLVE,    /* value = resolution | confirm_account << 8 */
       UI_INTENT_CLOUD_DISMISS,
       UI_INTENT_LAUNCH_CANCEL, UI_INTENT_LAUNCH_RETRY, UI_INTENT_LAUNCH_SKIP_CLOUD, UI_INTENT_LAUNCH_CLOSE,
       UI_INTENT_PREF_RENDERER, UI_INTENT_PREF_TILES,
       /* wave 4 */
       UI_INTENT_PREF_LANGUAGE,    /* value = 0 automatic, 1..UI_LANGUAGE_CHOICES-1 */
       UI_INTENT_PROFILE_RESET,    /* damaged/newer profile of appid: removed, the editor loads the defaults */
       /* custom covers */
       UI_INTENT_COVER_OPEN,       /* picker of appid opens (listing starts) */
       UI_INTENT_COVER_SET,        /* value = candidate index, UI_COVER_RESTORE = "Przywróć okładkę Steam" */
       UI_INTENT_COVER_CLOSE,
       UI_INTENT_SGDB_REMOVE,      /* "Usuń klucz SteamGridDB" */
       /* Epic Games account */
       UI_INTENT_EPIC,             /* value = UI_EPIC_CMD_* (the authorization code goes through ui_bridge_profile_text) */
       UI_INTENT_PREF_SYNC,        /* value = 0/1: "Synchronizuj biblioteki przy starcie" */
       /* 2026-10-28 */
       UI_INTENT_COVERS_ALL,       /* value 1: "Pobierz wszystkie okładki", 0: interrupt it */
       UI_INTENT_CACHE_CLEAR,      /* "Wyczyść cache" (confirmed) */
       UI_INTENT_TILE_REMOVE,      /* "Usuń kafelek" of appid (confirmed) */
       UI_INTENT_LOCAL_RESCAN,     /* "Odśwież bibliotekę": local games scanned again (docs/LOCAL_GAMES.md) */
       /* Local games, stage 2 (docs/LOCAL_GAMES.md section 11; the query and the new name go through ui_bridge_profile_text) */
       UI_INTENT_LOCAL_COPY,       /* "Kopiuj na konsolę": value = target (STORAGE_ID_INTERNAL) */
       UI_INTENT_LOCAL_MOVE,       /* "Przenieś…": value = destination target */
       UI_INTENT_LOCAL_DELETE,     /* "Usuń grę…" (confirmed) */
       UI_INTENT_META_PICK,        /* value = result index of the last search of appid */
       UI_INTENT_META_UNMATCH,     /* "Usuń dopasowanie" */
       UI_INTENT_META_CLOSE,       /* the results screen closed */
       UI_INTENT_GOG,              /* value = UI_GOG_CMD_* (the typed code goes through ui_bridge_profile_text) */
       /* docs/GAME_DATA_CLEANUP.md (UNINSTALL / LOCAL_DELETE take UI_REMOVE_PURGE as value) */
       UI_INTENT_DATA_SCAN,        /* "Wyczyść dane odinstalowanych gier…": find the data of games no longer installed */
       UI_INTENT_DATA_CLEAN,       /* "Wyczyść" (confirmed): remove what the last scan found */
       /* 2026-10-29 (docs/GAME_COVERS.md "SteamGridDB dla gier spoza Steam"; the typed name goes through ui_bridge_profile_text) */
       UI_INTENT_PREF_SGDB_COVERS, /* value = 0/1: "Okładki SteamGridDB dla GOG i Epic" */
       UI_INTENT_PREF_DLC_TAB,     /* value = 0/1: "Pokaż zakładkę DLC i inne" (2026-10-30) */
       UI_INTENT_DESC_RETRY,       /* "Spróbuj ponownie" of a description that failed (tab "Opis", docs/GAME_DESCRIPTIONS.md) */
       UI_INTENT_PREF_APP_LANGUAGE,/* value = i18n_choice index: "Język aplikacji" (applied at once, ui-lang.txt; docs/I18N.md) */
       UI_INTENT_PREF_SOUNDS,      /* value = 1 on / 0 off: "Dźwięki interfejsu" (ui-prefs.bin v6; docs/UI_SOUNDS.md) */
       UI_INTENT_WINDOWS_RESET,    /* "Resetuj Windows…" of appid (confirmed; docs/WINDOWS_RESET.md) */
       /* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md) */
       UI_INTENT_DLC_LIST,         /* "DLC…" of appid: ask for its DLC list */
       UI_INTENT_DLC_SET,          /* value = dlc AppID (| UI_DLC_ENABLE to turn it on): queued as an update of appid */
       UI_INTENT_STEAM_PATH,       /* value = 1 on / 0 off: "Ścieżka Steam" of appid */
       /* Night 2026-11-15 L3 (docs/GAME_PRESETS.md) */
       UI_INTENT_PRESET,           /* value = UI_PRESET_VALUE(UI_PRESET_CMD_*, row, drive) for game appid */
       /* 2026-12-13 (system_update.c) */
       UI_INTENT_SYSTEM,           /* value = UI_SYS_CMD(UI_SYS_CMD_*, channel): runtime download / app update jobs */
       UI_INTENT_UPDATES_CHECK, UI_INTENT_UPDATES_CANCEL, UI_INTENT_UPDATES_TOGGLE, UI_INTENT_UPDATES_ENQUEUE,
       UI_INTENT_CDN_SELECT, UI_INTENT_CDN_TEST,
       UI_INTENT_OFFLINE_SCAN, UI_INTENT_OFFLINE_INSTALL,
       /* runtime .37 (docs/PERF_OVERLAY.md, ui-perf.bin) */
       UI_INTENT_PREF_FPS_LIMIT,   /* value = UI_FPS_LIMIT_*: "Limit klatek (domyślny)" */
       UI_INTENT_PREF_HUD_CORNER,  /* value = UI_HUD_*: "Nakładka wydajności: róg" */
       UI_INTENT_PREF_HUD_SIZE,    /* value = 0 large / 1 small / 2 extra large */
       /* 1.4.3 UX round (ui-perf.bin v2) */
       UI_INTENT_PREF_CLOUD,       /* value = 1 on / 0 off: "Zapisy w chmurze" (the default of every game) */
       UI_INTENT_PREF_SWITCH_KEYS, /* value = GAME_SWITCH_PRESET_*: "Klawisze po Create + trójkąt" */
       UI_INTENT_PREF_HZ,          /* 1.4.4 (ui-hz.bin): value = 1 on / 0 off: "Wyjście 120 Hz" (the default of every game) */
       UI_INTENT_MEMORY_FIX,       /* 1.4.5: the result screen's memory fix answer for appid, value = 1 Yes / 0 No */
       UI_INTENT_PREF_LIGHTBAR,    /* 1.4.5 (ui-ext.bin): value = 1 on / 0 off: "Podświetlenie pada" (docs/LIGHT_BAR.md) */
       UI_INTENT_LAN_WEB,          /* 1.4.5 (docs/LAN_ACCESS.md): value = 1 start / 0 stop the "Dostęp przez sieć" server */
       UI_INTENT_PREF_THEME,       /* UI_THEME_* in ui-ext.bin */
       UI_INTENT_ONLINE,
       UI_INTENT_PREF_FAMILY, /* 1 show, 0 hide */
       UI_INTENT_CONFIG,           /* UI_CONFIG_VALUE(command, row) */
       UI_INTENT_BRANCH_LIST, UI_INTENT_BRANCH_PREVIEW, UI_INTENT_BRANCH_SET,
       UI_INTENT_COUNT };
#define UI_CONFIG_VALUE(cmd,row) ((uint32_t)(cmd)|((uint32_t)(row)<<8))
#define UI_COVER_RESTORE 0xffffffffu
typedef struct { int kind; uint32_t appid, value; } UiIntent;
/* Profile editor fields of UI_INTENT_PROFILE_SET (bindings: UI_PFIELD_BIND + slot). */
/* GRAPHICS: 0 automatic (clears the override), GAME_GRAPHICS_DXVK..2D; DDRAW: GAME_DDRAW_*. */
/* "Profil gry": INPUT_AUTO (controls back to the per-game default), EXECUTABLE / WORKDIR (0 automatic,
 * i+1 = UiProfileFiles files[i] / dirs[i]), ARGS_RESET ("Przywróć ze Steam"), DESKTOP (0 automatic,
 * 1..5 = ui_desktop_size), SCALING/VIEW/CPU (GAME_SCALING_*, GAME_VIEW_*, GAME_CPU_*), FPS/THREADS/
 * SHARED_INPUT/FAST_CLOCK (0/1), ENV_CLEAR (value = slot). */
enum { UI_PFIELD_MODE = 1, UI_PFIELD_PRESET, UI_PFIELD_MOUSE, UI_PFIELD_SPEED, UI_PFIELD_DEADZONE, UI_PFIELD_GRAPHICS, UI_PFIELD_DDRAW,
       UI_PFIELD_INPUT_AUTO, UI_PFIELD_EXECUTABLE, UI_PFIELD_WORKDIR, UI_PFIELD_ARGS_RESET, UI_PFIELD_DESKTOP, UI_PFIELD_SCALING,
       UI_PFIELD_VIEW, UI_PFIELD_BIND = 16,
       UI_PFIELD_FPS = 48, UI_PFIELD_CPU, UI_PFIELD_THREADS, UI_PFIELD_SHARED_INPUT, UI_PFIELD_FAST_CLOCK, UI_PFIELD_ENV_CLEAR,
       UI_PFIELD_CLOUD /* GAME_CLOUD_*: 0 default, 1 off, 2 on */, UI_PFIELD_STEAM /* GAME_STEAM_* */, UI_PFIELD_WINE_DEBUG /* GAME_WINE_DEBUG_* */,
       UI_PFIELD_TRIGGER_DEADZONE /* 0..50 */, UI_PFIELD_RUMBLE /* 0..100 */,
       UI_PFIELD_LANGUAGE /* "Język gry": 0 Automatycznie, else a settings index of UiProfileEdit.language_choices */,
       /* runtime .5 (record version 9): percent 0..100, GAME_LIGHT_*, 0/1, GAME_SWITCH_PRESET_* (FPS takes GAME_FPS_* 0..2) */
       UI_PFIELD_TRIGGER_RUMBLE, UI_PFIELD_TRIGGER_RESISTANCE, UI_PFIELD_LIGHT_BAR, UI_PFIELD_SWITCH, UI_PFIELD_SWITCH_PRESET,
       /* runtime .19 (record version 12): players 1..4, GAME_AUDIO_*, GAME_REFRESH_*, GAME_OVERLAY_*, GAME_GUARD_*, GAME_NO_FRAME_* */
       UI_PFIELD_PLAYERS, UI_PFIELD_AUDIO, UI_PFIELD_REFRESH, UI_PFIELD_OVERLAY, UI_PFIELD_GUARD, UI_PFIELD_NO_FRAME,
       /* runtime .23 (record version 13): GAME_CHILDREN_*; (record version 14): GAME_DXVK_*; 1.2.8 (record version 15): GAME_D3DX_* */
       UI_PFIELD_CHILDREN, UI_PFIELD_DXVK, UI_PFIELD_D3DX,
       /* runtime .37 (the profile's sidecar, not the record): GAME_FPS_LIMIT_* */
       UI_PFIELD_FPS_LIMIT,
       /* 1.4.5 (<stem>.d.bin): GAME_SUD_*, GAME_CPU_CORES_* */
       UI_PFIELD_SUD, UI_PFIELD_CPU_CORES, UI_PFIELD_PAD_SWITCH, UI_PFIELD_WINDOWS_LANGUAGE };
/* Text fields of ui_bridge_profile_text: launch arguments, [debug] env entry of a slot. */
enum { UI_PTEXT_ARGUMENTS = 1, UI_PTEXT_ENV = 16, UI_PTEXT_SGDB_KEY = 64 /* Ustawienia: SteamGridDB key (secret) */,
       UI_PTEXT_EPIC_CODE = 65 /* Konto Epic Games: authorization code (secret, never kept) */,
       UI_PTEXT_LOCAL_NAME = 66 /* "Zmień nazwę…" of a local game */, UI_PTEXT_LOCAL_QUERY = 67 /* "Wyszukaj dane gry…" */,
       UI_PTEXT_GOG_CODE = 68 /* Konto GOG: redirect address or code (secret, never kept) */,
       UI_PTEXT_SGDB_QUERY = 69 /* Okładka…: "Szukaj inną nazwą…" of a game outside Steam (RAM only) */,
       UI_PTEXT_WINE_CHANNELS = 70 /* Opcje runtime: "Własne kanały Wine" ("" removes them) */,
       UI_PTEXT_PRESET_NAME = 71 /* "Zapisz jako mój preset…": the new preset's name */,
       UI_PTEXT_UPDATE_INSTALL = 72 /* Aktualizacja aplikacji: the confirmed install, "<version> <sha256>" (system_update_install) */,
       UI_PTEXT_CONFIG_FIND = 73,
       UI_PTEXT_PRESET_RENAME = 128 /* + row of UiPresets.entries (0..UI_PRESET_MAX-1): "Zmień nazwę…" */,
       UI_PTEXT_CONFIG_EDIT = 256, UI_PTEXT_CONFIG_ADD = UI_PTEXT_CONFIG_EDIT + GAME_CONFIG_LINES /* + row */ };
/* UiBridgeOps.profile_change kinds. */
enum { UI_PCHANGE_INPUT_AUTO = 1, UI_PCHANGE_EXECUTABLE, UI_PCHANGE_WORKDIR, UI_PCHANGE_ARGUMENTS, UI_PCHANGE_ENV };
#define UI_PROFILE_VALUE(field, v) (((uint32_t)(field) << 16) | ((uint32_t)(v) & 0xffffu))

/* High-resolution covers wanted this frame (COVER_KIND_DETAIL/CAROUSEL/HERO of cover_image.h), priority order. */
typedef struct { uint32_t appid; uint8_t kind, reserved[3]; } UiLargeWant;
#define UI_LARGE_WANT_MAX 16u

/* What the screens need from the bridge for the next frame. */
typedef struct {
    uint32_t window_first, window_count; /* library rows wanted (clamped to UI_WINDOW_MAX) */
    uint32_t detail_appid;               /* game shown in details / install dialog, 0 none */
    int storage_wanted;                  /* install dialog open: keep targets fresh */
    unsigned update_focus;               /* row + 1, 0 when the view is closed */
    unsigned cdn_provider;               /* provider + 1, 0 when the view is closed */
} UiViewRequest;

/* Library tabs in screen order; visibility; the next visible tab (direction +1 R1, -1 L1, wraps). */
static inline int ui_tab_order(unsigned position)
{
    static const int order[UI_TAB_COUNT] = {UI_TAB_ALL, UI_TAB_INSTALLED, UI_TAB_FAVORITES, UI_TAB_STEAM, UI_TAB_EPIC,
                                            UI_TAB_GOG, UI_TAB_LOCAL, UI_TAB_OTHER, UI_TAB_ATTENTION};
    return position < UI_TAB_COUNT ? order[position] : -1;
}
static inline int ui_tab_visible(const UiModel *m, int tab)
{
    if (tab < 0 || tab >= UI_TAB_COUNT) return 0;
    /* "DLC i inne" (2026-10-30): DLC install with their game, so the tab is hidden unless Ustawienia show it. */
    if (tab == UI_TAB_ATTENTION) return m && m->tab_counts[tab] && m->tab_counts[tab] != UI_UNKNOWN;
    if (tab == UI_TAB_OTHER) return m && m->prefs.show_dlc_tab;
    if (!UI_TAB_PLATFORM(tab)) return 1;
    unsigned mask = m ? m->providers & ((1u << PROVIDER_COUNT) - 1u) : 0;
    return (mask & (mask - 1u)) && (mask >> (tab - UI_TAB_STEAM) & 1u);
}
static inline int ui_tab_step(const UiModel *m, int tab, int direction)
{
    unsigned at = 0;
    while (at < UI_TAB_COUNT && ui_tab_order(at) != tab) ++at;
    if (at == UI_TAB_COUNT) return UI_TAB_ALL;
    for (unsigned i = 1; i <= UI_TAB_COUNT; ++i) {
        unsigned next = direction < 0 ? (at + UI_TAB_COUNT * 2u - i) % UI_TAB_COUNT : (at + i) % UI_TAB_COUNT;
        if (ui_tab_visible(m, ui_tab_order(next))) return ui_tab_order(next);
    }
    return tab;
}

/* Fixed Polish notice text, "" for NONE/invalid. */
const char *ui_notice_text(int notice);
/* Desktop sizes of the runtime options row (choice 1..UI_DESKTOP_CHOICES-1; 0 = automatic, 1920x1080). */
static inline void ui_desktop_size(unsigned choice, unsigned *width, unsigned *height)
{
    static const uint16_t sizes[UI_DESKTOP_CHOICES][2] = {{0, 0}, {1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160},
                                                         {1024, 768}, {1152, 864}, {1280, 960}};
    unsigned i = choice < UI_DESKTOP_CHOICES ? choice : 0;
    *width = sizes[i][0]; *height = sizes[i][1];
}
#endif
