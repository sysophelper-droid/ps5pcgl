/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): UI 2.0 widgets: text measure and wrap, buttons, lists | Kontrolki UI 2.0: pomiar i zawijanie tekstu, przyciski, listy */
#include "ui_widgets.h"
#include "cover_image.h"
#include "i18n.h"
#include <stdio.h>
#include <string.h>

static void account(UiCanvas *c, int rc)
{
    if (rc < 0) ++c->errors;
    else c->missing += rc;
}
static DlColor rgb(uint32_t v) { return dl_rgb(v); }

/* ---------- text ---------- */
float ui_text_alpha(UiCanvas *c, int role, const char *text, float x, float baseline, DlColor color)
{
    if (!c || !text) return 0.0f;
    float advance = 0.0f;
    account(c, dl_text(c->dl, c->atlas, role, text, x, baseline, color, &advance));
    return advance;
}
float ui_text(UiCanvas *c, int role, const char *text, float x, float baseline, uint32_t color)
{
    return ui_text_alpha(c, role, text, x, baseline, rgb(color));
}
float ui_text_measure(const UiCanvas *c, int role, const char *text)
{
    if (!c || !text) return 0.0f;
    int w = font_atlas_text_width(c->atlas, role, text);
    return w < 0 ? 0.0f : (float)w;
}
float ui_text_aligned(UiCanvas *c, int role, const char *text, float x, float baseline, int align, uint32_t color)
{
    float w = ui_text_measure(c, role, text);
    float left = align == UI_ALIGN_RIGHT ? x - w : align == UI_ALIGN_CENTER ? x - 0.5f * w : x;
    (void)ui_text(c, role, text, left, baseline, color);
    return w;
}
float ui_text_fit(UiCanvas *c, int role, const char *text, float x, float baseline, float max_width, uint32_t color)
{
    if (!c || !text) return 0.0f;
    float advance = 0.0f;
    if (dl_text_fit(c->dl, c->atlas, role, text, x, baseline, max_width, rgb(color), &advance)) ++c->errors;
    return advance;
}
/* Width of text[0..length) (untrusted, measured with '?' for missing glyphs). */
static float prefix_width(const UiCanvas *c, int role, const char *text, size_t length)
{
    char buffer[FONT_TEXT_LIMIT];
    if (length >= sizeof(buffer)) length = sizeof(buffer) - 1;
    memcpy(buffer, text, length);
    buffer[length] = 0;
    return ui_text_measure(c, role, buffer);
}
static int text_wrap(UiCanvas *c, int role, const char *text, float x, float baseline, float max_width, int max_lines,
                     float line_height, uint32_t color);
int ui_text_wrap(UiCanvas *c, int role, const char *text, float x, float baseline, float max_width, int max_lines,
                 float line_height, uint32_t color)
{
    if (!c || !text || max_lines < 1) return 0;
    dl_text_capture_hold(1);   /* the capture of texts (tests) sees the whole text once, not its lines */
    int lines = text_wrap(c, role, text, x, baseline, max_width, max_lines, line_height, color);
    dl_text_capture_hold(-1);
    dl_text_capture_emit(text, lines < 0);
    return lines < 0 ? max_lines : lines;
}
/* ui_text_wrap; -1 when the last line was cut. */
static int text_wrap(UiCanvas *c, int role, const char *text, float x, float baseline, float max_width, int max_lines,
                     float line_height, uint32_t color)
{
    size_t total = strnlen(text, FONT_TEXT_LIMIT - 1);
    const char *p = text, *end = text + total;
    int lines = 0;
    while (p < end && lines < max_lines) {
        while (p < end && *p == ' ') ++p;
        if (p >= end) break;
        if (lines == max_lines - 1 || prefix_width(c, role, p, (size_t)(end - p)) <= max_width) {
            char rest[FONT_TEXT_LIMIT];
            size_t n = (size_t)(end - p);
            memcpy(rest, p, n);
            rest[n] = 0;
            int cut = prefix_width(c, role, p, n) > max_width;
            (void)ui_text_fit(c, role, rest, x, baseline + line_height * (float)lines, max_width, color);
            return cut ? -1 : lines + 1;
        }
        /* Longest prefix ending before a space that fits; else cut inside the word. */
        size_t best_space = 0, best_char = 0;
        const char *q = p;
        while (q < end) {
            const char *next = q;
            if (!font_utf8_next(&next)) break;
            size_t length = (size_t)(next - p);
            if (prefix_width(c, role, p, length) > max_width) break;
            best_char = length;
            if (next < end && *next == ' ') best_space = length;
            q = next;
        }
        size_t take = best_space ? best_space : best_char ? best_char : 1;
        char line[FONT_TEXT_LIMIT];
        memcpy(line, p, take);
        line[take] = 0;
        (void)ui_text_fit(c, role, line, x, baseline + line_height * (float)lines, max_width, color);
        p += take;
        ++lines;
    }
    return lines;
}

unsigned ui_text_layout(const UiCanvas *c, int role, const char *text, float max_width, uint16_t *starts, unsigned max)
{
    if (!c || !text || !starts || !max) return 0;
    size_t total = strnlen(text, UINT16_MAX);
    unsigned n = 0;
    size_t start = 0, space = 0;          /* space: byte after the last space of the line, 0 none */
    float width = 0.0f, at_space = 0.0f;  /* line width, and its width up to that space */
    const char *p = text, *end = text + total;
    starts[n++] = 0;
    while (p < end && *p) {
        const char *q = p;
        uint32_t code = font_utf8_next(&q);
        if (!code) break;
        size_t here = (size_t)(p - text), next = (size_t)(q - text);
        if (code == '\n') {
            if (n >= max) break;
            starts[n++] = (uint16_t)next; start = next; space = 0; width = 0.0f; p = q; continue;
        }
        const FontGlyph *g = font_atlas_glyph_or_fallback(c->atlas, role, code, NULL);
        float advance = g ? (float)g->advance : 0.0f;
        if (code == ' ') { width += advance; space = next; at_space = width; p = q; continue; }
        if (width + advance > max_width && here > start) {
            if (n >= max) break;
            size_t brk = space > start ? space : here;
            width = space > start ? width - at_space : 0.0f;
            starts[n++] = (uint16_t)brk; start = brk; space = 0;
        }
        width += advance; p = q;
    }
    starts[n] = (uint16_t)(p - text);
    return n;
}
void ui_text_line(UiCanvas *c, int role, const char *text, const uint16_t *starts, unsigned i, float x, float baseline, float max_width,
                  uint32_t color)
{
    if (!c || !text || !starts) return;
    size_t a = starts[i], b = starts[i + 1];
    while (b > a && (text[b - 1] == '\n' || text[b - 1] == ' ')) --b;
    if (b <= a) return;
    char line[FONT_TEXT_LIMIT];
    size_t n = b - a < sizeof(line) - 1 ? b - a : sizeof(line) - 1;
    memcpy(line, text + a, n);
    line[n] = 0;
    dl_text_capture_hold(1);   /* a line of untrusted data (descriptions), not a UI text */
    (void)ui_text_fit(c, role, line, x, baseline, max_width, color);
    dl_text_capture_hold(-1);
}

/* ---------- formatting ---------- */
void ui_format_bytes(uint64_t bytes, char out[32]) { (void)i18n_bytes(bytes, out, 32); }
void ui_format_duration(uint32_t seconds, char out[32]) { (void)i18n_duration(seconds, out, 32); }
void ui_format_rate(uint64_t rate, char out[32])
{
    if (!rate) { snprintf(out, 32, "—"); return; }
    char size[32];
    ui_format_bytes(rate, size);
    snprintf(out, 32, "%s/s", size);
}
void ui_format_plural(unsigned key, uint32_t n, char out[48])
{
    char number[24];
    (void)i18n_number(n, number, sizeof(number));
    I18N_FORMAT(out, 48, key, I18N_ARG_UINT("count", n), I18N_ARG_STR("number", number));
}

/* ---------- shapes ---------- */
static void rec(UiCanvas *c, int rc) { if (rc) ++c->errors; }
/* Stable positions from a fixed seed and monotonic time. Integer wrapping keeps
 * the motion smooth across long sessions. No state or per-frame allocation. */
static uint32_t snow_next(uint32_t *seed)
{
    *seed = *seed * 1664525u + 1013904223u;
    return *seed >> 8;
}
/* Ease into the quieter regions over 40 px instead of blinking at the boundary. */
static float snow_band(float point, float lo, float hi)
{
    float distance = point < lo ? lo - point : point > hi ? point - hi : 0;
    return distance < 40 ? 1 - distance * 0.025f : 0;
}
static void snowfall(UiCanvas *c)
{
    uint32_t seed = 2412;
    for (unsigned i = 0; i < 490; ++i) {
        float depth = (float)(snow_next(&seed) & 255u) / 255.0f;
        depth *= depth;
        unsigned speed = 22u + (unsigned)(59 * depth) + snow_next(&seed) % 13u;
        uint64_t phase = snow_next(&seed);
        float y = (float)((c->now * speed + phase) % 1120000u) * 0.001f - 20;
        float sway;
        dl_sincos((float)((c->now + phase) % 8000u) * 0.00078539816f, &sway, NULL);
        float x = (float)((c->now * 11u + snow_next(&seed)) % 1920000u) * 0.001f + (5 + 21 * depth) * sway;
        if (x < 0) x += 1920;
        if (x >= 1920) x -= 1920;
        float alpha = 0.27f + 0.52f * depth;
        /* Keep the header, footer and central text quiet. */
        float header = snow_band(y, 80, 238) + snow_band(y, 950, 1030);
        alpha *= 1 - 0.86f * snow_band(x, 105, 1815) * header;
        alpha *= 1 - 0.62f * snow_band(x, 530, 1300) * snow_band(y, 240, 835);
        rec(c, dl_circle(c->dl, x, y, 0.9f + 2.9f * depth, dl_rgba(0xfffcf6, alpha)));
    }
    c->animating |= UI_ANIMATING_AMBIENT;
}
void ui_background(UiCanvas *c, unsigned theme, uint32_t forest_texture)
{
    DlRect screen = dl_make_rect(0, 0, DL_VIRTUAL_WIDTH, DL_VIRTUAL_HEIGHT);
    rec(c, dl_gradient(c->dl, screen, 0, rgb(c->colors->background_top), rgb(c->colors->background_bottom)));
    if (theme == UI_THEME_CHRISTMAS) {
        if (forest_texture) rec(c, dl_image(c->dl, forest_texture, screen, dl_make_rect(0, 0, 1, 1), rgb(0xffffff), 0));
        snowfall(c);
    }
}
void ui_scrim(UiCanvas *c, float alpha)
{
    rec(c, dl_rect(c->dl, dl_make_rect(0, 0, DL_VIRTUAL_WIDTH, DL_VIRTUAL_HEIGHT), dl_rgba(c->colors->overlay, alpha)));
}
void ui_panel(UiCanvas *c, DlRect r, float radius, uint32_t color, float alpha)
{
    rec(c, dl_shadow(c->dl, dl_make_rect(r.x, r.y + UI_SHADOW_OFFSET_Y, r.w, r.h), radius, UI_SHADOW_SOFTNESS,
                     dl_rgba(c->colors->shadow, UI_ALPHA_SHADOW)));
    rec(c, dl_rounded_rect(c->dl, r, radius, dl_rgba(color, alpha)));
}
void ui_focus_ring(UiCanvas *c, DlRect r, float radius)
{
    float g = (float)UI_FOCUS_GAP + (float)UI_FOCUS_RING;
    DlRect ring = dl_make_rect(r.x - g, r.y - g, r.w + 2 * g, r.h + 2 * g);
    rec(c, dl_glow(c->dl, r, radius, UI_GLOW_SPREAD, dl_rgba(c->colors->accent, c->colors->glow)));
    rec(c, dl_bordered_rect(c->dl, ring, radius + g, dl_rgba(0, 0), UI_FOCUS_RING, rgb(c->colors->focus)));
}
void ui_button(UiCanvas *c, DlRect r, const char *label, const char *value, int focused, int enabled)
{
    if (focused) ui_focus_ring(c, r, UI_RADIUS_MEDIUM);
    rec(c, dl_rounded_rect(c->dl, r, UI_RADIUS_MEDIUM, rgb(focused ? c->colors->selected : c->colors->panel)));
    uint32_t ink = enabled ? c->colors->text : c->colors->muted;
    float baseline = r.y + 0.5f * r.h + 14.0f;
    float value_w = value && *value ? ui_text_measure(c, UI_FONT_SMALL, value) : 0.0f;
    if (label) (void)ui_text_fit(c, UI_FONT_BODY, label, r.x + 28, baseline, r.w - 56 - (value_w ? value_w + 24 : 0), ink);
    if (value_w) (void)ui_text_aligned(c, UI_FONT_SMALL, value, r.x + r.w - 28, baseline - 2, UI_ALIGN_RIGHT,
                                       c->colors->muted);
    if (!enabled) rec(c, dl_rounded_rect(c->dl, r, UI_RADIUS_MEDIUM, dl_rgba(c->colors->overlay, 0.25f)));
}
void ui_progress(UiCanvas *c, DlRect r, float fraction, uint32_t color)
{
    float radius = 0.5f * r.h;
    rec(c, dl_rounded_rect(c->dl, r, radius, dl_rgba(c->colors->overlay, 0.85f)));
    if (fraction >= 0.0f) {
        if (fraction > 1.0f) fraction = 1.0f;
        float w = r.w * fraction;
        if (w > 0.5f) rec(c, dl_rounded_rect(c->dl, dl_make_rect(r.x, r.y, w < r.h ? r.h : w, r.h), radius, rgb(color)));
        return;
    }
    /* Indeterminate: a third of the bar sweeping across. */
    float phase = (float)(c->now % 1200u) / 1200.0f, w = r.w / 3.0f;
    float x = r.x - w + (r.w + w) * phase;
    float left = x < r.x ? r.x : x, right = x + w > r.x + r.w ? r.x + r.w : x + w;
    if (right - left > 1.0f) rec(c, dl_rounded_rect(c->dl, dl_make_rect(left, r.y, right - left, r.h), radius, rgb(color)));
    c->animating |= UI_ANIMATING_AMBIENT;
}
void ui_spinner(UiCanvas *c, float cx, float cy, float radius)
{
    float turn = (float)(c->now % UI_ANIM_SPINNER_PERIOD_MS) / (float)UI_ANIM_SPINNER_PERIOD_MS * 6.2831853f;
    rec(c, dl_ring(c->dl, cx, cy, radius, 4, dl_rgba(c->colors->text, 0.12f)));
    rec(c, dl_arc(c->dl, cx, cy, radius, 4, turn, 4.2f, rgb(c->colors->accent), 1));
    c->animating |= UI_ANIMATING_AMBIENT;
}
float ui_badge(UiCanvas *c, float x, float y, const char *text, uint32_t text_rgb, uint32_t fill, float alpha)
{
    float w = ui_text_measure(c, UI_FONT_SMALL, text) + 28.0f;
    rec(c, dl_rounded_rect(c->dl, dl_make_rect(x, y, w, 36), 18, dl_rgba(fill, alpha)));
    (void)ui_text(c, UI_FONT_SMALL, text, x + 14, y + 27, text_rgb);
    return w;
}
void ui_toast(UiCanvas *c, const char *text)
{
    if (!text || !*text) return;
    float w = ui_text_measure(c, UI_FONT_BODY, text) + 64.0f;
    if (w > 1400.0f) w = 1400.0f;
    DlRect r = dl_make_rect(0.5f * (DL_VIRTUAL_WIDTH - w), 870, w, 72);
    ui_panel(c, r, UI_RADIUS_LARGE, c->colors->selected, 0.96f);
    rec(c, dl_rect(c->dl, dl_make_rect(r.x + 20, r.y + 18, 4, 36), rgb(c->colors->accent)));
    (void)ui_text_fit(c, UI_FONT_BODY, text, r.x + 40, r.y + 50, w - 64, c->colors->text);
}
void ui_message(UiCanvas *c, DlRect area, const char *title, const char *body, int spinner)
{
    float cx = area.x + 0.5f * area.w, y = area.y + 0.5f * area.h - (body ? 40.0f : 0.0f);
    if (spinner) { ui_spinner(c, cx, y - 90, 30); }
    if (title) (void)ui_text_aligned(c, UI_FONT_POLISH, title, cx, y, UI_ALIGN_CENTER, c->colors->text);
    if (body) (void)ui_text_aligned(c, UI_FONT_BODY, body, cx, y + 70, UI_ALIGN_CENTER, c->colors->muted);
}

/* ---------- cover ---------- */
void ui_cover(UiCanvas *c, DlRect r, uint32_t texture, int state, const char *name, float radius)
{
    rec(c, dl_shadow(c->dl, dl_make_rect(r.x, r.y + UI_SHADOW_OFFSET_Y, r.w, r.h), radius, UI_SHADOW_SOFTNESS,
                     dl_rgba(c->colors->shadow, UI_ALPHA_SHADOW)));
    if (state == COVER_READY && texture) {
        rec(c, dl_image(c->dl, texture, r, dl_make_rect(0, 0, 1, 1), rgb(0xffffff), radius));
        return;
    }
    /* Placeholder: theme gradient + first letter of the (untrusted) name. */
    rec(c, dl_gradient(c->dl, r, radius, rgb(c->colors->selected), rgb(c->colors->panel)));
    char letter[8] = "";
    if (name && *name) {
        const char *p = name, *start = name;
        if (font_utf8_next(&p)) { size_t n = (size_t)(p - start); if (n < sizeof(letter)) { memcpy(letter, start, n); letter[n] = 0; } }
    }
    if (!letter[0] || !strcmp(letter, " ")) snprintf(letter, sizeof(letter), "?");
    int role = r.w >= 200.0f ? UI_FONT_HEADING : UI_FONT_POLISH;
    float w = ui_text_measure(c, role, letter);
    float baseline = r.y + 0.5f * r.h + 0.35f * (float)font_atlas_ascent(role);
    (void)ui_text_alpha(c, role, letter, r.x + 0.5f * (r.w - w), baseline, dl_rgba(c->colors->text, 0.35f));
    if (state == COVER_LOADING)
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(r.x + 0.5f * r.w - 24, r.y + r.h - 28, 48, 6), 3,
                               dl_rgba(c->colors->accent, 0.7f)));
}

/* ---------- hints ---------- */
void ui_hints(UiCanvas *c, const UiHint *hints, unsigned count, const char *build)
{
    rec(c, dl_rect(c->dl, dl_make_rect(0, 960, DL_VIRTUAL_WIDTH, 1), dl_rgba(c->colors->divider, 0.8f)));
    if (count > UI_HINT_LIMIT) count = UI_HINT_LIMIT;
    if (count) account(c, ui_hint_bar(c->dl, c->colors, hints, count, c->atlas, DL_VIRTUAL_WIDTH - UI_MARGIN_X, UI_HINT_BAR_Y,
                                      UI_ALIGN_RIGHT, UI_ICON_STYLE_MONO, NULL));
    if (build && *build) {
        char text[48];
        snprintf(text, sizeof(text), "Build %.24s", build);
        (void)ui_text(c, UI_FONT_SMALL, text, UI_MARGIN_X, UI_HINT_BAR_Y + 32, c->colors->divider);
    }
}

/* ---------- easing ---------- */
void ui_anim_set(UiAnim *a, float target, uint64_t now, uint32_t duration_ms, int snap)
{
    if (!a) return;
    if (snap || !duration_ms) { a->value = a->from = a->to = target; a->active = 0; a->start = now; return; }
    if (target == a->to && a->active) return;
    if (target == a->value && !a->active) { a->to = a->from = target; return; }
    a->from = a->value; a->to = target; a->start = now; a->duration = duration_ms; a->active = 1;
}
float ui_anim_step(UiAnim *a, uint64_t now, int *animating)
{
    if (!a) return 0.0f;
    if (!a->active) return a->value;
    uint64_t elapsed = now >= a->start ? now - a->start : 0;
    if (elapsed >= a->duration) { a->value = a->to; a->active = 0; return a->value; }
    float t = ui_ease_out((float)elapsed / (float)a->duration);
    a->value = a->from + (a->to - a->from) * t;
    if (animating) *animating |= UI_ANIMATING_MOTION;
    return a->value;
}
