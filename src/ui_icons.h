/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_ICONS_H
#define PS5PCGL_UI_ICONS_H
#include "draw_list.h"
#include "ui_theme.h"
#include <stdint.h>
/* DualSense button marks drawn as vectors on the draw list (no font glyphs,
 * any size, identical on the CPU and GPU backends). Letters on L1/R1/... are a
 * tiny built-in stroke font made of capsules and arcs. Task 61 rule: hints
 * show only native button marks plus a short action text. */

typedef enum {
    UI_ICON_NONE = 0,
    UI_ICON_CROSS,
    UI_ICON_CIRCLE,
    UI_ICON_TRIANGLE,
    UI_ICON_SQUARE,
    UI_ICON_L1,
    UI_ICON_R1,
    UI_ICON_L2,
    UI_ICON_R2,
    UI_ICON_L3,
    UI_ICON_R3,
    UI_ICON_OPTIONS,
    UI_ICON_CREATE,
    UI_ICON_TOUCHPAD,
    UI_ICON_PS,
    UI_ICON_DPAD,            /* all directions */
    UI_ICON_DPAD_UP,
    UI_ICON_DPAD_DOWN,
    UI_ICON_DPAD_LEFT,
    UI_ICON_DPAD_RIGHT,
    UI_ICON_DPAD_VERTICAL,   /* up + down */
    UI_ICON_DPAD_HORIZONTAL, /* left + right */
    UI_ICON_LEFT_STICK,
    UI_ICON_RIGHT_STICK,
    UI_ICON_COUNT
} UiIcon;

/* Styles: MONO = light symbol on a dark disc (theme default), COLOR = the
 * PlayStation symbol colours (face buttons; other marks as MONO), INVERSE =
 * dark symbol on a light disc (focused element). DISABLED is a flag. */
#define UI_ICON_STYLE_MONO 0
#define UI_ICON_STYLE_COLOR 1
#define UI_ICON_STYLE_INVERSE 2
#define UI_ICON_STYLE_DISABLED 0x100
#define UI_ICON_SIZE_MIN 8.0f
#define UI_ICON_SIZE_MAX 512.0f

#define UI_ALIGN_LEFT 0   /* x is the left edge */
#define UI_ALIGN_RIGHT 1  /* x is the right edge */
#define UI_ALIGN_CENTER 2 /* x is the centre */
#define UI_HINT_LIMIT 8   /* hints per bar */

typedef struct {
    UiIcon icons[2];   /* second may be UI_ICON_NONE (e.g. L1 + R1 "Zakładki") */
    const char *label; /* short Polish action text, NULL for icon only */
} UiHint;

/* Width of the icon box for a box height of `size`; -1 when invalid. */
float ui_icon_width(UiIcon icon, float size);
/* Draws the icon in the box (x, y, ui_icon_width(icon, size), size).
 * 0, or -1 with errno ENOSPC (list full) or EINVAL (icon/style/size, or the
 * box out of range after the current transform). */
int ui_icon_draw(DrawList *dl, const UiPalette *colors, UiIcon icon, float x, float y, float size, int style);
/* Stable identifier ("cross", "l1", ...) for logs/tests, NULL if invalid. */
const char *ui_icon_id(UiIcon icon);
/* Polish button name for help screens ("Krzyżyk", "Kółko", ...), NULL if invalid. */
const char *ui_icon_label(UiIcon icon);

/* Platform logos (item 66, docs/LIBRARY_PROVIDERS.md): simplified own vector shapes inspired by the marks, never
 * bitmaps of trademarks - Steam: wheel with a piston rod, Epic: shield with an "E", GOG: rhombus with a "G", local
 * install: disk. provider = PROVIDER_* of game_id.h (0..3). Kept apart from UiIcon (controller marks of the hint bar
 * and help). ui_provider_logo draws the logo on its disc in the box (x, y, size, size) with the icon styles (MONO,
 * INVERSE, COLOR = MONO, DISABLED flag); ui_provider_badge draws the cover badge: the light symbol on a translucent
 * dark disc (grid, carousel). 0, or -1 with errno EINVAL/ENOSPC as ui_icon_draw. */
int ui_provider_logo(DrawList *dl, const UiPalette *colors, unsigned provider, float x, float y, float size, int style);
int ui_provider_badge(DrawList *dl, const UiPalette *colors, unsigned provider, float x, float y, float size);
/* Stable identifier ("steam", "epic", "gog", "local") and Polish label ("Steam", "Epic Games", "GOG",
 * "Instalacja lokalna"); NULL for an unknown provider. */
const char *ui_provider_id(unsigned provider);
const char *ui_provider_label(unsigned provider);

struct FontAtlas;
/* Hint row: [icon][icon] label   [icon] label ... at height UI_HINT_BAR_HEIGHT
 * (y = top of the row), icons UI_HINT_ICON_SIZE, labels in the small role.
 * count <= UI_HINT_LIMIT. *width (optional) receives the row width. Returns
 * the number of glyphs missing from the font (0 = all present) or -1 with
 * errno ENOSPC (list full) or EINVAL (arguments, or the row out of range
 * after the current transform). Measure only: pass dl == NULL. */
int ui_hint_bar(DrawList *dl, const UiPalette *colors, const UiHint *hints, unsigned count, const struct FontAtlas *atlas, float x, float y,
                int align, int style, float *width);
#endif
