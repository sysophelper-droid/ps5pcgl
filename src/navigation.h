/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_NAVIGATION_H
#define PS5PCGL_NAVIGATION_H
#include <stdint.h>

/* Logical buttons (InputSample.buttons, Navigation.pressed). The first six
 * values are logged and stay stable; the rest are the UI 2.0 button map
 * (docs/UI_2.md section 2, DESIGN_E_G section 4). */
enum { NAV_UP=1, NAV_DOWN=2, NAV_LEFT=4, NAV_RIGHT=8, NAV_ACCEPT=16, NAV_BACK=32,
       NAV_TRIANGLE=64, NAV_SQUARE=128, NAV_L1=256, NAV_R1=512, NAV_L2=1024, NAV_R2=2048,
       NAV_L3=4096, NAV_R3=8192, NAV_OPTIONS=16384, NAV_CREATE=32768, NAV_TOUCHPAD=65536 };
#define NAV_DIRECTION_MASK 15u
#define NAV_BUTTON_MASK 0x1fff0u /* every non-direction button */
/* View numbers are logged (navigation.focus result): append only. */
enum { NAV_MENU, NAV_DETAIL, NAV_EXIT, NAV_NETWORK, NAV_SETTINGS, NAV_LOGIN, NAV_LICENSES, NAV_LOGOUT,
       NAV_CONNECTION, NAV_GAME, NAV_STORAGE, NAV_SEARCH,
       NAV_MAIN_MENU, NAV_CONTEXT, NAV_INSTALL, NAV_DOWNLOADS, NAV_CONFIRM,
       NAV_PROFILE, NAV_KEYS, NAV_CLOUD, NAV_LAUNCH,
       /* "Profil gry": hub, executable/folder picker, runtime options, text keyboard */
       NAV_GAME_PROFILE, NAV_PICK, NAV_RUNTIME, NAV_TEXT,
       /* custom cover picker (Szczegóły gry -> Okładka…) */
       NAV_COVER,
       /* Ustawienia -> Konto Epic Games (QR login, authorization code, sync, logout) */
       NAV_EPIC,
       /* Konta: the sign-in choice (Steam, Epic Games); no provider is required (item 15) */
       NAV_ACCOUNTS,
       /* "Wyszukaj dane gry…" of a local game: the store search results (docs/LOCAL_GAMES.md section 11) */
       NAV_META,
       /* Ustawienia / Konta -> Konto GOG (LAN page login with two QR codes, typed code, sync, logout; docs/GOG.md) */
       NAV_GOG, NAV_UPDATES, NAV_CDN,
       /* 1.4.3 UX round: Ustawienia is a list of groups (NAV_SETTINGS), each group its own list (AppShell.settings_group);
        * Pomoc (NAV_DETAIL) is a list of topics, a topic its own page (AppShell.help_topic; rows = paragraphs) */
       NAV_SETTINGS_GROUP, NAV_HELP_PAGE, NAV_REPORT, NAV_CONFIG_FILES, NAV_CONFIG_LINES, NAV_VIEW_COUNT };
_Static_assert(NAV_VIEW_COUNT <= 64, "Navigation.visited is a 64-bit mask");
#define NAV_HISTORY_LIMIT 8
/* Start (NAV_MENU) focus: tiles 0..NAV_START_TILES-1, carousel NAV_CAROUSEL_FOCUS+i. */
#define NAV_START_TILES 5u
enum { NAV_TILE_LIBRARY, NAV_TILE_DOWNLOADS, NAV_TILE_ACCOUNT, NAV_TILE_SETTINGS, NAV_TILE_HELP };
#define NAV_CAROUSEL_FOCUS 16u
#define NAV_CAROUSEL_LIMIT 16u
/* Options main menu (NAV_MAIN_MENU) entries, in display order. */
enum { NAV_MAIN_LIBRARY, NAV_MAIN_DOWNLOADS, NAV_MAIN_ACCOUNT, NAV_MAIN_CONNECTION, NAV_MAIN_SETTINGS,
       NAV_MAIN_HELP, NAV_MAIN_EXIT, NAV_MAIN_COUNT };
#define NAV_GRID_LIMIT 20000u     /* library entries addressable by the grid focus */
#define NAV_LIST_LIMIT 40u        /* rows of a list view (menus, actions, targets, queue, "Sterowanie": >= APP_PROFILE_ALL_ROWS) */
#define NAV_DIAGNOSTIC_FOCUS_MAX 4095u
/* On-screen key picker (NAV_KEYS, profile mapping editor): fixed grid of NAV_KEY_COUNT keys, plus one row of the runtime .6
 * mouse values (side buttons, wheel) up to NAV_KEY_MAX when the installed runtime has them (nav_keys). */
#define NAV_KEY_COUNT 66u
#define NAV_KEY_MAX 72u
#define NAV_KEY_COLUMNS 11u
/* UI 2.0 Settings list rows (NAV_SETTINGS when ui2). */
enum { NAV_SET_START, NAV_SET_TARGET, NAV_SET_RENDERER, NAV_SET_TILES, NAV_SET_STORAGE, NAV_SET_COUNT };
typedef struct { uint32_t view,focus; } NavFrame;
/* buttons: NAV_* bits, x/y: left stick (0..255, 128 centre). The layout is
 * the original 4-field one on purpose (positional initialisers in harnesses);
 * raw masks, right stick and analog triggers stay in PadContext. */
typedef struct { uint32_t buttons; unsigned char x, y; int connected; } InputSample;
typedef struct {
    uint32_t connected, armed, previous, held_direction, selected, view, exit_choice;
    uint32_t moves, accepts, backs, disconnections, reconnections, exit_requested;
    uint32_t axis_direction, ever_connected, repeats;
    uint64_t repeat_at;
    uint32_t focus[NAV_VIEW_COUNT],depth,library_rows,network_native;
    uint64_t visited;        /* bit per view (1ull<<view): its focus was remembered */
    NavFrame history[NAV_HISTORY_LIMIT];
    /* UI 2.0 */
    uint32_t pressed;        /* non-direction buttons pressed in the last nav_update (L2/R2 also repeat);
                              * on list views also NAV_LEFT/NAV_RIGHT (value rows, with key repeat) */
    uint32_t actions;        /* presses of buttons other than accept/back/directions */
    uint32_t grid_count, grid_columns, carousel_count, carousel_focus, list_count;
    uint32_t held_shoulder;  /* NAV_L2/NAV_R2 held for fast scrolling */
    uint64_t shoulder_at;
    /* 0 = legacy renderer.c controller (2x3 Start grid, 8-row library list,
     * only cross/circle), the default of nav_init and the fallback when the
     * UI 2.0 resources cannot be created; 1 = UI 2.0 (nav_set_ui2). */
    uint32_t ui2;
    uint32_t list_owner;     /* view whose row count list_count holds (set by nav_list) */
    uint32_t key_count;      /* keys of the picker (NAV_KEY_COUNT..NAV_KEY_MAX, 0 = NAV_KEY_COUNT; set by nav_keys) */
} Navigation;

void nav_init(Navigation *state);
/* Switches the controller model (0 legacy, 1 UI 2.0); returns to Start. */
void nav_set_ui2(Navigation *state,int enabled);
int nav_update(Navigation *state, const InputSample *sample, uint64_t now_ms);
/* Detect buttons and stick input (including repeats) without consuming the sample. */
int nav_sample_active(const Navigation *state, const InputSample *sample);
void nav_open(Navigation *state,unsigned view);
void nav_replace(Navigation *state,unsigned view);
void nav_back(Navigation *state);
void nav_library_rows(Navigation *state,unsigned count);
/* Layout of the UI 2.0 views, set every frame before nav_update; focus is
 * clamped to the new bounds. columns 1..16, count <= NAV_GRID_LIMIT. */
void nav_grid(Navigation *state,unsigned count,unsigned columns);
void nav_carousel(Navigation *state,unsigned count);
void nav_list(Navigation *state,unsigned count);
/* Keys of the key picker: NAV_KEY_COUNT, or up to NAV_KEY_MAX with the runtime .6 mouse row (clamped to that range). */
void nav_keys(Navigation *state,unsigned count);
/* Moves the current view's focus (grid index, list row, Start item). */
void nav_focus(Navigation *state,unsigned focus);
/* Same for a view that is not current (e.g. the grid under a menu): updates
 * its remembered focus and its history frame; current view = nav_focus. */
void nav_focus_view(Navigation *state,unsigned view,unsigned focus);
unsigned nav_current_focus(const Navigation *state);
/* Focus for navigation.focus diagnostics: 0 on the keyboard, capped at 4095. */
unsigned nav_diagnostic_focus(const Navigation *state);
const char *nav_title(unsigned view);
/* 1 for views drawn by the UI 2.0 draw list (every view since WP-J2; the
 * legacy controller never asks), 0 for invalid numbers. */
int nav_view_is_v2(unsigned view);
/* 1 for UI 2.0 overlays (menus/dialogs) drawn above the previous view. */
int nav_view_is_overlay(unsigned view);
/* View below the current one in the history (Start when none). */
unsigned nav_parent_view(const Navigation *state);
#endif
