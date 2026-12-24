/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): DualSense button and platform logo icons drawn as strokes | Ikony przycisków DualSense i logo platform rysowane kreskami */
#include "ui_icons.h"
#include "i18n.h"
#include "font_atlas.h"
#include "ui_theme.h"
#include <errno.h>
#include <string.h>

#pragma clang fp contract(off)

#define PI 3.14159265f
#define GLYPH_GAP 0.2f /* between stroke letters, in letter heights */

/* ---- stroke font: capsules (x1,y1,x2,y2) and arcs (cx,cy,r,start,sweep) in
 * a box of height 1 (y down); arcs are clockwise from 12 o'clock. ---- */
typedef struct {uint8_t arc; float a, b, c, d, e;} Stroke;
typedef struct {char ch; float width; uint8_t first, count;} StrokeGlyph;
static const Stroke strokes[] = {
    /* L */ {0, 0.0f, 0.0f, 0.0f, 1.0f, 0}, {0, 0.0f, 1.0f, 0.5f, 1.0f, 0},
    /* 1 */ {0, 0.26f, 0.0f, 0.26f, 1.0f, 0}, {0, 0.26f, 0.0f, 0.0f, 0.24f, 0},
    /* 2 */ {1, 0.28f, 0.27f, 0.27f, -1.1f, 3.1f}, {0, 0.525f, 0.382f, 0.0f, 1.0f, 0}, {0, 0.0f, 1.0f, 0.56f, 1.0f, 0},
    /* 3 */ {1, 0.27f, 0.25f, 0.25f, -1.2f, PI + 1.2f}, {1, 0.27f, 0.74f, 0.26f, 0.0f, PI + 1.2f},
    /* R */ {0, 0.0f, 0.0f, 0.0f, 1.0f, 0}, {0, 0.0f, 0.0f, 0.28f, 0.0f, 0}, {0, 0.0f, 0.54f, 0.28f, 0.54f, 0},
            {0, 0.26f, 0.54f, 0.56f, 1.0f, 0}, {1, 0.28f, 0.27f, 0.27f, 0.0f, PI},
    /* P */ {0, 0.0f, 0.0f, 0.0f, 1.0f, 0}, {0, 0.0f, 0.0f, 0.27f, 0.0f, 0}, {0, 0.0f, 0.56f, 0.27f, 0.56f, 0},
            {1, 0.27f, 0.28f, 0.28f, 0.0f, PI},
    /* S */ {1, 0.27f, 0.25f, 0.25f, PI, PI + 1.0f}, {1, 0.27f, 0.75f, 0.25f, 0.0f, PI + 1.0f},
};
static const StrokeGlyph stroke_glyphs[] = {
    {'L', 0.5f, 0, 2}, {'1', 0.3f, 2, 2}, {'2', 0.56f, 4, 3}, {'3', 0.54f, 7, 2},
    {'R', 0.56f, 9, 5}, {'P', 0.55f, 14, 4}, {'S', 0.52f, 18, 2},
};

static const StrokeGlyph *stroke_glyph(char ch)
{
    for (unsigned i = 0; i < sizeof(stroke_glyphs) / sizeof(stroke_glyphs[0]); ++i)
        if (stroke_glyphs[i].ch == ch)
            return &stroke_glyphs[i];
    return NULL;
}

static float stroke_width(const char *text, float h)
{
    float w = 0.0f;
    for (const char *p = text; *p; ++p) {
        const StrokeGlyph *g = stroke_glyph(*p);
        if (g)
            w += (g->width + (p[1] ? GLYPH_GAP : 0.0f)) * h;
    }
    return w;
}

/* Draws text centred on (cx, cy) with letter height h. */
static int stroke_text(DrawList *dl, const char *text, float cx, float cy, float h, DlColor color)
{
    float sw = h * 0.17f, x = cx - 0.5f * stroke_width(text, h), y = cy - 0.5f * h;
    if (sw < 1.0f)
        sw = 1.0f;
    int rc = 0;
    for (const char *p = text; *p; ++p) {
        const StrokeGlyph *g = stroke_glyph(*p);
        if (!g)
            continue;
        for (unsigned i = 0; i < g->count; ++i) {
            const Stroke *s = &strokes[g->first + i];
            if (s->arc)
                rc |= dl_arc(dl, x + s->a * h, y + s->b * h, s->c * h + 0.5f * sw, sw, s->d, s->e, color, 1);
            else
                rc |= dl_capsule(dl, x + s->a * h, y + s->b * h, x + s->c * h, y + s->d * h, sw, color);
        }
        x += (g->width + GLYPH_GAP) * h;
    }
    return rc ? -1 : 0;
}

/* ---- icon table ---- */

typedef enum {KIND_FACE, KIND_SHOULDER, KIND_TRIGGER, KIND_CLICK, KIND_PILL, KIND_TOUCHPAD, KIND_PS, KIND_DPAD,
              KIND_STICK} Kind;
typedef struct {const char *id, *label, *text; float width; Kind kind; unsigned dirs, key;} IconInfo;   /* key: I18N_* + 1 of a translated label (label NULL) */
enum {UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8};
static const IconInfo icons[UI_ICON_COUNT] = {
    [UI_ICON_NONE] = {NULL, NULL, NULL, 0, KIND_FACE, 0, 0},
    [UI_ICON_CROSS] = {"cross", NULL, NULL, 1.0f, KIND_FACE, 0, I18N_ICON_CROSS + 1u},
    [UI_ICON_CIRCLE] = {"circle", NULL, NULL, 1.0f, KIND_FACE, 0, I18N_ICON_CIRCLE + 1u},
    [UI_ICON_TRIANGLE] = {"triangle", NULL, NULL, 1.0f, KIND_FACE, 0, I18N_ICON_TRIANGLE + 1u},
    [UI_ICON_SQUARE] = {"square", NULL, NULL, 1.0f, KIND_FACE, 0, I18N_ICON_SQUARE + 1u},
    [UI_ICON_L1] = {"l1", "L1", "L1", 1.36f, KIND_SHOULDER, 0, 0},
    [UI_ICON_R1] = {"r1", "R1", "R1", 1.36f, KIND_SHOULDER, 0, 0},
    [UI_ICON_L2] = {"l2", "L2", "L2", 1.36f, KIND_TRIGGER, 0, 0},
    [UI_ICON_R2] = {"r2", "R2", "R2", 1.36f, KIND_TRIGGER, 0, 0},
    [UI_ICON_L3] = {"l3", "L3", "L3", 1.0f, KIND_CLICK, 0, 0},
    [UI_ICON_R3] = {"r3", "R3", "R3", 1.0f, KIND_CLICK, 0, 0},
    [UI_ICON_OPTIONS] = {"options", "Options", NULL, 1.36f, KIND_PILL, 0, 0},
    [UI_ICON_CREATE] = {"create", "Create", NULL, 1.36f, KIND_PILL, 0, 0},
    [UI_ICON_TOUCHPAD] = {"touchpad", NULL, NULL, 1.6f, KIND_TOUCHPAD, 0, I18N_ICON_TOUCHPAD + 1u},
    [UI_ICON_PS] = {"ps", NULL, "PS", 1.0f, KIND_PS, 0, I18N_ICON_PS + 1u},
    [UI_ICON_DPAD] = {"dpad", NULL, NULL, 1.0f, KIND_DPAD, UP | DOWN | LEFT | RIGHT, I18N_ICON_DPAD + 1u},
    [UI_ICON_DPAD_UP] = {"dpad-up", NULL, NULL, 1.0f, KIND_DPAD, UP, I18N_ICON_DPAD_UP + 1u},
    [UI_ICON_DPAD_DOWN] = {"dpad-down", NULL, NULL, 1.0f, KIND_DPAD, DOWN, I18N_ICON_DPAD_DOWN + 1u},
    [UI_ICON_DPAD_LEFT] = {"dpad-left", NULL, NULL, 1.0f, KIND_DPAD, LEFT, I18N_ICON_DPAD_LEFT + 1u},
    [UI_ICON_DPAD_RIGHT] = {"dpad-right", NULL, NULL, 1.0f, KIND_DPAD, RIGHT, I18N_ICON_DPAD_RIGHT + 1u},
    [UI_ICON_DPAD_VERTICAL] = {"dpad-vertical", NULL, NULL, 1.0f, KIND_DPAD, UP | DOWN, I18N_ICON_DPAD_VERTICAL + 1u},
    [UI_ICON_DPAD_HORIZONTAL] = {"dpad-horizontal", NULL, NULL, 1.0f, KIND_DPAD, LEFT | RIGHT, I18N_ICON_DPAD_HORIZONTAL + 1u},
    [UI_ICON_LEFT_STICK] = {"left-stick", NULL, "L", 1.0f, KIND_STICK, 0, I18N_ICON_LEFT_STICK + 1u},
    [UI_ICON_RIGHT_STICK] = {"right-stick", NULL, "R", 1.0f, KIND_STICK, 0, I18N_ICON_RIGHT_STICK + 1u},
};

static int icon_valid(UiIcon icon)
{
    return (int)icon > (int)UI_ICON_NONE && (int)icon < (int)UI_ICON_COUNT;
}

static int size_valid(float size)
{
    return size == size && size >= UI_ICON_SIZE_MIN && size <= UI_ICON_SIZE_MAX;
}

float ui_icon_width(UiIcon icon, float size)
{
    if (!icon_valid(icon) || !size_valid(size))
        return -1.0f;
    return icons[icon].width * size;
}

const char *ui_icon_id(UiIcon icon)
{
    return icon_valid(icon) ? icons[icon].id : NULL;
}

const char *ui_icon_label(UiIcon icon)
{
    return !icon_valid(icon) ? NULL : icons[icon].key ? i18n_text(icons[icon].key - 1u) : icons[icon].label;
}

typedef struct {DlColor disc, symbol, dim;} Palette;

/* Opaque colours only: overlapping parts (d-pad arms, stroke joints) never
 * show double blending. Disabled marks are mixed towards the theme
 * background instead of being drawn translucent. */
static Palette palette(const UiPalette *colors, int style, UiIcon icon)
{
    Palette p;
    int base = style & 0xff;
    if (base == UI_ICON_STYLE_INVERSE) {
        p.disc = dl_rgb(colors->text);
        p.symbol = dl_rgb(colors->icon_ink);
    } else {
        p.disc = dl_rgb(colors->icon_disc);
        p.symbol = dl_rgb(colors->text);
    }
    p.dim = dl_mix(dl_rgb(colors->muted), p.disc, 0.45f);
    if (base == UI_ICON_STYLE_COLOR) {
        static const uint32_t face[] = {0, UI_PAD_CROSS, UI_PAD_CIRCLE, UI_PAD_TRIANGLE, UI_PAD_SQUARE};
        if (icon >= UI_ICON_CROSS && icon <= UI_ICON_SQUARE)
            p.symbol = dl_rgb(face[icon]);
    }
    if (style & UI_ICON_STYLE_DISABLED) {
        DlColor bg = dl_rgb(colors->background);
        p.disc = dl_mix(p.disc, bg, 0.5f);
        p.symbol = dl_mix(p.symbol, bg, 0.6f);
        p.dim = dl_mix(p.dim, bg, 0.6f);
    }
    return p;
}

static int draw_face(DrawList *dl, UiIcon icon, float cx, float cy, float s, const Palette *p)
{
    float sw = 0.09f * s;
    int rc = dl_circle(dl, cx, cy, 0.48f * s, p->disc);
    switch (icon) {
    case UI_ICON_CROSS: {
        float k = 0.17f * s;
        rc |= dl_capsule(dl, cx - k, cy - k, cx + k, cy + k, sw, p->symbol);
        rc |= dl_capsule(dl, cx - k, cy + k, cx + k, cy - k, sw, p->symbol);
        break;
    }
    case UI_ICON_CIRCLE:
        rc |= dl_ring(dl, cx, cy, 0.2f * s + 0.5f * sw, sw, p->symbol);
        break;
    case UI_ICON_TRIANGLE:
        rc |= dl_triangle(dl, dl_make_rect(cx - 0.235f * s, cy - 0.185f * s, 0.47f * s, 0.41f * s), p->symbol, sw,
                          0.0f);
        break;
    default: {
        DlColor clear = p->symbol;
        clear.a = 0.0f;
        float h = 0.19f * s;
        rc |= dl_bordered_rect(dl, dl_make_rect(cx - h, cy - h, 2.0f * h, 2.0f * h), 0.03f * s, clear, sw, p->symbol);
        break;
    }
    }
    return rc;
}

static int draw_dpad(DrawList *dl, unsigned dirs, float cx, float cy, float s, const Palette *p)
{
    float a = 0.28f * s, L = 0.4f * s, r = 0.05f * s, t = 0.12f * s;
    int rc = dl_circle(dl, cx, cy, 0.48f * s, p->disc);
    static const struct {unsigned dir; float dx, dy, angle;} arms[] = {
        {UP, 0.0f, -1.0f, 0.0f}, {RIGHT, 1.0f, 0.0f, 0.5f * PI}, {DOWN, 0.0f, 1.0f, PI}, {LEFT, -1.0f, 0.0f, -0.5f * PI}};
    /* Inactive cross first, active arms on top (all colours opaque). */
    rc |= dl_rounded_rect(dl, dl_make_rect(cx - 0.5f * a, cy - L, a, 2.0f * L), r, p->dim);
    rc |= dl_rounded_rect(dl, dl_make_rect(cx - L, cy - 0.5f * a, 2.0f * L, a), r, p->dim);
    for (unsigned i = 0; i < 4; ++i) {
        if (!(dirs & arms[i].dir))
            continue;
        float x0 = arms[i].dx < 0 ? cx - L : arms[i].dx > 0 ? cx - 0.5f * a : cx - 0.5f * a;
        float y0 = arms[i].dy < 0 ? cy - L : arms[i].dy > 0 ? cy - 0.5f * a : cy - 0.5f * a;
        float w = arms[i].dx != 0.0f ? L + 0.5f * a : a, h = arms[i].dy != 0.0f ? L + 0.5f * a : a;
        rc |= dl_rounded_rect(dl, dl_make_rect(x0, y0, w, h), r, p->symbol);
    }
    for (unsigned i = 0; i < 4; ++i) {
        float mx = cx + arms[i].dx * 0.26f * s, my = cy + arms[i].dy * 0.26f * s;
        rc |= dl_triangle(dl, dl_make_rect(mx - 0.5f * t, my - 0.43f * t, t, 0.86f * t), p->disc, 0.0f,
                          arms[i].angle);
    }
    return rc;
}

static int draw_icon(DrawList *dl, UiIcon icon, float x, float y, float s, const Palette *p)
{
    const IconInfo *info = &icons[icon];
    float w = info->width * s, cx = x + 0.5f * w, cy = y + 0.5f * s;
    int rc = 0;
    switch (info->kind) {
    case KIND_FACE:
        return draw_face(dl, icon, cx, cy, s, p);
    case KIND_SHOULDER:
        rc |= dl_rounded_rect(dl, dl_make_rect(x + 0.02f * s, y + 0.16f * s, w - 0.04f * s, 0.68f * s), 0.16f * s,
                              p->disc);
        return rc | stroke_text(dl, info->text, cx, cy, 0.36f * s, p->symbol);
    case KIND_TRIGGER:
        rc |= dl_rounded_rect(dl, dl_make_rect(x + 0.02f * s, y + 0.06f * s, w - 0.04f * s, 0.88f * s), 0.36f * s,
                              p->disc);
        return rc | stroke_text(dl, info->text, cx, cy + 0.02f * s, 0.38f * s, p->symbol);
    case KIND_CLICK:
    case KIND_PS:
        rc |= dl_circle(dl, cx, cy, 0.48f * s, p->disc);
        return rc | stroke_text(dl, info->text, cx, cy, 0.34f * s, p->symbol);
    case KIND_PILL:
        rc |= dl_rounded_rect(dl, dl_make_rect(x + 0.02f * s, y + 0.16f * s, w - 0.04f * s, 0.68f * s), 0.34f * s,
                              p->disc);
        if (icon == UI_ICON_OPTIONS) {
            float hw = 0.18f * s, sw = 0.07f * s;
            for (int i = -1; i <= 1; ++i)
                rc |= dl_capsule(dl, cx - hw, cy + (float)i * 0.13f * s, cx + hw, cy + (float)i * 0.13f * s, sw,
                                 p->symbol);
        } else { /* Create: a burst of three rays around a common centre */
            float ox = cx - 0.11f * s, oy = cy + 0.11f * s, sw = 0.07f * s;
            static const float dirs[3][2] = {{0.0f, -1.0f}, {0.70710678f, -0.70710678f}, {1.0f, 0.0f}};
            for (int i = 0; i < 3; ++i)
                rc |= dl_capsule(dl, ox + dirs[i][0] * 0.12f * s, oy + dirs[i][1] * 0.12f * s,
                                 ox + dirs[i][0] * 0.28f * s, oy + dirs[i][1] * 0.28f * s, sw, p->symbol);
        }
        return rc;
    case KIND_TOUCHPAD:
        rc |= dl_bordered_rect(dl, dl_make_rect(x + 0.02f * s, y + 0.12f * s, w - 0.04f * s, 0.76f * s), 0.14f * s,
                               p->disc, 0.06f * s, p->symbol);
        return rc | dl_circle(dl, cx, cy, 0.09f * s, p->symbol);
    case KIND_DPAD:
        return draw_dpad(dl, info->dirs, cx, cy, s, p);
    case KIND_STICK:
        rc |= dl_circle(dl, cx, cy, 0.48f * s, p->disc);
        rc |= dl_ring(dl, cx, cy, 0.44f * s, 0.05f * s, p->dim);
        rc |= dl_circle(dl, cx, cy, 0.29f * s, p->symbol);
        return rc | stroke_text(dl, info->text, cx, cy, 0.28f * s, p->disc);
    }
    return rc;
}

/* 1 when primitives were dropped because the list is full since `before`. */
static int full_since(const DrawList *dl, const DlStats *before)
{
    DlStats now;
    dl_stats(dl, &now);
    return now.dropped != before->dropped;
}

int ui_icon_draw(DrawList *dl, const UiPalette *colors, UiIcon icon, float x, float y, float size, int style)
{
    int base = style & ~UI_ICON_STYLE_DISABLED;
    if (!dl || !icon_valid(icon) || !size_valid(size) || base < UI_ICON_STYLE_MONO || base > UI_ICON_STYLE_INVERSE ||
        !(x == x) || !(y == y) || x < -DL_COORD_LIMIT || x > DL_COORD_LIMIT || y < -DL_COORD_LIMIT ||
        y > DL_COORD_LIMIT) {
        errno = EINVAL;
        return -1;
    }
    Palette p = palette(colors, style, icon);
    DlStats before;
    dl_stats(dl, &before);
    if (draw_icon(dl, icon, x, y, size, &p)) {
        errno = full_since(dl, &before) ? ENOSPC : EINVAL; /* EINVAL: out of range after the transform */
        return -1;
    }
    return 0;
}

/* ---- platform logos (item 66) ---- */

#define PROVIDER_LOGOS 4u /* PROVIDER_COUNT of game_id.h (not included: no link or header dependency) */
static const char *const provider_ids[PROVIDER_LOGOS] = {"steam", "epic", "gog", "local"};
const char *ui_provider_id(unsigned provider) { return provider < PROVIDER_LOGOS ? provider_ids[provider] : NULL; }
const char *ui_provider_label(unsigned provider)
{
    static const char *const names[PROVIDER_LOGOS - 1u] = {"Steam", "Epic Games", "GOG"};   /* brands; local games: active language */
    return provider < PROVIDER_LOGOS - 1u ? names[provider] : provider == PROVIDER_LOGOS - 1u ? i18n_text(I18N_ICON_PROVIDER_LOCAL) : NULL;
}

/* Symbol of a logo in a box of size s centred on (cx, cy): ink = the mark, cut = parts cut out of it (opaque). */
static int draw_logo(DrawList *dl, unsigned provider, float cx, float cy, float s, DlColor ink, DlColor cut)
{
    int rc = 0;
    switch (provider) {
    case 0: { /* Steam: large wheel (upper right) driven by a piston rod from a small wheel (lower left) */
        float bx = cx + 0.12f * s, by = cy - 0.09f * s, sx = cx - 0.17f * s, sy = cy + 0.15f * s;
        rc |= dl_capsule(dl, sx, sy, bx, by, 0.09f * s, ink);
        rc |= dl_circle(dl, bx, by, 0.19f * s, ink);
        rc |= dl_circle(dl, bx, by, 0.12f * s, cut);
        rc |= dl_circle(dl, bx, by, 0.07f * s, ink);
        rc |= dl_circle(dl, sx, sy, 0.11f * s, ink);
        rc |= dl_circle(dl, sx, sy, 0.05f * s, cut);
        break;
    }
    case 1: { /* Epic: shield with an "E" */
        float w = 0.46f * s, top = cy - 0.31f * s;
        rc |= dl_rounded_rect(dl, dl_make_rect(cx - 0.5f * w, top, w, 0.42f * s), 0.06f * s, ink);
        rc |= dl_triangle(dl, dl_make_rect(cx - 0.5f * w, cy + 0.07f * s, w, 0.25f * s), ink, 0.0f, PI);
        float t = 0.06f * s, l = cx - 0.09f * s, r = cx + 0.09f * s, y0 = cy - 0.18f * s, y1 = cy - 0.04f * s, y2 = cy + 0.10f * s;
        rc |= dl_capsule(dl, l, y0, l, y2, t, cut);
        rc |= dl_capsule(dl, l, y0, r, y0, t, cut);
        rc |= dl_capsule(dl, l, y1, r - 0.04f * s, y1, t, cut);
        rc |= dl_capsule(dl, l, y2, r, y2, t, cut);
        break;
    }
    case 2: { /* GOG: rhombus with a "G" */
        float side = 0.54f * s, t = 0.06f * s, radius = 0.15f * s;
        rc |= dl_rotated_rect(dl, dl_make_rect(cx - 0.5f * side, cy - 0.5f * side, side, side), 0.06f * s, 0.25f * PI, ink);
        rc |= dl_arc(dl, cx, cy, radius, t, 0.5f * PI, 1.5f * PI + 0.75f, cut, 1);
        rc |= dl_capsule(dl, cx + 0.02f * s, cy, cx + radius - 0.5f * t, cy, t, cut);
        break;
    }
    default: /* local install: disk with its hub and a read arm */
        rc |= dl_ring(dl, cx, cy, 0.31f * s, 0.08f * s, ink);
        rc |= dl_arc(dl, cx, cy, 0.19f * s, 0.05f * s, 3.6f, 1.4f, ink, 1);
        rc |= dl_circle(dl, cx, cy, 0.07f * s, ink);
        break;
    }
    return rc;
}

static int logo_args(const DrawList *dl, unsigned provider, float x, float y, float size)
{
    return dl && provider < PROVIDER_LOGOS && size_valid(size) && x == x && y == y && x >= -DL_COORD_LIMIT &&
           x <= DL_COORD_LIMIT && y >= -DL_COORD_LIMIT && y <= DL_COORD_LIMIT;
}

static int logo_result(DrawList *dl, const DlStats *before, int rc)
{
    if (!rc)
        return 0;
    errno = full_since(dl, before) ? ENOSPC : EINVAL;
    return -1;
}

int ui_provider_logo(DrawList *dl, const UiPalette *colors, unsigned provider, float x, float y, float size, int style)
{
    int base = style & ~UI_ICON_STYLE_DISABLED;
    if (!logo_args(dl, provider, x, y, size) || base < UI_ICON_STYLE_MONO || base > UI_ICON_STYLE_INVERSE) {
        errno = EINVAL;
        return -1;
    }
    Palette p = palette(colors, base == UI_ICON_STYLE_COLOR ? (style & UI_ICON_STYLE_DISABLED) : style, UI_ICON_NONE);
    DlStats before;
    dl_stats(dl, &before);
    float cx = x + 0.5f * size, cy = y + 0.5f * size;
    int rc = dl_circle(dl, cx, cy, 0.48f * size, p.disc);
    rc |= draw_logo(dl, provider, cx, cy, size, p.symbol, p.disc);
    return logo_result(dl, &before, rc);
}

int ui_provider_badge(DrawList *dl, const UiPalette *colors, unsigned provider, float x, float y, float size)
{
    if (!logo_args(dl, provider, x, y, size)) {
        errno = EINVAL;
        return -1;
    }
    DlStats before;
    dl_stats(dl, &before);
    float cx = x + 0.5f * size, cy = y + 0.5f * size;
    int rc = dl_circle(dl, cx, cy, 0.5f * size, dl_rgba(colors->overlay, 0.82f));
    rc |= dl_ring(dl, cx, cy, 0.5f * size, 0.06f * size > 1.0f ? 0.06f * size : 1.0f, dl_rgba(colors->text, 0.22f)); /* edge on dark covers */
    /* Cut-outs in the opaque overlay colour: the symbol reads the same over any cover. */
    rc |= draw_logo(dl, provider, cx, cy, 0.8f * size, dl_rgb(colors->text), dl_rgb(colors->overlay));
    return logo_result(dl, &before, rc);
}

/* ---- hint bar ---- */

static float hint_width(const struct FontAtlas *atlas, const UiHint *h, int *text_width)
{
    float w = 0.0f;
    int icons_drawn = 0;
    for (int k = 0; k < 2; ++k) {
        if (h->icons[k] == UI_ICON_NONE)
            continue;
        w += (icons_drawn ? 6.0f : 0.0f) + ui_icon_width(h->icons[k], (float)UI_HINT_ICON_SIZE);
        ++icons_drawn;
    }
    *text_width = 0;
    if (h->label && *h->label) {
        *text_width = font_atlas_text_width(atlas, UI_FONT_SMALL, h->label);
        w += (icons_drawn ? (float)UI_HINT_LABEL_GAP : 0.0f) + (float)*text_width;
    }
    return w;
}

int ui_hint_bar(DrawList *dl, const UiPalette *colors, const UiHint *hints, unsigned count, const struct FontAtlas *atlas, float x, float y,
                int align, int style, float *width)
{
    if (width)
        *width = 0.0f;
    int base = style & ~UI_ICON_STYLE_DISABLED;
    if (!atlas || (count && !hints) || count > UI_HINT_LIMIT || align < UI_ALIGN_LEFT || align > UI_ALIGN_CENTER ||
        base < UI_ICON_STYLE_MONO || base > UI_ICON_STYLE_INVERSE || !(x == x) || !(y == y) ||
        x < -DL_COORD_LIMIT || x > DL_COORD_LIMIT || y < -DL_COORD_LIMIT || y > DL_COORD_LIMIT) {
        errno = EINVAL;
        return -1;
    }
    float total = 0.0f, widths[UI_HINT_LIMIT];
    for (unsigned i = 0; i < count; ++i) {
        const UiHint *h = &hints[i];
        int tw;
        if ((h->icons[0] != UI_ICON_NONE && !icon_valid(h->icons[0])) ||
            (h->icons[1] != UI_ICON_NONE && !icon_valid(h->icons[1])) ||
            (h->icons[0] == UI_ICON_NONE && h->icons[1] == UI_ICON_NONE && !(h->label && *h->label))) {
            errno = EINVAL;
            return -1;
        }
        widths[i] = hint_width(atlas, h, &tw);
        if (tw < 0) {
            errno = EINVAL;
            return -1;
        }
        total += widths[i] + (i ? (float)UI_HINT_GAP : 0.0f);
    }
    if (width)
        *width = total;
    if (!dl)
        return 0;
    float pen = align == UI_ALIGN_RIGHT ? x - total : align == UI_ALIGN_CENTER ? x - 0.5f * total : x;
    float icon_y = y + 0.5f * (float)(UI_HINT_BAR_HEIGHT - UI_HINT_ICON_SIZE);
    const FontGlyph *cap = font_atlas_glyph(atlas, UI_FONT_SMALL, 'H');
    float baseline = y + 0.5f * (float)UI_HINT_BAR_HEIGHT + (cap ? -0.5f * (float)cap->top : 10.0f);
    int missing = 0, failed = 0, disabled = (style & UI_ICON_STYLE_DISABLED) != 0;
    DlStats before;
    dl_stats(dl, &before);
    for (unsigned i = 0; i < count; ++i) {
        const UiHint *h = &hints[i];
        float start = pen;
        int icons_drawn = 0;
        for (int k = 0; k < 2; ++k) {
            if (h->icons[k] == UI_ICON_NONE)
                continue;
            if (icons_drawn)
                pen += 6.0f;
            if (ui_icon_draw(dl, colors, h->icons[k], pen, icon_y, (float)UI_HINT_ICON_SIZE, style))
                failed = 1;
            pen += ui_icon_width(h->icons[k], (float)UI_HINT_ICON_SIZE);
            ++icons_drawn;
        }
        if (h->label && *h->label) {
            if (icons_drawn)
                pen += (float)UI_HINT_LABEL_GAP;
            DlColor ink = disabled ? dl_mix(dl_rgb(colors->text), dl_rgb(colors->background), 0.6f)
                                   : dl_rgb(colors->text);
            int m = dl_text(dl, atlas, UI_FONT_SMALL, h->label, pen, baseline, ink, NULL);
            if (m < 0)
                failed = 1;
            else
                missing += m;
        }
        pen = start + widths[i] + (float)UI_HINT_GAP;
    }
    if (failed) {
        errno = full_since(dl, &before) ? ENOSPC : EINVAL;
        return -1;
    }
    return missing;
}
