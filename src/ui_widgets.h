/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_WIDGETS_H
#define PS5PCGL_UI_WIDGETS_H
#include <stddef.h>
#include <stdint.h>
#include "draw_list.h"
#include "font_atlas.h"
#include "ui_icons.h"
#include "ui_theme.h"
/* UI 2.0 widgets (docs/UI_2.md section 3): small, stateless helpers that
 * record theme-consistent elements into a DrawList. Every helper takes a
 * UiCanvas that accumulates the number of glyphs missing from the font
 * (ui.renderer code 15, never fatal), list errors and whether something is
 * animating (the frame loop keeps redrawing while `animating` is set).
 * Untrusted text (game names) always goes through ui_text_fit/ui_text_wrap:
 * unsupported characters become '?', long text is shortened with an
 * ellipsis, nothing is ever logged. No allocation, no IO. */

typedef struct {
    DrawList *dl;
    const FontAtlas *atlas;
    uint64_t now;      /* monotonic ms (animations) */
    int missing;       /* glyphs missing from the font (sum) */
    int errors;        /* rejected primitives (EINVAL/ENOSPC) */
    int animating;     /* UI_ANIMATING_* bits: the frame changes with time, redraw again */
    const UiPalette *colors;
} UiCanvas;
/* UiCanvas.animating / UiFrameResult.animating: MOTION a transition (ui_anim_step, letter
 * overlay) drawn at the display rate; AMBIENT a slow periodic change (caret blink, spinner,
 * indeterminate bar) the loop may draw at a lower rate (ui_render_frame_gap_us). */
enum { UI_ANIMATING_AMBIENT = 1, UI_ANIMATING_MOTION = 2 };

/* ---- text ---- */
float ui_text(UiCanvas *c, int role, const char *text, float x, float baseline, uint32_t rgb);
float ui_text_alpha(UiCanvas *c, int role, const char *text, float x, float baseline, DlColor color);
/* align UI_ALIGN_LEFT/RIGHT/CENTER around x; returns the width. */
float ui_text_aligned(UiCanvas *c, int role, const char *text, float x, float baseline, int align, uint32_t rgb);
/* Untrusted single line, cut with an ellipsis at max_width. */
float ui_text_fit(UiCanvas *c, int role, const char *text, float x, float baseline, float max_width, uint32_t rgb);
/* Word wrap into at most max_lines lines (last one cut with an ellipsis);
 * returns the number of lines drawn. Works on untrusted text. */
int ui_text_wrap(UiCanvas *c, int role, const char *text, float x, float baseline, float max_width, int max_lines,
                 float line_height, uint32_t rgb);
float ui_text_measure(const UiCanvas *c, int role, const char *text); /* 0 on error */
/* Line starts (byte offsets) of a long multi-line text word-wrapped at max_width: '\n' ends a line, a line too wide breaks
 * after its last space (inside a word when it has none). Linear in the text (the game descriptions: up to 16 KiB); untrusted
 * UTF-8 measured with '?' for missing glyphs. Returns the line count (at most max; a longer text is cut there), starts[count]
 * = the end of the text. A line is text[starts[i]..starts[i+1]) without its trailing '\n' and spaces (ui_text_line). */
unsigned ui_text_layout(const UiCanvas *c, int role, const char *text, float max_width, uint16_t *starts, unsigned max);
/* Draws line i of a ui_text_layout (cut with an ellipsis at max_width). */
void ui_text_line(UiCanvas *c, int role, const char *text, const uint16_t *starts, unsigned i, float x, float baseline, float max_width,
                  uint32_t rgb);

/* ---- formatting (active language, i18n_bytes / i18n_duration / i18n_number) ---- */
/* "512 MB", "12,3 GB", "1,2 TB"; bytes 0 -> "0 B". */
void ui_format_bytes(uint64_t bytes, char out[32]);
/* "45 s", "12 min", "1 h 05 min"; seconds UINT32_MAX -> "nieznany". */
void ui_format_duration(uint32_t seconds, char out[32]);
/* "3,4 MB/s"; 0 -> "—". */
void ui_format_rate(uint64_t bytes_per_second, char out[32]);
/* Count with a Polish noun form: 1 gra, 2 gry, 5 gier (n "gra/gry/gier"). */
/* Count with the noun of a plural key whose forms use {number} (the count with thousands grouped: "20 000 gier"). */
void ui_format_plural(unsigned key, uint32_t count, char out[48]);

/* ---- shapes ---- */
void ui_background(UiCanvas *c, unsigned theme, uint32_t forest_texture);
void ui_scrim(UiCanvas *c, float alpha);
void ui_panel(UiCanvas *c, DlRect r, float radius, uint32_t rgb, float alpha);
/* Focus ring around r (accent outline + glow). */
void ui_focus_ring(UiCanvas *c, DlRect r, float radius);
/* List row / button: label left, value right (both optional). enabled 0
 * draws muted text. Returns the row height used (r.h). */
void ui_button(UiCanvas *c, DlRect r, const char *label, const char *value, int focused, int enabled);
/* fraction 0..1, or < 0 for unknown (animated indeterminate stripe). */
void ui_progress(UiCanvas *c, DlRect r, float fraction, uint32_t rgb);
void ui_spinner(UiCanvas *c, float cx, float cy, float radius);
/* Rounded label (status badge); returns its width. */
float ui_badge(UiCanvas *c, float x, float y, const char *text, uint32_t text_rgb, uint32_t fill_rgb, float alpha);
/* Toast near the bottom centre. */
void ui_toast(UiCanvas *c, const char *text);
/* Centred title + body (+ spinner) for empty/loading/error states. */
void ui_message(UiCanvas *c, DlRect area, const char *title, const char *body, int spinner);

/* ---- cover card ----
 * texture: DL texture id of a READY cover (0 = none). state: COVER_*.
 * Draws the image or a generated placeholder (initial letter of the name).
 * focused scales the card by UI_FOCUS_SCALE*zoom (zoom 0..1 animation). */
void ui_cover(UiCanvas *c, DlRect r, uint32_t texture, int state, const char *name, float radius);

/* ---- hint bar ----
 * Footer at UI_HINT_BAR_Y: divider, hints right-aligned (icons + short
 * labels only, max UI_HINT_LIMIT), build id at the left (muted). */
void ui_hints(UiCanvas *c, const UiHint *hints, unsigned count, const char *build);

/* ---- time-based easing (smooth scroll, focus zoom) ---- */
typedef struct {
    float value, from, to;
    uint64_t start;
    uint32_t duration; /* ms */
    int active;
} UiAnim;
/* Moves towards target over duration (cubic ease-out); snap 1 jumps. */
void ui_anim_set(UiAnim *a, float target, uint64_t now, uint32_t duration_ms, int snap);
/* Current value; sets UI_ANIMATING_MOTION in *animating (if non-NULL) while running. */
float ui_anim_step(UiAnim *a, uint64_t now, int *animating);
#endif
