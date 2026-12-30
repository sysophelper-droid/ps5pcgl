/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_APP_SHELL_H
#define PS5PCGL_APP_SHELL_H
#include "navigation.h"
#include "network_client.h"
#include "game_details.h"
#include "ui_model.h"
#include "library_search.h"
#include "input_keyboard.h"
/* Glue between navigation and the services (docs/APP_NAVIGATION.md,
 * docs/UI_2.md section 4). Pure: no IO, no clocks; the frame loop
 * (video_ps5.c) executes the returned AppActions.
 *
 * Two controller models (Navigation.ui2): the legacy renderer.c screens
 * (8-row library pages, details from the page) and UI 2.0 (library grid
 * over UiModel, game menus, install dialog, confirmations, intents for
 * ui_bridge). Account, QR, logout, connection, diagnostics and the search
 * keyboard are shared by both. UI 2.0 also drives the settings list, the
 * control profile editor with its key picker, the Steam Cloud decision
 * dialog and the launch screen (docs/UI_2.md section 4, WP-J2); those two
 * dialogs open by themselves once per new decision/launch of the model. */

#define APP_MENU_MAX 40u     /* rows of a menu or of a group of Ustawienia (<= NAV_LIST_LIMIT; the largest group: 10 rows; the L2 "DLC"
                              * menu: up to UI_DLC_MAX rows, scrolled by the screen) */
#define APP_INTENT_MAX 4u    /* intents per frame */
#define APP_RESTORE_FRAMES 30u /* frames to find a game again after tab/sort/search */
/* Menus shown by NAV_GAME (APP_MENU_DETAIL) and NAV_CONTEXT. */
enum { APP_MENU_NONE, APP_MENU_LIBRARY, APP_MENU_DETAIL, APP_MENU_MANAGE,
       APP_MENU_DLC /* night 2026-11-15 L2: DLC of an installed Steam game (docs/STEAM_INSTALL_L2.md) */,
       /* night 2026-11-15 L3 "Moje presety" (docs/GAME_PRESETS.md), opened from "Profil gry" (the editor stays open): the list,
        * one preset (AppShell.preset_index), the drive of an export, the files of an import */
       APP_MENU_PRESETS, APP_MENU_PRESET, APP_MENU_PRESET_EXPORT, APP_MENU_PRESET_IMPORT,
       /* 2026-12-13 (docs/NIGHT_PLAN_2026-12-13.md row 2): Ustawienia "Runtime" and "Aktualizacja aplikacji" actions (no game) */
       APP_MENU_RUNTIME, APP_MENU_UPDATE, APP_MENU_OFFLINE, APP_MENU_ONLINE, APP_MENU_BRANCH };
#define APP_MENU_IS_SYSTEM(kind) ((kind) == APP_MENU_RUNTIME || (kind) == APP_MENU_UPDATE)
#define APP_MENU_IS_PRESET(kind) ((kind) >= APP_MENU_PRESETS && (kind) <= APP_MENU_PRESET_IMPORT)
enum {
    APP_ITEM_NONE, APP_ITEM_DETAILS, APP_ITEM_PLAY, APP_ITEM_INSTALL, APP_ITEM_PAUSE, APP_ITEM_RESUME, APP_ITEM_CANCEL,
    APP_ITEM_MANAGE, APP_ITEM_VERIFY, APP_ITEM_UPDATE, APP_ITEM_MOVE, APP_ITEM_UNINSTALL, APP_ITEM_FAVORITE,
    APP_ITEM_PROFILE, APP_ITEM_CLOUD, APP_ITEM_TILE, APP_ITEM_SORT, APP_ITEM_TAB, APP_ITEM_SEARCH,
    APP_ITEM_CLEAR_SEARCH, APP_ITEM_REFRESH,
    /* WP-J2: Cloud dialog, launch screen, settings rows */
    APP_ITEM_CLOUD_LOCAL, APP_ITEM_CLOUD_REMOTE, APP_ITEM_CLOUD_ACCOUNT, APP_ITEM_CLOUD_SKIP,
    APP_ITEM_LAUNCH_CANCEL, APP_ITEM_LAUNCH_RETRY, APP_ITEM_LAUNCH_SKIP_CLOUD, APP_ITEM_LAUNCH_CLOSE,
    APP_ITEM_SET_START, APP_ITEM_SET_TARGET, APP_ITEM_SET_RENDERER, APP_ITEM_SET_TILES, APP_ITEM_SET_STORAGE,
    /* wave 4: game language (depots + Steamworks) */
    APP_ITEM_SET_LANGUAGE,
    /* custom covers */
    APP_ITEM_COVER, APP_ITEM_SET_SGDB, APP_ITEM_SET_SGDB_REMOVE,
    /* Epic Games account: settings row, then the rows of NAV_EPIC */
    APP_ITEM_SET_EPIC, APP_ITEM_EPIC_QR, APP_ITEM_EPIC_CODE, APP_ITEM_EPIC_CODE_ENTER, APP_ITEM_EPIC_CANCEL, APP_ITEM_EPIC_SYNC,
    APP_ITEM_EPIC_LOGOUT,
    /* "Konta" (NAV_ACCOUNTS, item 15): Konto Steam (then APP_ITEM_SET_EPIC opens Konto Epic Games) */
    APP_ITEM_ACCOUNT_STEAM,
    /* Ustawienia: "Synchronizuj biblioteki przy starcie" (ui-prefs v3; read once per start) */
    APP_ITEM_SET_SYNC,
    /* 2026-10-28: Szczegóły gry "Usuń kafelek…" (instead of "Utwórz kafelek" while the game has a tile), Ustawienia
     * "Pobierz wszystkie okładki" (cross again interrupts it) and "Wyczyść cache…" */
    APP_ITEM_TILE_REMOVE, APP_ITEM_SET_COVERS, APP_ITEM_SET_CACHE,
    /* 2026-10-29, local games stage 2 (docs/LOCAL_GAMES.md section 11): "Zarządzaj…" of a local game */
    APP_ITEM_META_SEARCH, APP_ITEM_META_RENAME, APP_ITEM_META_UNMATCH, APP_ITEM_LOCAL_COPY, APP_ITEM_LOCAL_MOVE, APP_ITEM_LOCAL_DELETE,
    /* GOG account (docs/GOG.md): settings / "Konta" row, then the rows of NAV_GOG */
    APP_ITEM_SET_GOG, APP_ITEM_GOG_LAN, APP_ITEM_GOG_CODE, APP_ITEM_GOG_CODE_ENTER, APP_ITEM_GOG_CANCEL, APP_ITEM_GOG_SYNC,
    APP_ITEM_GOG_LOGOUT,
    /* Ustawienia: "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md) */
    APP_ITEM_SET_DATA,
    /* Ustawienia: "Okładki SteamGridDB dla GOG i Epic" (ui-prefs v4; docs/GAME_COVERS.md "SteamGridDB dla gier spoza Steam") */
    APP_ITEM_SET_SGDB_AUTO,
    /* Ustawienia: "Pokaż zakładkę DLC i inne" (ui-prefs v5, 2026-10-30; the tab is hidden by default) */
    APP_ITEM_SET_DLC_TAB,
    /* Ustawienia: "Język aplikacji / App language" (docs/I18N.md; ui-lang.txt): Systemowy / Polski / English */
    APP_ITEM_SET_APP_LANGUAGE,
    /* Ustawienia: "Dźwięki interfejsu" (ui-prefs v6, docs/UI_SOUNDS.md) and "Wersja" (version + build, nothing to change) */
    APP_ITEM_SET_SOUNDS, APP_ITEM_SET_VERSION,
    /* Night 2026-11-15 P3: "Zarządzaj…" -> "Resetuj Windows…" (confirmed; docs/WINDOWS_RESET.md) */
    APP_ITEM_WINDOWS_RESET,
    /* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): "Zarządzaj…" of an installed Steam game -> "DLC…" (APP_MENU_DLC: one row per
     * DLC, AppMenuItem.index = UiDlcList entry; a state row while the list loads / failed / is empty) and "Ścieżka Steam" */
    APP_ITEM_DLC, APP_ITEM_STEAM_PATH, APP_ITEM_DLC_ENTRY, APP_ITEM_DLC_STATUS,
    /* Night 2026-11-15 L3 "Moje presety" (docs/GAME_PRESETS.md). APP_MENU_PRESETS: one row per preset (index = UiPresets entry;
     * cross opens APP_MENU_PRESET) or a state row, "Zapisz jako mój preset…", "Odłącz od presetu" (when the game uses one),
     * "Eksportuj ustawienia gry…", "Importuj z pliku…". APP_MENU_PRESET: "Użyj dla tej gry", "Zaktualizuj z ustawień tej gry",
     * "Zmień nazwę…", "Eksportuj do pliku…", "Usuń preset…". APP_MENU_PRESET_EXPORT: one row per drive (index = UiTarget).
     * APP_MENU_PRESET_IMPORT: one row per file found (index = UiPresets file) or a state row. */
    APP_ITEM_PRESET_ENTRY, APP_ITEM_PRESET_STATUS, APP_ITEM_PRESET_SAVE, APP_ITEM_PRESET_UNLINK, APP_ITEM_PRESET_EXPORT_GAME,
    APP_ITEM_PRESET_IMPORT, APP_ITEM_PRESET_APPLY, APP_ITEM_PRESET_UPDATE, APP_ITEM_PRESET_RENAME, APP_ITEM_PRESET_EXPORT,
    APP_ITEM_PRESET_DELETE, APP_ITEM_PRESET_TARGET, APP_ITEM_PRESET_FILE, APP_ITEM_PRESET_FILES_STATUS,
    /* 2026-12-13: Ustawienia "Runtime" (APP_MENU_RUNTIME: "Pobierz runtime", "Napraw (pełne sprawdzenie)", "Przerwij pobieranie") and
     * "Aktualizacja aplikacji" (APP_MENU_UPDATE: "Sprawdź teraz", "Zainstaluj X", "Przywróć X", "Przerwij instalację",
     * "Uruchom ponownie teraz"); the failed launch screen offers "Pobierz runtime" when the runtime is missing */
    APP_ITEM_SET_RUNTIME, APP_ITEM_SET_UPDATE, APP_ITEM_RT_DOWNLOAD, APP_ITEM_RT_REPAIR, APP_ITEM_RT_CANCEL,
    APP_ITEM_UPD_CHECK, APP_ITEM_UPD_INSTALL, APP_ITEM_UPD_ROLLBACK, APP_ITEM_UPD_CANCEL, APP_ITEM_UPD_RESTART,
    APP_ITEM_LAUNCH_RUNTIME,
    APP_ITEM_SET_CDN,
    APP_ITEM_OFFLINE, APP_ITEM_OFFLINE_SCAN, APP_ITEM_OFFLINE_FILE, APP_ITEM_OFFLINE_STATUS,
    /* Runtime .37 (docs/PERF_OVERLAY.md, ui-perf.bin): Ustawienia "Limit klatek (domyślny)", "Nakładka wydajności: róg", "…: rozmiar" */
    APP_ITEM_SET_FPS_LIMIT, APP_ITEM_SET_HUD_CORNER, APP_ITEM_SET_HUD_SIZE,
    /* 1.4.3 UX round (docs/APP_NAVIGATION.md "Ustawienia"): a group of Ustawienia (index = APP_GROUP_*), "Aktualizacje gier" (opens
     * Aktualizacje), "Klawisze po Create + trójkąt" and "Zapisy w chmurze" (defaults of every game, ui-perf.bin v2), and on Konta
     * "Serwery pobierania" under each account (index = PROVIDER_*: NAV_CDN of that provider) */
    APP_ITEM_SET_GROUP, APP_ITEM_SET_GAME_UPDATES, APP_ITEM_SET_SWITCH_KEYS, APP_ITEM_SET_CLOUD, APP_ITEM_ACCOUNT_CDN,
    APP_ITEM_REPORT_PROBLEM, APP_ITEM_REPORT_WORKS,
    APP_ITEM_SET_HZ,   /* 1.4.4: "Wyjście 120 Hz" of Domyślne ustawienia gier (ui-hz.bin) */
    APP_ITEM_MEMFIX_YES, APP_ITEM_MEMFIX_NO,   /* 1.4.5: the result screen's memory fix question (UiLaunch.memory_fix ASK) */
    APP_ITEM_SET_LIGHTBAR,   /* 1.4.5: Ogólne > "Podświetlenie pada" (ui-ext.bin, docs/LIGHT_BAR.md) */
    APP_ITEM_SET_LAN_WEB,   /* 1.4.5: "Dostęp przez sieć" of Biblioteka i pobieranie (docs/LAN_ACCESS.md; this run only) */
    APP_ITEM_SET_THEME,
    APP_ITEM_ONLINE, APP_ITEM_ONLINE_ROW,
    APP_ITEM_VALVE_ROW, APP_ITEM_VALVE_AUTO, APP_ITEM_VALVE_CHECK, APP_ITEM_VALVE_CANCEL,
    APP_ITEM_SET_FAMILY,
    APP_ITEM_BRANCH, APP_ITEM_BRANCH_ROW, APP_ITEM_BRANCH_STATUS,
    APP_ITEM_COUNT
};
/* Groups of Ustawienia (NAV_SETTINGS rows; NAV_SETTINGS_GROUP shows AppShell.settings_group). Accounts live on Konta only. */
enum { APP_GROUP_GENERAL, APP_GROUP_LIBRARY, APP_GROUP_GAMES, APP_GROUP_RUNTIME, APP_GROUP_APP, APP_GROUP_COUNT };
/* Pomoc (NAV_DETAIL rows; NAV_HELP_PAGE shows AppShell.help_topic, its rows = paragraphs; APP_HELP_CONTROLS is the button legend). */
enum { APP_HELP_CONTROLS, APP_HELP_ACCOUNTS, APP_HELP_INSTALL, APP_HELP_LOCAL, APP_HELP_OFFLINE, APP_HELP_PROFILES, APP_HELP_PERF,
       APP_HELP_RUNTIME, APP_HELP_MOVE, APP_HELP_CLOUD, APP_HELP_RESET, APP_HELP_TROUBLE, APP_HELP_COUNT };
#define APP_HELP_REPORT APP_HELP_COUNT
#define APP_HELP_ROWS (APP_HELP_COUNT+1u)
#define APP_HELP_PARAGRAPHS 8u   /* paragraphs of a topic at most */
/* Name of a group / a help topic (app language, UI thread), "" when invalid. */
const char *app_shell_settings_group_label(unsigned group);
const char *app_shell_help_title(unsigned topic);
/* Paragraphs of a help topic (app language, UI thread): count (0 for APP_HELP_CONTROLS and invalid), texts into out. */
unsigned app_shell_help_paragraphs(unsigned topic,const char *out[APP_HELP_PARAGRAPHS]);
/* Interface sound of a frame (AppActions.sound, docs/UI_SOUNDS.md): the cursor moved to another element (any list, grid,
 * carousel, keyboard or dialog button; scrolling the "Opis" text too), or a tab changed (library L1/R1 or the "Zakładka"
 * menu row, details "Informacje" | "Opis"). A tab change wins over a move in the same frame. */
enum { APP_SOUND_NONE, APP_SOUND_MOVE, APP_SOUND_TAB };
/* Tab "Opis" of the details (docs/GAME_DESCRIPTIONS.md section 5): the list of NAV_GAME has APP_DESC_ROWS rows and stays on
 * the middle one; up/down (D-pad, left stick, with repeat) scroll APP_DESC_STEP lines, L2/R2 APP_DESC_PAGE lines. */
#define APP_DESC_ROWS 3u
#define APP_DESC_STEP 2
#define APP_DESC_PAGE 10
#define APP_SHELL_LANGUAGE_ROW 1 /* settings have the "Język gier" row (ui_screens_system.c description) */
/* Controls editor rows (NAV_PROFILE, "Profil gry" -> Sterowanie): 7 value rows, then UI_BIND_COUNT bindings. Dead zones
 * and rumble reach runtimes with the deadzone capability (0.2.0-ps5steam.4, docs/GAME_PAD.md section 6). */
enum { APP_PROFILE_MODE, APP_PROFILE_PRESET, APP_PROFILE_MOUSE, APP_PROFILE_SPEED, APP_PROFILE_DEADZONE, APP_PROFILE_TRIGGER,
       APP_PROFILE_RUMBLE, APP_PROFILE_FIXED };
#define APP_PROFILE_ROWS (APP_PROFILE_FIXED + UI_BIND_COUNT)
/* Runtime .5 rows (docs/GAME_PAD.md section 8): logical numbers after the bindings, shown after "Siła wibracji" and only when
 * the installed runtime declares ds_extras (triggers, light bar) / input_switch (the keys of the in-game switch, which is always
 * on since 2026-10-30: no "Przełączanie w grze" row). Without them the visible rows are exactly the logical rows 0..APP_PROFILE_ROWS-1. */
/* Runtime .19 (docs/RUNTIME_INTEGRATION_19.md): "Gracze" after them, only when the runtime declares players4. */
enum { APP_PROFILE_TRIGGER_RUMBLE = APP_PROFILE_ROWS, APP_PROFILE_TRIGGER_RESISTANCE, APP_PROFILE_LIGHT_BAR,
       APP_PROFILE_SWITCH_PRESET, APP_PROFILE_PLAYERS, APP_PROFILE_PAD_SWITCH, APP_PROFILE_ALL_ROWS };
#define APP_PROFILE_IS_BINDING(row) ((row) >= APP_PROFILE_FIXED && (row) < APP_PROFILE_ROWS)
/* "Profil gry" hub rows (NAV_GAME_PROFILE). */
enum { APP_GP_EXECUTABLE, APP_GP_ARGUMENTS, APP_GP_WORKDIR, APP_GP_GRAPHICS, APP_GP_DDRAW, APP_GP_CONTROLS, APP_GP_RUNTIME, APP_GP_CLOUD,
       APP_GP_STEAM, APP_GP_LANGUAGE /* "Język gry" (2026-10-28) */, APP_GP_WINDOWS_LANGUAGE,
       APP_GP_PRESETS /* "Moje presety" (night 2026-11-15 L3): shown only with UiModel.preset_feature (app_shell_game_profile_rows) */,
       APP_GP_CONFIG, APP_GP_ROWS };
/* Runtime options rows (NAV_RUNTIME): display and runtime values, "Własne kanały Wine" (a text row, NAV_TEXT), then
 * UI_ENV_MAX environment variables. */
enum { APP_RT_DESKTOP, APP_RT_SCALING, APP_RT_VIEW, APP_RT_FPS, APP_RT_CPU, APP_RT_THREADS, APP_RT_SHARED_INPUT, APP_RT_FAST_CLOCK,
       APP_RT_WINE_DEBUG, APP_RT_WINE_CHANNELS, APP_RT_ENV };
#define APP_RT_ROWS (APP_RT_ENV + UI_ENV_MAX)
#define APP_RT_TEXT_ROW(row) ((row) >= APP_RT_WINE_CHANNELS && (row) < APP_RT_ROWS)   /* cross opens the keyboard, square clears */
/* Runtime .19 rows (docs/RUNTIME_INTEGRATION_19.md): logical numbers after the environment rows, shown after "Szybki zegar (TSC)"
 * and only when the installed runtime declares audio_surround / refresh_120 / overlay / memory_guard. Without them the visible
 * rows are exactly the logical rows 0..APP_RT_ROWS-1 (app_shell_runtime_rows / app_shell_runtime_logical). */
enum { APP_RT_AUDIO = APP_RT_ROWS, APP_RT_REFRESH, APP_RT_OVERLAY, APP_RT_GUARD, APP_RT_NO_FRAME, APP_RT_CHILDREN /* runtime .23 */,
       APP_RT_DXVK /* runtime .23: "DXVK" (C37, capability dxvk3) */,
       APP_RT_FPS_LIMIT /* runtime .37: "Limit klatek" (capability hud; docs/PERF_OVERLAY.md) */,
       APP_RT_D3DX /* 1.2.8: "Natywny D3DX" (docs/D3DX_NATIVE.md; the app's own, every runtime): shown after the environment rows */,
       APP_RT_SUD /* 1.4.5: "Denuvo: bezpośrednie wywołania" (docs/DENUVO.md; PW_ line, every runtime): after "Natywny D3DX" */,
       APP_RT_CPU_CORES /* 1.4.5: "Rdzenie CPU" (PW_ line, every runtime): last */,
       APP_RT_ALL_ROWS };
/* NAV_PICK lists the game's .exe files, its folders or its languages ("Język gry"); row 0 = Automatycznie. */
enum { APP_PICK_NONE, APP_PICK_EXECUTABLE, APP_PICK_WORKDIR, APP_PICK_LANGUAGE, APP_PICK_WINDOWS_LANGUAGE };
/* NAV_TEXT edits the launch arguments or one environment variable (UI_PTEXT_* field). Errors: PROSPERO_ENV_* for
 * a variable, APP_TEXT_ARGS_ERROR + PROSPERO_ARGS_* for the arguments. */
#define APP_TEXT_ARGS_ERROR 100
#define APP_TEXT_KEY_ERROR 200   /* NAV_TEXT of the SteamGridDB key: not 16..64 letters/digits */
#define APP_TEXT_CODE_ERROR 300  /* NAV_TEXT of the Epic authorization code: not 32 hexadecimal characters */
#define APP_TEXT_EMPTY_ERROR 400 /* NAV_TEXT "Wyszukaj dane gry…": nothing to search for */
#define APP_TEXT_GOG_ERROR 301   /* NAV_TEXT of the GOG code: not a GOG login address / code (app_shell_gog_code_valid) */
#define APP_TEXT_WINE_ERROR 500  /* NAV_TEXT "Własne kanały Wine": not [a-z0-9_+-,]{1,95} (prospero_winedebug_check) */
#define APP_TEXT_FIND_ERROR 600
#define APP_SPEED_MIN 100u
#define APP_SPEED_MAX 20000u
#define APP_DEADZONE_MAX 50u   /* GAME_DEADZONE_MAX: stick and trigger dead zones */
#define APP_RUMBLE_MAX 100u
/* 2026-10-28: "Wyczyść cache" (Ustawienia), "Usuń kafelek" (Szczegóły gry), "Zaloguj się do Steam / Epic Games" before an
 * installed game of a signed-out platform starts (its button opens Konto Steam / Konto Epic Games). */
enum { APP_CONFIRM_NONE, APP_CONFIRM_UNINSTALL, APP_CONFIRM_CANCEL, APP_CONFIRM_EPIC_LOGOUT, APP_CONFIRM_CLEAR_CACHE, APP_CONFIRM_TILE_REMOVE,
       APP_CONFIRM_SIGN_IN, APP_CONFIRM_LOCAL_DELETE /* "Usuń grę…" of a local game */, APP_CONFIRM_GOG_LOGOUT,
       APP_CONFIRM_DATA_CLEAN /* Ustawienia: "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md) */,
       APP_CONFIRM_WINDOWS_RESET /* Zarządzaj… -> "Resetuj Windows…" (docs/WINDOWS_RESET.md) */,
       APP_CONFIRM_PRESET_DELETE /* Moje presety -> "Usuń preset…" (AppShell.preset_index; docs/GAME_PRESETS.md) */,
       /* 2026-12-13: download the runtime (a game started without it, or "Pobierz runtime"), install the update found (with its
        * notes), roll back to the backup, restart after an install / rollback (opens by itself once per AppShell.update_seen) */
       APP_CONFIRM_RUNTIME, APP_CONFIRM_RUNTIME_AUTO, APP_CONFIRM_UPDATE_INSTALL, APP_CONFIRM_UPDATE_ROLLBACK, APP_CONFIRM_UPDATE_RESTART,
       APP_CONFIRM_VALVE, APP_CONFIRM_VALVE_FALLBACK, APP_CONFIRM_VALVE_WORK,
       APP_CONFIRM_CONFIG_DELETE, APP_CONFIRM_CONFIG_RESTORE, APP_CONFIRM_CONFIG_ORIGINAL, APP_CONFIRM_BRANCH };
#define APP_CONFIRM_IS_CONFIG(k) ((k)>=APP_CONFIRM_CONFIG_DELETE&&(k)<=APP_CONFIRM_CONFIG_ORIGINAL)
#define APP_CONFIRM_IS_SYSTEM(kind) ((kind) >= APP_CONFIRM_RUNTIME && (kind) <= APP_CONFIRM_VALVE_WORK)
/* A game cannot start without a runtime the app can download (UiModel.system): the start asks to download it instead. */
int app_shell_runtime_needed(const UiModel *model);
/* "Runtime" / "Aktualizacja aplikacji" values (app language, UI thread): state, progress or the reason of a failure. */
void app_shell_runtime_text(const UiModel *model,char *out,size_t capacity);
void app_shell_update_text(const UiModel *model,char *out,size_t capacity);
/* 1.4.3 (docs/RUNTIME_FETCH.md "Postęp na każdym ekranie"): the runtime job as one line for the top bar of every screen, the Play
 * row and the launch screen - phase, percent and bytes ("Pobieranie runtime'u 42% · 195 MB / 487 MB"); where the room is short
 * compact 1 ("Runtime 42% · 195 MB / 487 MB"), 2 ("Runtime 42%") - and its end: ready / failed for UI_RT_ENDED_MS (UiModel.system_rt_ended), the restart it needs until
 * the restart. Returns APP_RT_LINE_* (NONE: out ""); *fraction (may be NULL) = 0..1 of a stage with bytes, else -1. UI thread. */
/* RECOVER (1.4.3 review): the install failed after its commit point - the reason and the restart that recovers (never "ready"). */
enum { APP_RT_LINE_NONE, APP_RT_LINE_RUNNING, APP_RT_LINE_READY, APP_RT_LINE_RESTART, APP_RT_LINE_FAILED, APP_RT_LINE_RECOVER };
int app_shell_runtime_line(const UiModel *model,int compact,char *out,size_t capacity,float *fraction);
/* 1 when the restart the runtime asks for is the recovery of an install that failed after its commit (UiSysUpdate.rt_end_*). */
int app_shell_runtime_recover(const UiModel *model);
/* Short reason of a failure class (UI_SYSERR_*; OTHER with the code). */
void app_shell_system_error(int error_class,int code,char *out,size_t capacity);
/* Buttons of the confirmation dialog: 3 for "Odinstaluj…" / "Usuń grę…" ("Nie", "Usuń grę", "Usuń grę i dane"; focus 2 =
 * UI_REMOVE_PURGE), else 2 ("Nie", yes). app_shell_list_count gives it for NAV_CONFIRM (navigation moves over them). */
#define APP_CONFIRM_REMOVE_CHOICES 3u
unsigned app_shell_confirm_choices(int confirm_kind);
/* Value of the "Język aplikacji" row for a preference ("auto" / "pl" / "en"), from the i18n catalogue (UI thread). */
void app_shell_app_language_text(const char *preference,char *out,size_t capacity);
/* Size for the settings value and the cleanup dialog: "2,4 GB", "512 MB" (1024-based, decimal comma). */
void app_shell_size_text(uint64_t bytes,char out[32]);
typedef struct { uint8_t item, enabled, index; } AppMenuItem;   /* index: APP_ITEM_DLC_ENTRY's UiDlcList entry */

#define APP_KEY_QUEUE 32u     /* USB keyboard events per frame (more are dropped) */
typedef struct {
    int startup_checked,fetch_pending,focus_after_load;
    uint32_t load_moves,load_accepts;
    int focus_account_after_check;
    uint32_t account_moves,account_accepts;
    int qr_pending;
    char qr_previous_attempt[33];
    SearchEditor search;
    int search_active;
    uint32_t library_selected;
    int detail_valid;
    GameDetails detail;
    /* ---- UI 2.0 (Navigation.ui2) ---- */
    uint32_t game_appid;      /* subject of NAV_GAME, game menus, NAV_INSTALL, NAV_CONFIRM */
    int menu_kind;            /* APP_MENU_* of NAV_CONTEXT */
    AppMenuItem items[APP_MENU_MAX];
    unsigned item_count;      /* rows of the current NAV_GAME / NAV_CONTEXT list */
    unsigned branch_index;
    int confirm_kind;         /* APP_CONFIRM_* */
    uint32_t confirm_appid;
    OfflineRow offline_pick;     /* nonzero ID while choosing an offline install target */
    int install_move;         /* NAV_INSTALL chooses a move destination */
    uint32_t grid_appid;      /* game under the grid focus (kept across tab/sort/search) */
    uint32_t restore_appid;   /* focus this game again once it is found */
    unsigned restore_frames;
    int catalog_requested;    /* the Start screen asked for the library once per sign-in */
    /* ---- WP-J2 ---- */
    unsigned bind_slot;       /* NAV_KEYS edits this binding (0..UI_BIND_COUNT-1) */
    uint32_t launch_seen;     /* UiLaunch.session already shown */
    uint32_t cloud_seen;      /* UiCloud.revision of a decision already shown */
    /* ---- wave 4 review fixes ---- */
    uint32_t launch_fail_seen;/* UiLaunch.session whose failure was already shown */
    int menu_start;           /* NAV_CONTEXT library menu opened from the Start carousel */
    int live_requested;       /* a saved library was refreshed once in this sign-in (licence gates) */
    /* ---- "Profil gry" ---- */
    int pick_kind;            /* APP_PICK_* shown by NAV_PICK */
    unsigned text_field;      /* UI_PTEXT_ARGUMENTS or UI_PTEXT_ENV + slot edited by NAV_TEXT */
    TextEditor text;
    /* ---- Konto Epic Games ---- */
    int epic_code_view;       /* NAV_EPIC shows the authorization-code fallback (its QR and "Wpisz kod…") */
    /* ---- "Synchronizuj biblioteki przy starcie" (item 7) ---- */
    int start_sync;           /* -1 preferences not known yet, 0 off, 1 on: read once per start (a later change applies next time) */
    int start_sync_steam;     /* Steam's library was synced (or loaded from the network) in this run */
    int start_sync_epic;      /* the Epic sync of this start was asked for (or Epic synced anyway) */
    /* ---- 2026-10-29: game descriptions and local games stage 2 ---- */
    int desc_open;            /* NAV_GAME shows the tab "Opis" (L1/R1 switch "Informacje" | "Opis", 2026-10-30) */
    int desc_moves;           /* tab "Opis": lines scrolled so far (+ down); the screen applies the change, clamped */
    uint32_t desc_epoch;      /* tab "Opis" opened again: the screen starts at its top */
    unsigned desc_menu_focus; /* the menu row of "Informacje", given back when the tab closes */
    int install_local;        /* NAV_INSTALL chooses the destination of a local game's move */
    /* ---- Konto GOG ---- */
    int gog_code_view;        /* NAV_GOG shows the typed-code fallback (the login QR and "Wpisz kod…") */
    int start_sync_gog;       /* the GOG sync of this start was asked for */
    /* ---- USB keyboard (docs/TEXT_INPUT.md): typed keys of this frame, used and wiped by the next update ---- */
    KbdEvent keys[APP_KEY_QUEUE];
    unsigned key_count;
    unsigned run_index;       /* L2: AppMenuItem.index of the row being run */
    unsigned config_row;      /* line in the delete/restore dialog */
    char config_find[65];
    /* ---- night 2026-11-15 L3 "Moje presety" ---- */
    unsigned preset_index;    /* UiPresets entry of APP_MENU_PRESET, its rename keyboard and its delete question */
    int preset_export;        /* APP_MENU_PRESET_EXPORT writes: 0 the game's settings, 1 the preset of preset_index */
    /* ---- 2026-12-13: app update ---- */
    uint32_t valve_seen; int valve_work;
    uint32_t update_seen;     /* UiSysUpdate.restart_seq whose restart question was shown */
    unsigned cdn_provider;    /* selected provider in Download servers */
    uint32_t stale_seen;      /* UiModel.system_stale handled (the install question asked again) */
    char confirm_version[16]; /* APP_CONFIRM_UPDATE_INSTALL: version and SHA-256 of the update the question shows (sent as they are) */
    char confirm_sha256[65];
    uint8_t confirm_repair;   /* APP_CONFIRM_RUNTIME: the full repair ("Napraw") instead of the download */
    unsigned gp_hold_row;     /* "Profil gry": APP_GP_* + 1 of the held left/right (its repeats act on that row only), 0 none */
    /* ---- 1.4.3 UX round ---- */
    unsigned settings_group;  /* APP_GROUP_* shown by NAV_SETTINGS_GROUP */
    unsigned help_topic;      /* APP_HELP_* shown by NAV_HELP_PAGE */
    uint8_t report_mode,report_include_name,report_name_available;
    unsigned items_view;      /* view items[] were built for (a screen under a dialog draws its rows only when they are its own) */
    /* ---- 1.4.3: runtime progress on every screen ---- */
    uint8_t runtime_attempted, runtime_informed; /* automatic download and its dialog: once per process */
    uint32_t runtime_for;     /* the game whose Play / failed launch started the runtime download (its launch screen follows the job), 0 none */
    uint32_t runtime_seq;     /* UiSysUpdate.rt_end_seq when runtime_for asked: only a later end is that job's (ready / failed) */
} AppShell;
/* The library shortcut and Settings badge share the same lifetime. */
int app_shell_runtime_reminder(const AppShell *shell,const UiModel *model);

/* 1.4.3: the launch screen of a game whose start failed for a missing / damaged runtime follows the runtime job started for it
 * (AppShell.runtime_for) or running now: APP_RT_LINE_* to show there, NONE when the screen shows its plain failure. */
int app_shell_launch_runtime(const AppShell *shell,const UiModel *model);

typedef struct {
    int sort_mode;uint32_t sort_appid;
    int query_set;char query[SEARCH_MAX_BYTES+1];
    int network_mode,hide_login,hide_library,cancel_network,page_delta,filter,logout;
    int initial_catalog;       /* confirmed by the result of dispatching network_mode */
    /* ---- UI 2.0 ---- */
    UiIntent intents[APP_INTENT_MAX];
    unsigned intent_count;
    int jump;                 /* -1/+1: L2/R2 letter jump from the grid focus (ui_bridge_jump) */
    int notice;               /* UI_NOTICE_* to show (refused action), 0 none */
    int focus_first;          /* library grid focus back to the first entry (new query) */
    int settings_tile;        /* -1/+1: previous/next start tile, then save (UI 2.0 settings) */
    /* "Profil gry": a text field applied (ui_bridge_profile_text), 0 none */
    unsigned text_field;
    uint32_t text_appid;
    char text[TEXT_EDITOR_BYTES+1];
    int sound;                /* APP_SOUND_*: played by the frame loop while "Dźwięki interfejsu" is on */
} AppActions;

uint32_t app_shell_cover_appid(const AppShell *shell,const Navigation *nav,const NetworkStatus *network);
void app_shell_init(AppShell *shell);
/* USB keyboard events for the next app_shell_update(_ui): typed text goes to the open keyboard (search, NAV_TEXT field),
 * Enter applies, Esc cancels; in the UI 2.0 library a typed character opens the search with it (docs/TEXT_INPUT.md). */
void app_shell_keys(AppShell *shell,const KbdEvent *keys,unsigned count);
/* Legacy controller (Navigation.ui2 == 0); same as app_shell_update_ui with no model. */
AppActions app_shell_update(AppShell *shell,Navigation *nav,const Navigation *before,const NetworkStatus *network);
/* Both controllers; model (UI 2.0 data from ui_bridge) is required when nav->ui2. */
AppActions app_shell_update_ui(AppShell *shell,Navigation *nav,const Navigation *before,const NetworkStatus *network,
                               const UiModel *model);
void app_shell_network_result(AppShell *shell,const AppActions *actions,int result);
/* Rows of the current UI 2.0 list view (feed nav_list before nav_update). Konto Steam (NAV_LOGIN): its buttons,
 * APP_LOGIN_BUTTONS with "Synchronizuj bibliotekę" (APP_LOGIN_SYNC) while signed in, else 4. */
int app_shell_updates_enabled(const UiModel *model,unsigned row);
unsigned app_shell_list_count(const AppShell *shell,const Navigation *nav,const UiModel *model);
/* Refresh rows and focus from a new model before input or drawing, without dispatching actions. */
void app_shell_refresh_ui(AppShell *shell,Navigation *nav,const UiModel *model);
/* Konto Steam (docs/STEAM_LIBRARY_SYNC.md): buttons 0..3 (2x2: sign in, check, library/cancel, sign out), then the full-width
 * "Synchronizuj bibliotekę" row while the account is signed in (app_shell_steam_sync_row). */
#define APP_LOGIN_SYNC 4u
#define APP_LOGIN_BUTTONS 5u
int app_shell_steam_sync_row(const UiModel *model);
/* A Steam library sync may start now (signed in, the worker idle, no sync or automatic retry pending). */
int app_shell_steam_sync_ready(const NetworkStatus *network);
/* Konto Steam's sync row: label and its value ("Trwa…", "Ponów", "", ...); value may be "". Never NULL. */
const char *app_shell_steam_sync_label(const UiModel *model,char *value,size_t capacity);
/* AppID shown by the current/underlying UI 2.0 game view (detail request), 0 none. */
uint32_t app_shell_game(const AppShell *shell,const Navigation *nav);
/* Text of a menu row in the app language (catalogue, UI thread) (dynamic for favourite/sort/tab); value may be
 * "" (right-aligned secondary text). Never NULL. */
const char *app_shell_item_label(const AppShell *shell,const UiModel *model,unsigned index,char *value,size_t capacity);
/* Name of a library tab ("Wszystkie", ...), "" when invalid. */
const char *app_shell_tab_label(int tab);
/* Controls editor row (logical APP_PROFILE_*): label (app language), value text into value ("" none). Never NULL. */
const char *app_shell_profile_row(const UiModel *model,unsigned row,char *value,size_t capacity);
/* Visible rows of the controls editor for the installed runtime, and the logical row of a visible one (APP_PROFILE_ALL_ROWS
 * past the end). */
unsigned app_shell_profile_rows(const UiModel *model);
unsigned app_shell_profile_logical(const UiModel *model,unsigned visible);
/* Rows of the "Profil gry" hub the game shows (app_shell_game_profile_shown), and the logical row (APP_GP_*) of a visible one
 * (APP_GP_ROWS past the end) / the visible number of a logical row (APP_GP_ROWS when hidden). */
unsigned app_shell_game_profile_rows(const UiModel *model);
unsigned app_shell_game_profile_logical(const UiModel *model,unsigned visible);
unsigned app_shell_game_profile_visible(const UiModel *model,unsigned row);
/* 1.4.3 (docs/GAME_PROFILES.md "Wiersze według dostawcy"): the profile is provider-neutral. "Emulacja Steam" only for Steam
 * games and local games whose last check found steam_api imports or Steamworks (or with a choice already made), "Synchronizacja
 * z chmurą" not for local games (no cloud), "Moje presety" only with the build's presets op; every other row for every game. */
int app_shell_game_profile_shown(const UiModel *model,unsigned row);
/* Provider of the profile's game for its provider-specific texts: PROVIDER_STEAM/EPIC/GOG/LOCAL (an unknown id: LOCAL, the
 * generic wording). */
unsigned app_shell_profile_provider(const UiProfileEdit *profile);
/* The launch-arguments keyboard restores the detected arguments with square (Steam's launch options, or arguments a check
 * stored): the hint and the action share this condition (Epic/GOG store none: square does nothing there). */
int app_shell_args_restorable(const UiProfileEdit *profile);
/* "Profil gry" hub (logical row APP_GP_*) and runtime options rows: label, value into value ("" none). Never NULL. */
const char *app_shell_game_profile_row(const UiModel *model,unsigned row,char *value,size_t capacity);
const char *app_shell_runtime_row(const UiModel *model,unsigned row,char *value,size_t capacity);
/* Runtime .37 "Limit klatek": the value of a GAME_FPS_LIMIT_* (GLOBAL names Ustawienia's default), and the next one in the cycle
 * (GLOBAL, off, 30, 40 only with 120 Hz output, 60; backwards with step). */
void app_shell_fps_limit_text(const UiModel *model,unsigned limit,char *value,size_t capacity);
unsigned app_shell_fps_limit_next(unsigned limit,int refresh_120,unsigned step);
/* 1.4.4: 1 when a launch of the game in the editor outputs 120 Hz - the installed runtime declares refresh_120 and the row's
 * effective value (the game's choice, or Ustawienia's for Domyślne) is on; 40 fps is offered and kept only then. */
int app_shell_profile_120(const UiModel *m);
/* Row enabled (CPU only for 32-bit or unknown executables, pickers need the installed files). */
int app_shell_runtime_row_enabled(const UiModel *model,unsigned row);
/* Visible "Opcje runtime" rows for the installed runtime, and the logical row (APP_RT_*) of a visible one (APP_RT_ALL_ROWS past
 * the end). */
unsigned app_shell_runtime_rows(const UiModel *model);
unsigned app_shell_runtime_logical(const UiModel *model,unsigned visible);
/* PROVIDER_* the player has to sign in to before appid starts (its platform's account is not known), -1 none. */
int app_shell_sign_in_needed(const NetworkStatus *network,const UiModel *model,uint32_t appid);
/* Short state (app language) of a Home tile (UI_TILE_*, "" unknown) and its full sentence for the details screen. */
const char *app_shell_tile_text(int tile);
const char *app_shell_tile_line(int tile);
/* Rows of NAV_PICK for a kind (Automatycznie + the listed files/folders/languages). */
const char *app_shell_windows_language(const UiModel *model,unsigned row);
unsigned app_shell_pick_count(const UiModel *model,int kind);
/* Row of the current choice in NAV_PICK (0 = automatic or not listed). */
unsigned app_shell_pick_current(const UiModel *model,int kind);
/* NAV_META rows: the results of the search of the game on screen (0 while searching / failed). */
unsigned app_shell_meta_rows(const AppShell *shell,const UiModel *model);
/* NAV_COVER rows: the picker's candidates, then "Przywróć okładkę Steam". */
unsigned app_shell_cover_rows(const UiModel *model);
/* Row of the picker's "Szukaj inną nazwą…" card (a game outside Steam, a SteamGridDB key saved, the listing ended; the
 * last row, after "Przywróć okładkę"), or -1 when the picker has none. */
int app_shell_cover_search_row(const UiModel *model);
/* Label (app language) of a picker candidate kind (UI_PICK_KIND_*). */
const char *app_shell_cover_kind_label(int kind);
/* 1 when typed is an Epic authorization code: 32 hexadecimal characters, surrounding spaces/quotes and case tolerated
 * (epic_auth_code_normalize; app_shell has no link dependency on it). */
int app_shell_epic_code_valid(const char *typed);
/* 1 when typed looks like what GOG's login gives (the same rules as gog_auth_code_extract, no link dependency): the
 * redirect address https://embed.gog.com|www.gog.com/on_login_success?...code=<code>... or the bare code; code 16..256
 * characters of [A-Za-z0-9_-] (%XX decoded in the address); surrounding spaces/quotes tolerated. */
int app_shell_gog_code_valid(const char *typed);
/* Text (app language) of the NAV_TEXT error of the editor ("" none). */
const char *app_shell_text_error(const AppShell *shell);
/* Key picker (NAV_KEYS): binding and label of key index (< NAV_KEY_MAX),
 * index of a binding (-1 when not on the picker). Keys NAV_KEY_COUNT..NAV_KEY_MAX-1 are the runtime .6 mouse values
 * (side buttons, wheel notches): app_shell_key_count shows them only for a runtime with UI_RUNTIME_CAP_MOUSE_WHEEL. */
uint16_t app_shell_key_binding(unsigned index);
const char *app_shell_key_label(unsigned index);
int app_shell_key_index(uint16_t binding);
unsigned app_shell_key_count(const UiModel *model);   /* NAV_KEY_COUNT, or NAV_KEY_MAX with the mouse_wheel capability */
/* Display text of a binding ("Spacja", "Mysz: lewy", "—" none, "VK 0x5B"). */
void app_shell_binding_label(uint16_t binding,char *out,size_t capacity);
#endif
