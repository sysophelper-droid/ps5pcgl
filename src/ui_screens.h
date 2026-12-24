/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_SCREENS_H
#define PS5PCGL_UI_SCREENS_H
#include <stdint.h>
#include "app_shell.h"
#include "draw_list.h"
#include "font_atlas.h"
#include "navigation.h"
#include "settings_store.h"
#include "ui_model.h"
#include "ui_widgets.h"
/* UI 2.0 screens on the draw list (docs/UI_2.md section 3): Start (carousel
 * + tiles), Library grid (virtualised, smooth scroll, letter overlay),
 * Game details, install/move dialog, game/library menu (square), main menu
 * (Options), confirmation, downloads queue, top bar, hint bar and toasts.
 *
 * Virtualisation: the grid records only the rows that intersect the
 * viewport; ui_view_request asks the bridge for those rows plus the next
 * one (<= UI_WINDOW_MAX entries) and ui_view_covers lists the covers to
 * fetch in priority order (focused, visible, next row). Any library size up
 * to NAV_GRID_LIMIT (20 000) costs the same per frame.
 *
 * Animation is time based (ui_anim_*): grid/carousel scroll UI_ANIM_SCROLL_MS,
 * focus zoom UI_ANIM_FOCUS_MS, letter overlay; UiFrameResult.animating (UI_ANIMATING_* bits) tells
 * the loop to keep drawing. Pure recording: no IO, no allocation.
 *
 * WP-J2 (ui_screens_system.c): every remaining view - Konto Steam (QR on the
 * draw list), Wylogowanie, Połączenie, Diagnostyka sieci, Diagnostyka zapisu,
 * Ustawienia, Pomoc (button legend), Zakończenie, search keyboard, control
 * profile editor + key picker, Steam Cloud decision dialog and the launch
 * screen - so UI 2.0 never falls back to renderer.c. */

/* Library grid geometry (virtual 1920x1080 canvas). */
#define UI_GRID_COLUMNS UI_COVER_GRID_COLUMNS
#define UI_GRID_X 216
#define UI_GRID_TOP 236          /* top of the first row when not scrolled */
#define UI_GRID_CLIP_TOP 212
#define UI_GRID_CLIP_BOTTOM 958
#define UI_GRID_STEP_X (UI_COVER_GRID_W + UI_COVER_GRID_GAP_X)
#define UI_GRID_STEP_Y (UI_COVER_GRID_H + UI_COVER_GRID_GAP_Y)
#define UI_GRID_SNAP_ROWS 3      /* scrolls longer than this jump instead of easing */
/* Start carousel */
#define UI_CAROUSEL_X UI_MARGIN_X
#define UI_CAROUSEL_Y 232
#define UI_CAROUSEL_VISIBLE 5
#define UI_COVER_PICK_VISIBLE 6  /* cover picker cards on screen (NAV_COVER) */
#define UI_LETTER_MS 700         /* letter overlay after L2/R2 */
#define UI_DESC_LINES_MAX 1024u  /* wrapped lines of one full description shown in the tab "Opis" (a longer text is cut) */
/* Transitions between views (item 60, docs/GPU_RENDERER.md "Pozycja 60"), only when UiFrameInput.transitions
 * is set (the Vulkan backend; the CPU build snaps as before): a new screen fades in from
 * UI_TRANSITION_SCREEN_FROM opacity and slides up from UI_TRANSITION_SCREEN_DY pixels; an opened
 * overlay (menu, dialog) fades in from 0 over its parent and slides up UI_TRANSITION_OVERLAY_DY.
 * Closing an overlay (back to the view under it) snaps. Cubic ease-out on UiFrameInput.now (time
 * injected: deterministic in tests); offsets are whole pixels (glyphs land on whole pixels), no
 * scaling (crisp text on both backends). */
#define UI_TRANSITION_SCREEN_MS 180
#define UI_TRANSITION_OVERLAY_MS 140
#define UI_TRANSITION_SCREEN_FROM 0.35f
#define UI_TRANSITION_SCREEN_DY 24.0f
#define UI_TRANSITION_OVERLAY_DY 16.0f
enum { UI_TRANSITION_NONE = 0, UI_TRANSITION_SCREEN = 1, UI_TRANSITION_OVERLAY = 2 };

typedef struct {
    UiAnim grid;       /* first visible grid row (fractional) */
    UiAnim carousel;   /* first visible carousel card */
    UiAnim zoom;       /* focus zoom 0..1 */
    UiAnim list;       /* first visible downloads row */
    uint32_t view, focus;
    uint64_t letter_at;
    int initialized;
    /* Details tab "Opis" (docs/GAME_DESCRIPTIONS.md section 5): line starts of the full description as wrapped for the screen
     * (of desc_appid / desc_revision), the first line shown and the AppShell scroll already applied. */
    uint32_t desc_appid, desc_revision, desc_epoch;
    int desc_applied, desc_top;
    unsigned desc_lines;
    uint16_t desc_line[UI_DESC_LINES_MAX + 1];
    /* Transition (ui_screen_draw): the view drawn last (and its parent when an overlay), the running one. */
    uint32_t shown_view, shown_parent;
    int shown_valid, transition;
    uint64_t transition_at;
} UiViewState;

typedef int (*UiCoverLookup)(const void *context, uint32_t appid, uint32_t *texture); /* COVER_* */
/* High-resolution cover of a kind (COVER_KIND_DETAIL/CAROUSEL/HERO): COVER_*, texture when READY. */
typedef int (*UiLargeCoverLookup)(const void *context, uint32_t appid, int kind, uint32_t *texture);

typedef struct {
    DrawList *dl;
    const FontAtlas *atlas;
    const Navigation *nav;
    const AppShell *shell;
    const UiModel *model;
    UiCoverLookup cover;          /* may be NULL: placeholders */
    const void *cover_context;
    const char *build;
    uint64_t now;                 /* monotonic ms */
    int controller;               /* 0: show "connect a controller" */
    /* WP-J2: data of the account, connection, diagnostics and settings
     * screens (the same structures the legacy renderer reads). NULL draws
     * "Brak danych" states. */
    const NetworkStatus *network;
    const SettingsStatus *settings;
    unsigned settings_draft;      /* start tile being chosen (legacy numbering 0..4) */
    uint64_t wall_seconds;        /* UTC seconds (QR code validity) */
    /* High-resolution covers (details, carousel, hero background); NULL: thumbnails only. Context = cover_context. */
    UiLargeCoverLookup cover_large;
    int transitions;              /* 1: animate view changes (UI_TRANSITION_*); 0: snap (CPU backend) */
    const IssueReportView *report;
    unsigned startup_theme;       /* synchronous choice until ui-ext.bin reaches the model */
    uint32_t forest_texture;      /* 0 if unavailable */
} UiFrameInput;
typedef struct { int missing, errors, animating; } UiFrameResult;

void ui_view_init(UiViewState *view);
/* Before a bridge sync: follows the focus (scroll and zoom
 * targets) and fills the bridge request (library window, game, storage). */
void ui_view_request(UiViewState *view, const Navigation *nav, const AppShell *shell, const UiModel *model,
                     uint64_t now, UiViewRequest *out);
/* Covers wanted this frame, focused first: returns the count (<= capacity). */
unsigned ui_view_covers(const UiViewState *view, const Navigation *nav, const AppShell *shell, const UiModel *model,
                        uint32_t *appids, unsigned capacity);
/* The game in focus (its screen, the focused grid tile or carousel card), 0 none: the light bar's colour (docs/LIGHT_BAR.md). */
uint32_t ui_view_focus_game(const Navigation *nav, const AppShell *shell, const UiModel *model);
/* High-resolution covers wanted this frame, priority first (details cover, its hero background, the focused
 * carousel card, the visible cards): returns the count (<= capacity). */
unsigned ui_view_large_covers(const UiViewState *view, const Navigation *nav, const AppShell *shell, const UiModel *model,
                              UiLargeWant *wants, unsigned capacity);
/* L2/R2 jump happened: show the letter overlay. */
void ui_view_letter(UiViewState *view, uint64_t now);
/* A visible login screen (including under an overlay) needs wall-clock redraws. */
int ui_view_login_clock(const Navigation *nav, const UiModel *model);
/* Visible grid rows [first, last] for a scroll position and entry count. */
void ui_grid_rows(float scroll, uint32_t total, uint32_t *first, uint32_t *last);
/* Scroll target (rows) keeping `focus` visible: the focused row on top,
 * clamped so the last row ends at the bottom. */
float ui_grid_target(uint32_t focus, uint32_t total);

/* Start tile labels of the settings store numbering (0..4) as UI 2.0 shows
 * them, and the next/previous UI 2.0 choice (Biblioteka, Konto Steam,
 * Ustawienia; the other legacy values open the library). */
const char *ui_start_tile_label(unsigned tile);
unsigned ui_start_tile_step(unsigned tile, int direction);
/* Fixed Polish texts of the launch flow (UI_LAUNCH_E_*, UI_OUTCOME_*), "" invalid. */
const char *ui_launch_error_text(int error);
/* Preparation stage label (UI_LAUNCH_STAGE_*), "" none/invalid. */
const char *ui_launch_stage_text(int stage);
const char *ui_launch_outcome_text(int outcome);
/* Pobieranie, square button of a queue row: "Wznów" (paused), "Ponów" (failed:
 * state UNKNOWN), else "Wstrzymaj". */
const char *ui_download_square_hint(const UiDownload *download);
/* Short name of a local download phase (UI_LOCAL_*) for the top bar, "" for none. */
const char *ui_download_local_text(int local);
/* Cancel confirmation of a queue operation (UiDownload.op, DownloadOp; 0 =
 * unknown, treated as a download): title, what happens, confirm button. */
void ui_cancel_texts(int op, const char **title, const char **body, const char **button);
/* Profile editor: cross hint of a row ("" when cross does nothing there,
 * e.g. speed and dead zone change only with left/right; a damaged profile
 * offers "Przywróć domyślne"). */
const char *ui_profile_cross_hint(const UiProfileEdit *profile, unsigned row);
/* Profile editor: the note under a row's help text ("" = none): the mode or the installed runtime ignores the row. */
const char *ui_profile_runtime_note(const UiModel *m, unsigned row);

/* Records the current view (nav->view must satisfy nav_view_is_v2): 0, or
 * -1 with errno EINVAL. Overlays draw their parent view underneath. A view
 * change starts a transition (UI_TRANSITION_*), drawn when in->transitions. */
int ui_screen_draw(UiViewState *view, const UiFrameInput *in, UiFrameResult *out);
#endif
