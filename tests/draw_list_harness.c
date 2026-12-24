/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for draw_list / draw_cpu / font_atlas / ui_icons.
 *   draw_list_harness scenes <dir>   writes every golden scene as <name>.rgba, prints one JSON line per scene
 *   draw_list_harness checks         API/limit/malformed-input checks, prints JSON
 *   draw_list_harness icons          icon/hint checks, prints JSON
 *   draw_list_harness perf <frames>  times the 1080p library scene, prints JSON */
#include "draw_cpu.h"
#include "draw_list.h"
#include "font_atlas.h"
#include "memory_budget.h"
#include "ui_icons.h"
#include "ui_theme.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int dl_test_append_raw(DrawList *dl, const DlInstance *in, uint32_t texture);
int dl_test_set_run(DrawList *dl, uint32_t index, uint32_t first, uint32_t count, uint32_t clipped, DlRect clip);

#define COVER_W 180
#define COVER_H 270
#define TEX_COVER_A 11u
#define TEX_COVER_B 12u
#define TEX_COVER_C 13u
#define TEX_COVER_D 14u
#define TEX_ALPHA 20u
#define TEX_BROKEN 21u

static uint32_t covers[4][COVER_W * COVER_H];
static unsigned char alpha_tex[64 * 64 * 4];
static int failures;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #cond);                                    \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

static void make_textures(void)
{
    static const uint32_t base[4][2] = {{0x2a4d8f, 0xe7a33e}, {0x7a2d4f, 0x52c7b8}, {0x1f6b3a, 0xf0e3c2},
                                        {0x3b2a6e, 0xff7058}};
    for (int k = 0; k < 4; ++k)
        for (int y = 0; y < COVER_H; ++y)
            for (int x = 0; x < COVER_W; ++x) {
                uint32_t a = base[k][0], b = base[k][1];
                unsigned t = (unsigned)(y * 255 / (COVER_H - 1));
                unsigned r = (((a >> 16) & 255) * (255 - t) + ((b >> 16) & 255) * t) / 255;
                unsigned g = (((a >> 8) & 255) * (255 - t) + ((b >> 8) & 255) * t) / 255;
                unsigned bl = ((a & 255) * (255 - t) + (b & 255) * t) / 255;
                if (((x / 18) + (y / 18)) % 2 == 0 && y > 60 && y < 210) {
                    r = r * 3 / 4;
                    g = g * 3 / 4;
                    bl = bl * 3 / 4;
                }
                if (y > 20 && y < 40 && x > 20 && x < 160)
                    r = g = bl = 240;
                covers[k][y * COVER_W + x] = (r << 16) | (g << 8) | bl;
            }
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            int dx = x - 32, dy = y - 32, d2 = dx * dx + dy * dy;
            unsigned char *p = &alpha_tex[(y * 64 + x) * 4];
            p[0] = (unsigned char)(x * 4);
            p[1] = (unsigned char)(y * 4);
            p[2] = 200;
            p[3] = d2 < 900 ? (unsigned char)(255 - d2 * 255 / 900) : 0;
        }
}

static int lookup(void *context, uint32_t texture, DlTexture *out)
{
    (void)context;
    if (texture >= TEX_COVER_A && texture <= TEX_COVER_D) {
        *out = (DlTexture){covers[texture - TEX_COVER_A], COVER_W, COVER_H, COVER_W * 4, DL_TEXTURE_XRGB32};
        return 0;
    }
    if (texture == TEX_ALPHA) {
        *out = (DlTexture){alpha_tex, 64, 64, 64 * 4, DL_TEXTURE_RGBA8};
        return 0;
    }
    if (texture == TEX_BROKEN) { /* stride smaller than a row */
        *out = (DlTexture){alpha_tex, 64, 64, 10, DL_TEXTURE_RGBA8};
        return 0;
    }
    return -1;
}

static FontAtlas *atlas;
static DrawCpuSources sources;

/* ---- scenes ---- */

typedef struct {
    const char *name;
    int width, height;
    float scale, origin_x, origin_y; /* virtual point at the top-left pixel */
    void (*build)(DrawList *dl);
} Scene;

static DlColor C(uint32_t rgb) { return dl_rgb(rgb); }

static void scene_rects(DrawList *dl)
{
    dl_rect(dl, dl_make_rect(10, 10, 60, 40), C(UI_COLOR_ACCENT));
    dl_rect(dl, dl_make_rect(80.25f, 10.5f, 60.5f, 40.25f), C(UI_COLOR_TEXT)); /* sub-pixel edges */
    dl_rounded_rect(dl, dl_make_rect(150, 10, 96, 40), 8, C(UI_COLOR_SELECTED));
    dl_rounded_rect(dl, dl_make_rect(10, 60, 60, 60), 30, C(UI_COLOR_SUCCESS));     /* radius = half: circle */
    dl_rounded_rect(dl, dl_make_rect(80, 60, 60, 60), 1000, C(UI_COLOR_WARNING));   /* radius clamped */
    dl_rounded_rect(dl, dl_make_rect(150, 60, 96, 60), 14, dl_rgba(UI_COLOR_DANGER, 0.5f));
    dl_rounded_rect(dl, dl_make_rect(170, 80, 60, 70), 14, dl_rgba(UI_COLOR_ACCENT, 0.6f)); /* overlap blend */
    dl_rect(dl, dl_make_rect(10, 130, 120, 1), C(UI_COLOR_TEXT));
    dl_rect(dl, dl_make_rect(10, 140, 120, 0.5f), C(UI_COLOR_TEXT)); /* half-pixel line: pixel centre rule */
}

static void scene_borders(DrawList *dl)
{
    dl_bordered_rect(dl, dl_make_rect(10, 10, 100, 60), 12, C(UI_COLOR_PANEL), 3, C(UI_COLOR_ACCENT));
    dl_bordered_rect(dl, dl_make_rect(120, 10, 100, 60), 0, dl_rgba(0, 0), 1.5f, C(UI_COLOR_TEXT));
    dl_ring(dl, 50, 115, 35, 4, C(UI_COLOR_ACCENT));
    dl_ring(dl, 140, 115, 30, 12, dl_rgba(UI_COLOR_SUCCESS, 0.8f));
    dl_circle(dl, 210, 115, 20, C(UI_COLOR_TEXT));
    dl_circle(dl, 240, 140, 4.5f, C(UI_COLOR_DANGER));
}

static void scene_gradients(DrawList *dl)
{
    dl_gradient(dl, dl_make_rect(10, 10, 110, 140), 0, C(0x000000), C(0xffffff));
    dl_gradient(dl, dl_make_rect(130, 10, 116, 65), 16, C(UI_COLOR_ACCENT), C(UI_COLOR_DANGER));
    dl_gradient_h(dl, dl_make_rect(130, 85, 116, 65), 20, C(UI_COLOR_BACKGROUND_TOP), dl_rgba(UI_COLOR_WARNING, 0.4f));
}

static void scene_shadows(DrawList *dl)
{
    dl_shadow(dl, dl_make_rect(30, 30, 80, 90), 12, 18, dl_rgba(UI_COLOR_SHADOW, UI_ALPHA_SHADOW));
    dl_rounded_rect(dl, dl_make_rect(30, 20, 80, 90), 12, C(UI_COLOR_PANEL));
    dl_glow(dl, dl_make_rect(150, 30, 70, 90), 12, 14, dl_rgba(UI_COLOR_ACCENT, UI_ALPHA_GLOW));
    dl_bordered_rect(dl, dl_make_rect(150, 30, 70, 90), 12, C(UI_COLOR_SELECTED), 3, C(UI_COLOR_ACCENT));
    dl_shadow(dl, dl_make_rect(120, 140, 10, 10), 0, 0, C(UI_COLOR_TEXT)); /* softness clamped to 0.5 */
}

static void scene_lines(DrawList *dl)
{
    for (int i = 0; i < 8; ++i) {
        float s, c;
        dl_sincos((float)i * 0.3926991f, &s, &c);
        dl_capsule(dl, 60, 80, 60 + 50 * s, 80 - 50 * c, 1.0f + (float)i, dl_rgba(UI_COLOR_ACCENT, 0.9f));
    }
    dl_capsule(dl, 130, 20, 130, 20, 16, C(UI_COLOR_DANGER)); /* zero-length: a dot */
    dl_triangle(dl, dl_make_rect(140, 40, 50, 44), C(UI_COLOR_SUCCESS), 0, 0);
    dl_triangle(dl, dl_make_rect(196, 40, 50, 44), C(UI_COLOR_TEXT), 4, 0);
    dl_triangle(dl, dl_make_rect(140, 100, 50, 44), C(UI_COLOR_WARNING), 0, 1.5707964f);
    dl_triangle(dl, dl_make_rect(196, 100, 50, 44), C(UI_COLOR_ACCENT), 3, 3.1415927f);
}

static void scene_arcs(DrawList *dl)
{
    dl_arc(dl, 45, 45, 35, 6, 0, 4.0f, C(UI_COLOR_ACCENT), 1);
    dl_arc(dl, 125, 45, 35, 10, 1.0f, 2.5f, C(UI_COLOR_WARNING), 0);
    dl_arc(dl, 205, 45, 35, 4, 0, 7.0f, C(UI_COLOR_SUCCESS), 1); /* sweep clamped to a full ring */
    dl_arc(dl, 205, 45, 20, 4, 0, 0.0f, C(UI_COLOR_DANGER), 1);  /* empty sweep: nothing */
    dl_star(dl, 45, 120, 32, C(UI_COLOR_WARNING), 0);
    dl_star(dl, 125, 120, 32, C(UI_COLOR_TEXT), 3);
    dl_chamfer_rect(dl, dl_make_rect(170, 90, 76, 60), 12, C(UI_COLOR_PANEL), 2, C(UI_COLOR_ACCENT));
}

static void scene_rotated(DrawList *dl)
{
    dl_rotated_rect(dl, dl_make_rect(20, 40, 90, 50), 10, 0.5f, C(UI_COLOR_ACCENT));
    dl_rotated_rect(dl, dl_make_rect(140, 40, 90, 50), 0, -0.785f, dl_rgba(UI_COLOR_DANGER, 0.7f));
    dl_rotated_rect(dl, dl_make_rect(100, 110, 60, 30), 15, 3.1415927f, C(UI_COLOR_TEXT));
}

static void scene_images(DrawList *dl)
{
    dl_image(dl, TEX_COVER_A, dl_make_rect(4, 4, 60, 90), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0);
    dl_image(dl, TEX_COVER_B, dl_make_rect(70, 4, 60, 90), dl_make_rect(0, 0, 1, 1), C(0xffffff), 10);
    dl_image(dl, TEX_COVER_C, dl_make_rect(136, 4, 60, 90), dl_make_rect(0.25f, 0.25f, 0.5f, 0.5f), C(0xffffff), 0);
    dl_image_gradient(dl, TEX_COVER_D, dl_make_rect(202, 4, 50, 75), dl_make_rect(0, 0, 1, 1), C(0xffffff),
                      dl_rgba(0xffffff, 0.0f), 6);
    dl_image(dl, TEX_ALPHA, dl_make_rect(4, 100, 56, 56), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0);
    dl_image(dl, TEX_ALPHA, dl_make_rect(70, 100, 56, 56), dl_make_rect(0, 0, 1, 1), dl_rgba(UI_COLOR_ACCENT, 0.7f), 0);
    dl_image(dl, TEX_COVER_A, dl_make_rect(136, 100, 180, 270), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0); /* 1:1 */
    dl_image(dl, 99u, dl_make_rect(4, 100, 50, 50), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0); /* unknown: skipped */
}

static void scene_text(DrawList *dl)
{
    dl_text(dl, atlas, FONT_ROLE_HEADING, "Zażółć gęślą", 10, 96, C(UI_COLOR_TEXT), NULL);
    dl_text(dl, atlas, FONT_ROLE_POLISH, "Jaźń ŁÓDŹ — 100%", 10, 170, C(UI_COLOR_ACCENT), NULL);
    dl_text(dl, atlas, FONT_ROLE_BODY, "Biblioteka • Ulubione…", 10, 225, dl_rgba(UI_COLOR_TEXT, 0.8f), NULL);
    dl_text(dl, atlas, FONT_ROLE_SMALL, "Pobieranie 42% · 1,2 GB/s “cytat” ™", 10, 265, C(UI_COLOR_MUTED), NULL);
    dl_text_fit(dl, atlas, FONT_ROLE_SMALL, "Bardzo długa nazwa gry, która nie mieści się w kafelku", 10, 300, 230,
                C(UI_COLOR_TEXT), NULL);
    dl_text(dl, atlas, FONT_ROLE_SMALL, "\xff\xfe zły UTF-8 i €", 330, 300, C(UI_COLOR_WARNING), NULL);
}

static void scene_state(DrawList *dl)
{
    dl_push_clip(dl, dl_make_rect(20, 20, 120, 80));
    dl_rect(dl, dl_make_rect(0, 0, 256, 160), C(UI_COLOR_PANEL));
    dl_push_clip(dl, dl_make_rect(60, 40, 200, 200)); /* intersected with the parent */
    dl_circle(dl, 100, 70, 50, C(UI_COLOR_ACCENT));
    dl_pop_clip(dl);
    dl_pop_clip(dl);
    dl_push_opacity(dl, 0.5f);
    dl_rect(dl, dl_make_rect(150, 20, 90, 60), C(UI_COLOR_DANGER));
    dl_push_opacity(dl, 0.5f);
    dl_rect(dl, dl_make_rect(170, 40, 90, 60), C(UI_COLOR_TEXT));
    dl_pop_opacity(dl);
    dl_pop_opacity(dl);
    dl_push_transform(dl, 1.5f, 60, 130, 0, 0);
    dl_rounded_rect(dl, dl_make_rect(40, 115, 40, 30), 6, C(UI_COLOR_SUCCESS));
    dl_push_transform(dl, 0.5f, 0, 0, 100, 0);
    dl_rounded_rect(dl, dl_make_rect(40, 230, 80, 60), 12, C(UI_COLOR_WARNING));
    dl_pop_transform(dl);
    dl_pop_transform(dl);
}

static void scene_icons(DrawList *dl)
{
    dl_rect(dl, dl_make_rect(0, 0, 1240, 280), C(UI_COLOR_BACKGROUND));
    int styles[4] = {UI_ICON_STYLE_MONO, UI_ICON_STYLE_COLOR, UI_ICON_STYLE_INVERSE,
                     UI_ICON_STYLE_MONO | UI_ICON_STYLE_DISABLED};
    for (int s = 0; s < 4; ++s) {
        float x = 10;
        for (int i = 1; i < UI_ICON_COUNT; ++i) {
            ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), (UiIcon)i, x, 10 + 66.0f * (float)s, 48, styles[s]);
            x += ui_icon_width((UiIcon)i, 48) + 4;
        }
    }
}

/* Platform logos (item 66): styles in rows, the cover badge over a light and a dark cover, sizes. */
static void scene_provider_logos(DrawList *dl)
{
    dl_rect(dl, dl_make_rect(0, 0, 720, 260), C(UI_COLOR_BACKGROUND));
    int styles[3] = {UI_ICON_STYLE_MONO, UI_ICON_STYLE_INVERSE, UI_ICON_STYLE_MONO | UI_ICON_STYLE_DISABLED};
    for (int s = 0; s < 3; ++s)
        for (unsigned p = 0; p < 4; ++p)
            ui_provider_logo(dl, ui_palette(UI_THEME_STEAM), p, 10 + 58.0f * (float)p, 10 + 58.0f * (float)s, 48, styles[s]);
    dl_gradient(dl, dl_make_rect(250, 10, 220, 160), 12, C(0xd8c49a), C(0x6a4f2c));
    dl_gradient(dl, dl_make_rect(480, 10, 220, 160), 12, C(0x0b0f14), C(0x2b3a4a));
    for (unsigned p = 0; p < 4; ++p) {
        ui_provider_badge(dl, ui_palette(UI_THEME_STEAM), p, 262 + 50.0f * (float)p, 22, 36);
        ui_provider_badge(dl, ui_palette(UI_THEME_STEAM), p, 492 + 50.0f * (float)p, 22, 36);
        ui_provider_badge(dl, ui_palette(UI_THEME_STEAM), p, 262 + 50.0f * (float)p, 110, 20);
        ui_provider_logo(dl, ui_palette(UI_THEME_STEAM), p, 492 + 50.0f * (float)p, 104, 28, UI_ICON_STYLE_MONO);
    }
    float x = 10;
    float sizes[] = {16, 24, 32, 64};
    for (int i = 0; i < 4; ++i) {
        ui_provider_logo(dl, ui_palette(UI_THEME_STEAM), (unsigned)i, x, 186, sizes[i], UI_ICON_STYLE_MONO);
        x += sizes[i] + 12;
    }
}

static void scene_icon_sizes(DrawList *dl)
{
    dl_rect(dl, dl_make_rect(0, 0, 640, 160), C(UI_COLOR_BACKGROUND));
    float sizes[] = {16, 24, 32, 64, 120};
    float x = 8;
    for (int i = 0; i < 5; ++i) {
        ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_CROSS, x, 8, sizes[i], UI_ICON_STYLE_COLOR);
        ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_R2, x, 8 + sizes[i] + 4 > 140 ? 8 : 8 + sizes[i] + 4, sizes[i], UI_ICON_STYLE_MONO);
        x += sizes[i] * 1.4f + 8;
    }
}

static const UiHint library_hints[] = {
    {{UI_ICON_CROSS, UI_ICON_NONE}, "Wybierz"},
    {{UI_ICON_SQUARE, UI_ICON_NONE}, "Opcje"},
    {{UI_ICON_TRIANGLE, UI_ICON_NONE}, "Szukaj"},
    {{UI_ICON_L1, UI_ICON_R1}, "Zakładki"},
    {{UI_ICON_R3, UI_ICON_NONE}, "Ulubione"},
    {{UI_ICON_CIRCLE, UI_ICON_NONE}, "Wstecz"},
};

static void scene_hints(DrawList *dl)
{
    dl_rect(dl, dl_make_rect(0, 960, 1920, 120), C(UI_COLOR_BACKGROUND));
    ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), library_hints, 6, atlas, 120, 975, UI_ALIGN_LEFT, UI_ICON_STYLE_MONO, NULL);
    static const UiHint dialog[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, "Potwierdź"},
                                    {{UI_ICON_CIRCLE, UI_ICON_NONE}, "Anuluj"},
                                    {{UI_ICON_OPTIONS, UI_ICON_NONE}, "Menu"}};
    ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), dialog, 3, atlas, 1800, 1025, UI_ALIGN_RIGHT, UI_ICON_STYLE_COLOR, NULL);
}

static const char *const names[] = {"Hollow Knight", "Celeste", "Wiedźmin 3: Dziki Gon — Edycja Kompletna",
                                    "Stardew Valley", "Hades", "Dead Cells", "Ori and the Will of the Wisps",
                                    "Terraria", "Żółw Ninja", "Factorio", "RimWorld", "Slay the Spire",
                                    "Into the Breach", "FTL: Faster Than Light", "Undertale", "Cuphead",
                                    "Disco Elysium", "Inside"};

static void scene_library(DrawList *dl)
{
    dl_gradient(dl, dl_make_rect(0, 0, 1920, 1080), 0, C(UI_COLOR_BACKGROUND_TOP), C(UI_COLOR_BACKGROUND_BOTTOM));
    dl_rect(dl, dl_make_rect(UI_MARGIN_X, UI_MARGIN_TOP, 5, 38), C(UI_COLOR_ACCENT));
    dl_text(dl, atlas, FONT_ROLE_SMALL, "PS5STEAM", 145, 124, C(UI_COLOR_TEXT), NULL);
    dl_text(dl, atlas, FONT_ROLE_SMALL, "Biblioteka · 1 234 gier", 1500, 124, C(UI_COLOR_MUTED), NULL);
    dl_arc(dl, 1780, 114, 16, 4, 0.8f, 4.2f, C(UI_COLOR_ACCENT), 1);
    static const char *const tabs[] = {"Wszystkie", "Zainstalowane", "Ulubione", "DLC i inne"};
    float x = 190;
    ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_L1, 120, 150, 40, UI_ICON_STYLE_MONO);
    for (int i = 0; i < 4; ++i) {
        int w = font_atlas_text_width(atlas, FONT_ROLE_SMALL, tabs[i]) + 40;
        if (i == 1)
            dl_rounded_rect(dl, dl_make_rect(x, 148, (float)w, 44), 22, C(UI_COLOR_ACCENT));
        dl_text(dl, atlas, FONT_ROLE_SMALL, tabs[i], x + 20, 180, C(i == 1 ? UI_COLOR_OVERLAY : UI_COLOR_TEXT), NULL);
        x += (float)w + 12;
    }
    ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_R1, x + 8, 150, 40, UI_ICON_STYLE_MONO);
    dl_push_clip(dl, dl_make_rect(0, 210, 1920, 750));
    int focus = 7;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < 18; ++i) {
            if ((pass == 0) == (i == focus))
                continue; /* the focused card is drawn last, above its neighbours */
            int col = i % UI_COVER_GRID_COLUMNS, row = i / UI_COVER_GRID_COLUMNS;
            float cx = 216.0f + (float)col * (UI_COVER_GRID_W + UI_COVER_GRID_GAP_X);
            float cy = 236.0f + (float)row * (UI_COVER_GRID_H + UI_COVER_GRID_GAP_Y);
            DlRect card = dl_make_rect(cx, cy, UI_COVER_GRID_W, UI_COVER_GRID_H);
            if (i == focus) {
                dl_push_transform(dl, UI_FOCUS_SCALE, cx + UI_COVER_GRID_W / 2.0f, cy + UI_COVER_GRID_H / 2.0f, 0, 0);
                dl_glow(dl, card, UI_RADIUS_COVER, UI_GLOW_SPREAD, dl_rgba(UI_COLOR_ACCENT, UI_ALPHA_GLOW));
            }
            dl_shadow(dl, dl_make_rect(cx, cy + UI_SHADOW_OFFSET_Y, UI_COVER_GRID_W, UI_COVER_GRID_H),
                      UI_RADIUS_COVER, UI_SHADOW_SOFTNESS, dl_rgba(UI_COLOR_SHADOW, UI_ALPHA_SHADOW));
            dl_image(dl, TEX_COVER_A + (uint32_t)(i % 4), card, dl_make_rect(0, 0, 1, 1), C(0xffffff),
                     UI_RADIUS_COVER);
            if (i == focus)
                dl_bordered_rect(dl, dl_make_rect(cx - 8, cy - 8, UI_COVER_GRID_W + 16, UI_COVER_GRID_H + 16),
                                 UI_RADIUS_COVER + 8, dl_rgba(0, 0), UI_FOCUS_RING, C(UI_COLOR_ACCENT));
            if (i % 5 == 1) {
                float bw = (float)font_atlas_text_width(atlas, FONT_ROLE_SMALL, "Zainstalowano") + 28.0f;
                dl_rounded_rect(dl, dl_make_rect(cx + 10, cy + 10, bw, 36), 18, dl_rgba(UI_COLOR_OVERLAY, 0.85f));
                dl_text(dl, atlas, FONT_ROLE_SMALL, "Zainstalowano", cx + 24, cy + 37, C(UI_COLOR_SUCCESS), NULL);
            }
            if (i == 4) {
                dl_rounded_rect(dl, dl_make_rect(cx + 12, cy + UI_COVER_GRID_H - 26, UI_COVER_GRID_W - 24, 10), 5,
                                dl_rgba(UI_COLOR_OVERLAY, 0.8f));
                dl_rounded_rect(dl, dl_make_rect(cx + 12, cy + UI_COVER_GRID_H - 26, (UI_COVER_GRID_W - 24) * 0.42f, 10),
                                5, C(UI_COLOR_ACCENT));
            }
            if (i % 7 == 3)
                dl_star(dl, cx + UI_COVER_GRID_W - 26, cy + 26, 14, C(UI_COLOR_WARNING), 0);
            dl_text_fit(dl, atlas, FONT_ROLE_SMALL, names[i], cx, cy + UI_COVER_GRID_H + 40, UI_COVER_GRID_W,
                        C(i == focus ? UI_COLOR_TEXT : UI_COLOR_MUTED), NULL);
            if (i == focus)
                dl_pop_transform(dl);
        }
    dl_pop_clip(dl);
    dl_rounded_rect(dl, dl_make_rect(1840, 236, 8, 700), 4, dl_rgba(UI_COLOR_TEXT, 0.12f));
    dl_rounded_rect(dl, dl_make_rect(1840, 236, 8, 180), 4, dl_rgba(UI_COLOR_TEXT, 0.6f));
    dl_rect(dl, dl_make_rect(0, 960, 1920, 1), dl_rgba(UI_COLOR_DIVIDER, 0.8f));
    ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), library_hints, 6, atlas, 1800, UI_HINT_BAR_Y, UI_ALIGN_RIGHT, UI_ICON_STYLE_MONO, NULL);
}

static const Scene scenes[] = {
    {"rects", 256, 160, 1, 0, 0, scene_rects},
    {"borders", 256, 160, 1, 0, 0, scene_borders},
    {"gradients", 256, 160, 1, 0, 0, scene_gradients},
    {"shadows", 256, 160, 1, 0, 0, scene_shadows},
    {"lines", 256, 160, 1, 0, 0, scene_lines},
    {"arcs", 256, 160, 1, 0, 0, scene_arcs},
    {"rotated", 256, 160, 1, 0, 0, scene_rotated},
    {"images", 320, 380, 1, 0, 0, scene_images},
    {"text", 640, 320, 1, 0, 0, scene_text},
    {"state", 256, 160, 1, 0, 0, scene_state},
    {"state-2x", 512, 320, 2, 0, 0, scene_state},
    {"icons", 1240, 280, 1, 0, 0, scene_icons},
    {"icon-sizes", 640, 160, 1, 0, 0, scene_icon_sizes},
    {"provider-logos", 720, 260, 1, 0, 0, scene_provider_logos},
    {"hints", 1920, 120, 1, 0, 960, scene_hints},
    {"library", 1920, 1080, 1, 0, 0, scene_library},
    {"library-half", 960, 540, 0.5f, 0, 0, scene_library},
};

static int render_scene(const Scene *s, uint32_t *pixels, DrawList *dl, DrawCpuStats *stats)
{
    DrawCpuTarget t = {pixels, (uint32_t)s->width, (uint32_t)s->height, (uint32_t)s->width, s->scale,
                       -s->origin_x * s->scale, -s->origin_y * s->scale};
    dl_reset(dl);
    s->build(dl);
    if (draw_cpu_clear(&t, 0x101820, NULL))
        return -1;
    return draw_cpu_render(dl, &t, &sources, NULL, stats);
}

static int write_scenes(const char *dir)
{
    DrawList *dl = dl_create(16384, 2048);
    if (!dl)
        return 1;
    for (unsigned k = 0; k < sizeof(scenes) / sizeof(scenes[0]); ++k) {
        const Scene *s = &scenes[k];
        uint32_t *pixels = memory_calloc((size_t)s->width * (size_t)s->height, 4);
        DrawCpuStats st;
        if (!pixels || render_scene(s, pixels, dl, &st)) {
            memory_free(pixels);
            dl_destroy(dl);
            return 1;
        }
        DlStats ds;
        dl_stats(dl, &ds);
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s.rgba", dir, s->name);
        FILE *f = fopen(path, "wb");
        unsigned char *bytes = (unsigned char *)pixels;
        for (size_t i = 0; f && i < (size_t)s->width * (size_t)s->height; ++i) {
            unsigned char px[4] = {(unsigned char)(pixels[i] & 255), (unsigned char)((pixels[i] >> 8) & 255),
                                   (unsigned char)((pixels[i] >> 16) & 255), (unsigned char)(pixels[i] >> 24)};
            fwrite(px, 1, 4, f);
        }
        (void)bytes;
        if (f)
            fclose(f);
        printf("{\"scene\":\"%s\",\"width\":%d,\"height\":%d,\"instances\":%u,\"runs\":%u,\"dropped\":%u,"
               "\"invalid\":%u,\"stack_errors\":%u,\"depth\":%u,\"drawn\":%u,\"culled\":%u,\"missing_textures\":%u,"
               "\"cpu_invalid\":%u}\n",
               s->name, s->width, s->height, ds.instances, ds.runs, ds.dropped, ds.invalid, ds.stack_errors, ds.depth,
               st.drawn, st.culled, st.missing_textures, st.invalid);
        memory_free(pixels);
    }
    dl_destroy(dl);
    return 0;
}

/* ---- checks ---- */

static uint32_t hash_pixels(const uint32_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static int count_differences(const uint32_t *a, const uint32_t *b, size_t n)
{
    int d = 0;
    for (size_t i = 0; i < n; ++i)
        d += a[i] != b[i];
    return d;
}

static void build_library_focus(DrawList *dl, int focus);

static void check_damage(void)
{
    const size_t n = 1920u * 1080u;
    uint32_t *a = memory_alloc(n * 4), *b = memory_alloc(n * 4);
    DrawList *one = dl_create(0, 0), *two = dl_create(0, 0);
    CHECK(a && b && one && two);
    if (!a || !b || !one || !two)
        goto done;
    DrawCpuTarget ta, tb;
    CHECK(!draw_cpu_target(&ta, a, 1920, 1080, 0) && !draw_cpu_target(&tb, b, 1920, 1080, 0));
    DlRect damage;
    build_library_focus(one, 7);
    build_library_focus(two, 7);
    CHECK(dl_damage(one, two, &damage) == 0); /* identical frames */
    dl_reset(two);
    build_library_focus(two, 8);
    int kind = dl_damage(one, two, &damage);
    CHECK(kind == 1);
    CHECK(damage.w > 0 && damage.w < 1920 && damage.h > 0 && damage.h < 1080);
    /* Full render of frame 1, partial update to frame 2 == full render of frame 2. */
    CHECK(!draw_cpu_render(one, &ta, &sources, NULL, NULL));
    CHECK(!draw_cpu_render(two, &tb, &sources, NULL, NULL));
    CHECK(!draw_cpu_clear(&ta, 0x101820, &damage));
    CHECK(!draw_cpu_render(two, &ta, &sources, &damage, NULL));
    int diff = count_differences(a, b, n);
    CHECK(diff == 0);
    printf("\"damage\":{\"kind\":%d,\"x\":%.0f,\"y\":%.0f,\"w\":%.0f,\"h\":%.0f,\"differences\":%d},", kind,
           damage.x, damage.y, damage.w, damage.h, diff);
    /* Structure change: full redraw. */
    dl_rect(two, dl_make_rect(0, 0, 10, 10), C(0xffffff));
    CHECK(dl_damage(one, two, &damage) == 2 && damage.w == 1920.0f && damage.h == 1080.0f);
    CHECK(dl_damage(NULL, two, &damage) == 2);
    /* Determinism: two renders are byte-identical. */
    CHECK(!draw_cpu_render(two, &ta, &sources, NULL, NULL));
    uint32_t h1 = hash_pixels(a, n);
    CHECK(!draw_cpu_render(two, &ta, &sources, NULL, NULL));
    CHECK(h1 == hash_pixels(a, n));
done:
    dl_destroy(one);
    dl_destroy(two);
    memory_free(a);
    memory_free(b);
}

/* A grid of focusable cards; only the focus differs between two frames. */
static void build_library_focus(DrawList *dl, int focus)
{
    dl_gradient(dl, dl_make_rect(0, 0, 1920, 1080), 0, C(UI_COLOR_BACKGROUND_TOP), C(UI_COLOR_BACKGROUND_BOTTOM));
    for (int i = 0; i < 12; ++i) {
        float x = 216.0f + (float)(i % 6) * 252.0f, y = 236.0f + (float)(i / 6) * 414.0f;
        DlRect card = dl_make_rect(x, y, UI_COVER_GRID_W, UI_COVER_GRID_H);
        int focused = i == focus;
        if (focused)
            dl_push_transform(dl, UI_FOCUS_SCALE, x + 114, y + 171, 0, 0);
        if (focused)
            dl_glow(dl, card, UI_RADIUS_COVER, UI_GLOW_SPREAD, dl_rgba(UI_COLOR_ACCENT, UI_ALPHA_GLOW));
        dl_shadow(dl, card, UI_RADIUS_COVER, UI_SHADOW_SOFTNESS, dl_rgba(UI_COLOR_SHADOW, UI_ALPHA_SHADOW));
        dl_image(dl, TEX_COVER_A + (uint32_t)(i % 4), card, dl_make_rect(0, 0, 1, 1), C(0xffffff), UI_RADIUS_COVER);
        dl_bordered_rect(dl, dl_make_rect(x - 8, y - 8, UI_COVER_GRID_W + 16, UI_COVER_GRID_H + 16), 20,
                         dl_rgba(0, 0), UI_FOCUS_RING, dl_rgba(UI_COLOR_ACCENT, focused ? 1.0f : 0.0f));
        dl_text_fit(dl, atlas, FONT_ROLE_SMALL, names[i], x, y + UI_COVER_GRID_H + 40, UI_COVER_GRID_W,
                    C(focused ? UI_COLOR_TEXT : UI_COLOR_MUTED), NULL);
        if (focused)
            dl_pop_transform(dl);
    }
}

static uint64_t rng_state = 0x9e3779b97f4a7c15ull;
static uint32_t rng(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)(rng_state >> 16);
}

static float rng_float(void)
{
    static const float special[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 1e-30f, -1e-30f, 1e30f, -1e30f, 3.4e38f,
                                    -3.4e38f, 1920.0f, 1080.0f, 65535.0f, -65536.0f};
    uint32_t r = rng();
    if (r % 7 == 0)
        return special[(r >> 8) % (sizeof(special) / sizeof(special[0]))];
    if (r % 11 == 0) {
        uint32_t bits = rng();
        float f;
        memcpy(&f, &bits, 4); /* any bit pattern: NaN, Inf, denormals */
        return f;
    }
    return ((float)(rng() % 400000) - 100000.0f) / 37.0f;
}

static void check_malformed(void)
{
    uint32_t *pixels = memory_calloc(256u * 160u, 4);
    DrawList *dl = dl_create(4096, 4096);
    CHECK(pixels && dl);
    if (!pixels || !dl)
        goto done;
    DrawCpuTarget t = {pixels, 256, 160, 256, 1, 0, 0};
    DrawCpuStats st;
    /* Unvalidated instances: bad shapes, NaN/Inf, huge and negative sizes. */
    for (int i = 0; i < 3000; ++i) {
        DlInstance in;
        float *f = (float *)&in;
        for (int k = 0; k < 24; ++k)
            f[k] = rng_float();
        if (i % 3 == 0) { /* plausible geometry, random parameters */
            in.rect[0] = (float)(rng() % 300) - 20.0f;
            in.rect[1] = (float)(rng() % 200) - 20.0f;
            in.rect[2] = (float)(rng() % 120);
            in.rect[3] = (float)(rng() % 120);
            in.params[3] = (float)(rng() % 10);
        }
        dl_test_append_raw(dl, &in, i % 5 == 0 ? TEX_COVER_A + (uint32_t)(i % 4) : i % 13 == 0 ? TEX_BROKEN : 0);
    }
    CHECK(!draw_cpu_render(dl, &t, &sources, NULL, &st));
    CHECK(st.invalid > 0);
    printf("\"fuzz\":{\"drawn\":%u,\"culled\":%u,\"invalid\":%u,\"missing\":%u},", st.drawn, st.culled, st.invalid,
           st.missing_textures);
    /* Corrupted run bookkeeping is skipped, not trusted. */
    dl_reset(dl);
    dl_rect(dl, dl_make_rect(0, 0, 10, 10), C(0xffffff));
    CHECK(!dl_test_set_run(dl, 0, 5, 100, 0, dl_make_rect(0, 0, 0, 0)));
    CHECK(!draw_cpu_render(dl, &t, &sources, NULL, &st) && st.invalid == 100 && st.drawn == 0);
    dl_reset(dl);
    dl_rect(dl, dl_make_rect(0, 0, 10, 10), C(0xffffff));
    float nan = 0.0f / 0.0f;
    CHECK(!dl_test_set_run(dl, 0, 0, 1, 1, dl_make_rect(nan, 0, 10, 10)));
    CHECK(!draw_cpu_render(dl, &t, &sources, NULL, &st) && st.invalid == 1);
    /* Broken texture descriptors are counted as missing. */
    dl_reset(dl);
    CHECK(!dl_image(dl, TEX_BROKEN, dl_make_rect(0, 0, 50, 50), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0));
    CHECK(!dl_image(dl, 77, dl_make_rect(0, 0, 50, 50), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0));
    CHECK(!dl_text(dl, atlas, 0, "A", 10, 100, C(0xffffff), NULL));
    DrawCpuSources none = {NULL, NULL, NULL};
    CHECK(!draw_cpu_render(dl, &t, &none, NULL, &st) && st.missing_textures == 3);
    CHECK(!draw_cpu_render(dl, &t, NULL, NULL, &st) && st.missing_textures == 3);
    /* Invalid targets and damage. */
    DrawCpuTarget bad = t;
    bad.stride = 100;
    CHECK(draw_cpu_render(dl, &bad, &sources, NULL, &st) == -1 && errno == EINVAL);
    bad = t;
    bad.scale = 0;
    CHECK(draw_cpu_render(dl, &bad, &sources, NULL, &st) == -1 && errno == EINVAL);
    bad = t;
    bad.scale = nan;
    CHECK(draw_cpu_render(dl, &bad, &sources, NULL, &st) == -1);
    bad = t;
    bad.pixels = NULL;
    CHECK(draw_cpu_clear(&bad, 0, NULL) == -1);
    CHECK(draw_cpu_render(NULL, &t, &sources, NULL, &st) == -1);
    DlRect damage = {0, 0, -5, 10};
    CHECK(draw_cpu_render(dl, &t, &sources, &damage, &st) == -1);
    damage = dl_make_rect(nan, 0, 5, 5);
    CHECK(draw_cpu_clear(&t, 0, &damage) == -1);
    CHECK(draw_cpu_target(&bad, pixels, 0, 10, 0) == -1 && draw_cpu_target(&bad, pixels, 9000, 10, 0) == -1);
    CHECK(draw_cpu_target(&bad, pixels, 100, 10, 50) == -1 && draw_cpu_target(&bad, NULL, 100, 10, 0) == -1);
    CHECK(!draw_cpu_target(&bad, pixels, 256, 160, 0) && bad.scale > 0.13f && bad.scale < 0.14f);
    /* Damage outside the target draws nothing. */
    memset(pixels, 0, 256u * 160u * 4u);
    dl_reset(dl);
    dl_rect(dl, dl_make_rect(0, 0, 256, 160), C(0xffffff));
    damage = dl_make_rect(5000, 5000, 10, 10);
    CHECK(!draw_cpu_render(dl, &t, &sources, &damage, &st) && st.pixels == 0);
    damage = dl_make_rect(10, 20, 30, 40);
    CHECK(!draw_cpu_render(dl, &t, &sources, &damage, &st) && st.pixels == 1200u);
done:
    dl_destroy(dl);
    memory_free(pixels);
}

static void check_api(void)
{
    errno = 0;
    CHECK(!dl_create(DL_INSTANCE_LIMIT + 1, 0) && errno == EINVAL);
    CHECK(!dl_create(0, DL_RUN_LIMIT + 1) && errno == EINVAL);
    CHECK(dl_bytes(0, 0) == dl_bytes(DL_DEFAULT_INSTANCES, DL_DEFAULT_RUNS));
    CHECK(dl_bytes(DL_DEFAULT_INSTANCES, DL_DEFAULT_RUNS) < 1024u * 1024u);
    MemoryStats before, during;
    memory_stats(&before);
    DrawList *dl = dl_create(0, 0);
    memory_stats(&during);
    CHECK(dl && during.current - before.current >= dl_bytes(0, 0));
    DlStats s;
    dl_stats(dl, &s);
    CHECK(s.capacity == DL_DEFAULT_INSTANCES && s.run_capacity == DL_DEFAULT_RUNS && !s.instances);
    float nan = 0.0f / 0.0f, inf = 1.0f / 0.0f;
    /* Validation. */
    CHECK(dl_rect(dl, dl_make_rect(nan, 0, 1, 1), C(0)) == -1 && errno == EINVAL);
    CHECK(dl_rect(dl, dl_make_rect(0, 0, -1, 1), C(0)) == -1 && errno == EINVAL);
    CHECK(dl_rect(dl, dl_make_rect(0, 0, inf, 1), C(0)) == -1);
    CHECK(dl_rect(dl, dl_make_rect(2e5f, 0, 1, 1), C(0)) == -1);
    CHECK(dl_rounded_rect(dl, dl_make_rect(0, 0, 1, 1), -2, C(0)) == -1);
    CHECK(dl_rect(dl, dl_make_rect(0, 0, 1, 1), (DlColor){0, nan, 0, 1}) == -1);
    CHECK(dl_arc(dl, 0, 0, 10, 2, nan, 1, C(0), 1) == -1);
    CHECK(dl_rotated_rect(dl, dl_make_rect(0, 0, 1, 1), 0, 5000, C(0)) == -1);
    CHECK(dl_capsule(dl, 0, 0, inf, 0, 1, C(0)) == -1);
    CHECK(dl_image(dl, 0, dl_make_rect(0, 0, 1, 1), dl_make_rect(0, 0, 1, 1), C(0), 0) == -1);
    CHECK(dl_image(dl, DL_FONT_TEXTURE, dl_make_rect(0, 0, 1, 1), dl_make_rect(0, 0, 1, 1), C(0), 0) == -1);
    CHECK(dl_image(dl, 5, dl_make_rect(0, 0, 1, 1), dl_make_rect(nan, 0, 1, 1), C(0), 0) == -1);
    CHECK(dl_rect(NULL, dl_make_rect(0, 0, 1, 1), C(0)) == -1 && errno == EINVAL);
    dl_stats(dl, &s);
    CHECK(s.instances == 0 && s.invalid == 12);
    /* Culling: zero size, transparent, outside the canvas or clip. */
    CHECK(!dl_rect(dl, dl_make_rect(0, 0, 0, 10), C(0)));
    CHECK(!dl_rect(dl, dl_make_rect(0, 0, 10, 10), dl_rgba(0, 0)));
    CHECK(!dl_rect(dl, dl_make_rect(-500, 0, 100, 10), C(0)));
    CHECK(!dl_rect(dl, dl_make_rect(1930, 0, 100, 10), C(0)));
    CHECK(!dl_arc(dl, 100, 100, 10, 2, 0, -1, C(0), 1));
    CHECK(!dl_push_clip(dl, dl_make_rect(0, 0, 100, 100)));
    CHECK(!dl_rect(dl, dl_make_rect(200, 200, 10, 10), C(0)));
    dl_pop_clip(dl);
    dl_stats(dl, &s);
    CHECK(s.instances == 0 && s.runs == 0);
    /* Clamped colours, opacity and transform recorded into the instance. */
    CHECK(!dl_push_opacity(dl, 0.5f));
    CHECK(!dl_push_transform(dl, 2.0f, 100, 100, 10, 0));
    CHECK(!dl_rounded_rect(dl, dl_make_rect(100, 100, 10, 20), 3, dl_rgba(0xff8000, 2.0f)));
    dl_pop_transform(dl);
    dl_pop_opacity(dl);
    uint32_t count;
    const DlInstance *in = dl_instances(dl, &count);
    CHECK(count == 1 && in[0].rect[0] == 110.0f && in[0].rect[1] == 100.0f && in[0].rect[2] == 20.0f &&
          in[0].rect[3] == 40.0f && in[0].params[0] == 6.0f && in[0].color_top[3] == 0.5f &&
          in[0].color_top[0] == 1.0f && in[0].params[3] == DL_SHAPE_ROUNDED_RECT);
    /* Stack limits. */
    for (unsigned i = 0; i < DL_STACK_DEPTH; ++i)
        CHECK(!dl_push_clip(dl, dl_make_rect(0, 0, 1920, 1080)));
    CHECK(dl_push_clip(dl, dl_make_rect(0, 0, 1, 1)) == -1 && errno == EOVERFLOW);
    for (unsigned i = 0; i < DL_STACK_DEPTH; ++i)
        dl_pop_clip(dl);
    dl_pop_clip(dl);
    dl_pop_transform(dl);
    dl_pop_opacity(dl);
    CHECK(dl_push_transform(dl, -1, 0, 0, 0, 0) == -1 && dl_push_opacity(dl, nan) == -1);
    dl_stats(dl, &s);
    CHECK(s.stack_errors == 4 && s.depth == 0);
    /* Verifier: transformed instances out of range are rejected (zoom stacks
     * multiply sizes); the largest untransformed rectangle is still accepted. */
    dl_reset(dl);
    for (int i = 0; i < 4; ++i)
        CHECK(!dl_push_transform(dl, 64.0f, 0, 0, 0, 0));
    CHECK(dl_rect(dl, dl_make_rect(0, 0, 1000, 1000), C(0xffffff)) == -1 && errno == EINVAL);
    CHECK(dl_capsule(dl, 0, 0, 1000, 0, 4, C(0xffffff)) == -1 && errno == EINVAL);
    for (int i = 0; i < 4; ++i)
        dl_pop_transform(dl);
    CHECK(!dl_rect(dl, dl_make_rect(-DL_COORD_LIMIT, 0, 2.0f * DL_COORD_LIMIT, 10), C(0xffffff)));
    dl_stats(dl, &s);
    CHECK(s.instances == 1 && s.invalid == 2 && s.depth == 0);
    /* Runs: textures and clips split runs; shapes join textured runs. */
    dl_reset(dl);
    dl_rect(dl, dl_make_rect(0, 0, 10, 10), C(0));
    dl_image(dl, 5, dl_make_rect(0, 0, 10, 10), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0);
    dl_rect(dl, dl_make_rect(0, 0, 10, 10), C(0));
    dl_image(dl, 5, dl_make_rect(0, 0, 10, 10), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0);
    dl_image(dl, 6, dl_make_rect(0, 0, 10, 10), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0);
    dl_push_clip(dl, dl_make_rect(0, 0, 50, 50));
    dl_rect(dl, dl_make_rect(0, 0, 10, 10), C(0));
    dl_text(dl, atlas, 2, "Ab", 0, 30, C(0xffffff), NULL);
    dl_pop_clip(dl);
    const DlRun *runs = dl_runs(dl, &count);
    CHECK(count == 3 && runs[0].count == 4 && runs[0].texture == 5 && runs[1].texture == 6 && runs[1].count == 1 &&
          runs[2].clipped == 1 && runs[2].count == 3 && runs[2].texture == 0 && runs[2].clip.w == 50.0f);
    in = dl_instances(dl, &count);
    CHECK(count == 8 && in[6].params[3] == DL_SHAPE_GLYPH && in[6].params[2] == DL_FONT_SLOT &&
          in[6].params[0] == 0.0f && in[6].extra[2] > in[6].extra[0]);
    /* Arena overflow drops primitives, keeps the frame consistent. */
    DrawList *small = dl_create(4, 2);
    CHECK(small != NULL);
    int full = 0;
    for (int i = 0; i < 10; ++i)
        if (dl_rect(small, dl_make_rect((float)i, 0, 10, 10), C(0x808080)) == -1 && errno == ENOSPC)
            ++full;
    dl_stats(small, &s);
    CHECK(full == 6 && s.instances == 4 && s.dropped == 6);
    DlRect damage;
    CHECK(dl_damage(small, small, &damage) == 2);
    dl_reset(small);
    for (uint32_t i = 0; i < 3; ++i)
        dl_image(small, 5 + i, dl_make_rect(0, 0, 10, 10), dl_make_rect(0, 0, 1, 1), C(0xffffff), 0);
    dl_stats(small, &s);
    CHECK(s.runs == 2 && s.instances == 2 && s.dropped == 1);
    dl_reset(small);
    CHECK(dl_text(small, atlas, 2, "abcdefgh", 0, 30, C(0xffffff), NULL) == -1 && errno == ENOSPC);
    dl_destroy(small);
    /* Text. */
    dl_reset(dl);
    float adv = -1;
    CHECK(dl_text(dl, atlas, 2, "Zażółć", 10.4f, 30.6f, C(0xffffff), &adv) == 0);
    CHECK(adv == (float)font_atlas_text_width(atlas, 2, "Zażółć"));
    in = dl_instances(dl, &count);
    CHECK(count == 6 && in[0].rect[0] == (float)(10 + font_atlas_glyph(atlas, 2, 'Z')->left));
    CHECK(dl_text(dl, atlas, 2, "€ i 😀", 0, 30, C(0xffffff), NULL) == 2); /* two missing glyphs -> '?' */
    CHECK(dl_text(dl, atlas, 4, "x", 0, 30, C(0xffffff), NULL) == -1 && errno == EINVAL);
    CHECK(dl_text(dl, NULL, 1, "x", 0, 30, C(0xffffff), NULL) == -1);
    CHECK(dl_text(dl, atlas, 1, NULL, 0, 30, C(0xffffff), NULL) == -1);
    char *long_text = memory_alloc(FONT_TEXT_LIMIT + 1);
    if (long_text) {
        memset(long_text, 'a', FONT_TEXT_LIMIT);
        long_text[FONT_TEXT_LIMIT] = 0;
        CHECK(dl_text(dl, atlas, 1, long_text, 0, 30, C(0xffffff), NULL) == -1 && errno == EINVAL);
        CHECK(font_atlas_text_width(atlas, 1, long_text) == -1);
        long_text[FONT_TEXT_LIMIT - 1] = 0;
        CHECK(font_atlas_text_width(atlas, 1, long_text) > 0);
        memory_free(long_text);
    }
    dl_reset(dl);
    const char *name = "Bardzo długa nazwa gry, która się nie mieści";
    CHECK(dl_text_fit(dl, atlas, 2, name, 0, 30, 200, C(0xffffff), &adv) == 0);
    in = dl_instances(dl, &count);
    CHECK(adv <= 200.0f && adv > 150.0f && count > 3);
    const FontGlyph *ellipsis = font_atlas_glyph(atlas, 2, 0x2026);
    CHECK(ellipsis && in[count - 1].rect[2] == (float)ellipsis->width);
    dl_reset(dl);
    CHECK(dl_text_fit(dl, atlas, 2, "Krótka", 0, 30, 400, C(0xffffff), &adv) == 0 &&
          adv == (float)font_atlas_text_width(atlas, 2, "Krótka"));
    CHECK(dl_text_fit(dl, atlas, 2, name, 0, 30, 3, C(0xffffff), &adv) == 0 && adv == 0.0f);
    CHECK(dl_text_fit(dl, atlas, 2, name, 0, 30, nan, C(0xffffff), &adv) == -1);
    /* sincos accuracy against known values and identities. */
    float maxerr = 0;
    for (int i = -2000; i <= 2000; ++i) {
        float a = (float)i * 0.01f, sn, cs;
        dl_sincos(a, &sn, &cs);
        float e = sn * sn + cs * cs - 1.0f;
        if (e < 0)
            e = -e;
        if (e > maxerr)
            maxerr = e;
    }
    float s1, c1;
    dl_sincos(1.5707964f, &s1, &c1);
    CHECK(maxerr < 1e-5f && s1 > 0.99999f && c1 < 1e-5f && c1 > -1e-5f);
    dl_sincos(nan, &s1, &c1);
    CHECK(s1 == 0.0f && c1 == 1.0f);
    /* dl_instance_bounds rejects malformed instances. */
    DlInstance bad;
    memset(&bad, 0, sizeof(bad));
    bad.params[3] = 9;
    DlRect r;
    CHECK(dl_instance_bounds(&bad, 1, &r) == -1);
    bad.params[3] = 1.5f;
    CHECK(dl_instance_bounds(&bad, 1, &r) == -1);
    bad.params[3] = 0;
    bad.rect[2] = -1;
    CHECK(dl_instance_bounds(&bad, 1, &r) == -1);
    bad.rect[2] = 10;
    bad.extra[3] = nan;
    CHECK(dl_instance_bounds(&bad, 1, &r) == -1);
    bad.extra[3] = 0;
    bad.rect[3] = 10;
    CHECK(!dl_instance_bounds(&bad, 1, &r) && r.x == -1.0f && r.w == 12.0f);
    printf("\"sincos_error\":%.3g,", (double)maxerr);
    dl_destroy(dl);
    dl_destroy(NULL);
    dl_reset(NULL);
    CHECK(dl_instances(NULL, &count) == NULL && count == 0);
}

static void check_atlas(void)
{
    unsigned w = 0, h = 0;
    const uint8_t *pixels = font_atlas_pixels(atlas, &w, &h);
    CHECK(pixels && w == FONT_ATLAS_WIDTH && h > 0 && h <= FONT_ATLAS_MAX_HEIGHT && h % 8 == 0);
    CHECK(font_atlas_bytes(atlas) == (size_t)w * h);
    /* Every glyph inside the atlas, no overlap (occupancy map). */
    uint8_t *used = memory_calloc((size_t)w * h, 1);
    int overlap = 0, outside = 0, glyphs = 0;
    /* Polish, then English (ASCII) and the Romanian comma-below letters of docs/I18N.md (stage E0). */
    const char *polish = "aąbcćdeęfghijklłmnńoóprsśtuwyzźżAĄBCĆDEĘFGHIJKLŁMNŃOÓPRSŚTUWYZŹŻ0123456789–—…“”‘’™·"
                         "qvxQVX!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~ ȘșȚț";
    for (int role = 0; role < FONT_ROLE_COUNT; ++role) {
        CHECK(font_atlas_ascent(role) > 0 && font_atlas_line_height(role) > font_atlas_ascent(role) / 2);
        for (uint32_t code = 0; code < 0x3000; ++code) {
            const FontGlyph *g = font_atlas_glyph(atlas, role, code);
            if (!g)
                continue;
            ++glyphs;
            CHECK(g->code == code);
            if ((unsigned)g->x + g->width > w || (unsigned)g->y + g->height > h) {
                ++outside;
                continue;
            }
            for (unsigned y = 0; used && y < g->height; ++y)
                for (unsigned x = 0; x < g->width; ++x)
                    overlap += used[(size_t)(g->y + y) * w + g->x + x]++ != 0;
        }
    }
    const char *p = polish;
    uint32_t code;
    int missing_polish = 0;
    while ((code = font_utf8_next(&p)))
        missing_polish += !font_atlas_has_glyph(atlas, code);
    CHECK(glyphs == 4 * 331 && !overlap && !outside && !missing_polish);
    CHECK(font_atlas_glyph(atlas, 0, 0x20ac) == NULL && font_atlas_glyph(atlas, 9, 'A') == NULL &&
          font_atlas_glyph(NULL, 0, 'A') == NULL && font_atlas_glyph(atlas, -1, 'A') == NULL);
    int miss = 0;
    CHECK(font_atlas_glyph_or_fallback(atlas, 1, 0x1F600, &miss)->code == '?' && miss == 1);
    CHECK(font_atlas_text_width(atlas, 7, "x") == -1 && font_atlas_text_width(atlas, 1, NULL) == -1);
    CHECK(font_atlas_ascent(4) == -1 && font_atlas_line_height(-1) == -1);
    /* UTF-8 decoder rules (same as renderer ui_next_utf8). */
    const char *u = "\xc3\x28\xe2\x82\xac\xf0\x9f\x98\x80\xed\xa0\x80\xc0\xaf";
    uint32_t seq[8];
    int n = 0;
    while (n < 8 && (seq[n] = font_utf8_next(&u)))
        ++n;
    CHECK(n == 8 && seq[0] == '?' && seq[1] == '(' && seq[2] == 0x20ac && seq[3] == 0x1f600 && seq[4] == '?');
    printf("\"atlas\":{\"width\":%u,\"height\":%u,\"bytes\":%zu,\"glyphs\":%d},", w, h, font_atlas_bytes(atlas),
           glyphs);
    memory_free(used);
}

/* ---- icons ---- */

/* provider >= 0: that platform logo instead of icon (style -1: the cover badge). */
static int box_check(UiIcon icon, int provider, int style, float size, int *outside, int *inside)
{
    const int W = 260, H = 160;
    uint32_t *pixels = memory_calloc((size_t)W * H, 4);
    DrawList *dl = dl_create(256, 32);
    int rc = -1;
    if (!pixels || !dl)
        goto done;
    DrawCpuTarget t = {pixels, (uint32_t)W, (uint32_t)H, (uint32_t)W, 1, 0, 0};
    float x = 20.25f, y = 30.5f, w = provider >= 0 ? size : ui_icon_width(icon, size);
    int drawn = provider < 0 ? ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), icon, x, y, size, style) :
                style < 0 ? ui_provider_badge(dl, ui_palette(UI_THEME_STEAM), (unsigned)provider, x, y, size) :
                ui_provider_logo(dl, ui_palette(UI_THEME_STEAM), (unsigned)provider, x, y, size, style);
    if (drawn || draw_cpu_render(dl, &t, &sources, NULL, NULL))
        goto done;
    *outside = *inside = 0;
    for (int j = 0; j < H; ++j)
        for (int i = 0; i < W; ++i) {
            if (!pixels[j * W + i])
                continue;
            int in = (float)i + 1.0f >= x - 1.0f && (float)i <= x + w + 1.0f && (float)j + 1.0f >= y - 1.0f &&
                     (float)j <= y + size + 1.0f;
            if (in)
                ++*inside;
            else
                ++*outside;
        }
    rc = 0;
done:
    dl_destroy(dl);
    memory_free(pixels);
    return rc;
}

static int icon_box_check(UiIcon icon, int style, float size, int *outside, int *inside)
{
    return box_check(icon, -1, style, size, outside, inside);
}

/* Platform logos (item 66): inside their box at every style and size, ids/labels, invalid arguments. */
static void check_provider_logos(int *total_outside, int *empty)
{
    for (int p = 0; p < 4; ++p) {
        CHECK(ui_provider_id((unsigned)p) && ui_provider_label((unsigned)p));
        for (int q = 0; q < p; ++q)
            CHECK(strcmp(ui_provider_id((unsigned)p), ui_provider_id((unsigned)q)));
        int styles[] = {UI_ICON_STYLE_MONO, UI_ICON_STYLE_COLOR, UI_ICON_STYLE_INVERSE, UI_ICON_STYLE_MONO | UI_ICON_STYLE_DISABLED, -1};
        float sizes[] = {UI_ICON_SIZE_MIN, 20, 28, 40, 120};
        for (unsigned s = 0; s < 5; ++s)
            for (unsigned z = 0; z < 5; ++z) {
                int out = 0, in = 0;
                CHECK(!box_check(UI_ICON_NONE, p, styles[s], sizes[z], &out, &in));
                *total_outside += out;
                *empty += sizes[z] >= 20 && in < 100;
            }
    }
    CHECK(!ui_provider_id(4) && !ui_provider_label(99) && !strcmp(ui_provider_label(1), "Epic Games"));
    DrawList *dl = dl_create(64, 8);
    CHECK(dl != NULL);
    CHECK(ui_provider_logo(dl, ui_palette(UI_THEME_STEAM), 4, 0, 0, 40, 0) == -1 && errno == EINVAL);
    CHECK(ui_provider_logo(NULL, ui_palette(UI_THEME_STEAM), 0, 0, 0, 40, 0) == -1 && ui_provider_logo(dl, ui_palette(UI_THEME_STEAM), 0, 0, 0, 2, 0) == -1);
    CHECK(ui_provider_logo(dl, ui_palette(UI_THEME_STEAM), 0, 0, 0, 40, 3) == -1 && ui_provider_badge(dl, ui_palette(UI_THEME_STEAM), 9, 0, 0, 40) == -1);
    CHECK(ui_provider_badge(dl, ui_palette(UI_THEME_STEAM), 0, 0.0f / 0.0f, 0, 40) == -1 && ui_provider_badge(dl, ui_palette(UI_THEME_STEAM), 0, 0, 0, 600) == -1);
    DlStats s;
    dl_stats(dl, &s);
    CHECK(s.instances == 0 && s.depth == 0);
    DrawList *tiny = dl_create(2, 8);
    CHECK(tiny && ui_provider_badge(tiny, ui_palette(UI_THEME_STEAM), 1, 0, 0, 40) == -1 && errno == ENOSPC);
    dl_destroy(tiny);
    dl_destroy(dl);
}

static void check_icons(void)
{
    int total_outside = 0, empty = 0;
    for (int i = 1; i < UI_ICON_COUNT; ++i) {
        CHECK(ui_icon_id((UiIcon)i) && ui_icon_label((UiIcon)i) && ui_icon_width((UiIcon)i, 40) >= 40);
        for (int j = 1; j < i; ++j)
            CHECK(strcmp(ui_icon_id((UiIcon)i), ui_icon_id((UiIcon)j)));
        for (int style = 0; style < 3; ++style)
            for (int dis = 0; dis < 2; ++dis) {
                int out = 0, in = 0;
                CHECK(!icon_box_check((UiIcon)i, style | (dis ? UI_ICON_STYLE_DISABLED : 0), 40, &out, &in));
                total_outside += out;
                empty += in < 200;
            }
        int out = 0, in = 0;
        CHECK(!icon_box_check((UiIcon)i, UI_ICON_STYLE_MONO, UI_ICON_SIZE_MIN, &out, &in));
        total_outside += out;
        CHECK(!icon_box_check((UiIcon)i, UI_ICON_STYLE_MONO, 120, &out, &in));
        total_outside += out;
    }
    check_provider_logos(&total_outside, &empty);
    CHECK(total_outside == 0 && empty == 0);
    /* Invalid arguments. */
    DrawList *dl = dl_create(512, 64);
    CHECK(dl != NULL);
    CHECK(ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_NONE, 0, 0, 40, 0) == -1 && errno == EINVAL);
    CHECK(ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_COUNT, 0, 0, 40, 0) == -1 && errno == EINVAL);
    CHECK(ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), (UiIcon)-3, 0, 0, 40, 0) == -1);
    CHECK(ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_CROSS, 0, 0, 4, 0) == -1 && ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_CROSS, 0, 0, 600, 0) == -1);
    CHECK(ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_CROSS, 0, 0, 0.0f / 0.0f, 0) == -1);
    CHECK(ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_CROSS, 0.0f / 0.0f, 0, 40, 0) == -1);
    CHECK(ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_CROSS, 0, 0, 40, 3) == -1 && ui_icon_draw(NULL, ui_palette(UI_THEME_STEAM), UI_ICON_CROSS, 0, 0, 40, 0) == -1);
    CHECK(ui_icon_width(UI_ICON_NONE, 40) < 0 && ui_icon_width(UI_ICON_L1, 2) < 0 && !ui_icon_id(UI_ICON_COUNT) &&
          !ui_icon_label(UI_ICON_NONE));
    CHECK(!strcmp(ui_icon_label(UI_ICON_CROSS), "Krzyżyk") && !strcmp(ui_icon_id(UI_ICON_R3), "r3"));
    DlStats s;
    dl_stats(dl, &s);
    CHECK(s.instances == 0 && s.depth == 0);
    /* Disabled style leaves no opacity pushed. */
    CHECK(!ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_TOUCHPAD, 0, 0, 40, UI_ICON_STYLE_DISABLED));
    dl_stats(dl, &s);
    CHECK(s.depth == 0 && s.instances > 0);
    /* Full list: ENOSPC, still balanced. */
    DrawList *tiny = dl_create(3, 8);
    CHECK(tiny && ui_icon_draw(tiny, ui_palette(UI_THEME_STEAM), UI_ICON_DPAD, 0, 0, 40, UI_ICON_STYLE_DISABLED) == -1 && errno == ENOSPC);
    dl_stats(tiny, &s);
    CHECK(s.depth == 0 && s.dropped > 0);
    dl_destroy(tiny);
    /* Verifier: out of range after a transform is EINVAL, not ENOSPC. */
    dl_reset(dl);
    for (int i = 0; i < 3; ++i)
        CHECK(!dl_push_transform(dl, 64.0f, 0, 0, 0, 0));
    CHECK(ui_icon_draw(dl, ui_palette(UI_THEME_STEAM), UI_ICON_CROSS, 0, 0, 40, 0) == -1 && errno == EINVAL);
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), library_hints, 2, atlas, 0, 0, UI_ALIGN_LEFT, 0, NULL) == -1 && errno == EINVAL);
    for (int i = 0; i < 3; ++i)
        dl_pop_transform(dl);
    dl_stats(dl, &s);
    CHECK(s.depth == 0 && s.dropped == 0 && s.invalid > 0);
    /* Hint bar: measurement, alignment, limits, missing glyphs. */
    float width = 0, width2 = 0;
    CHECK(ui_hint_bar(NULL, ui_palette(UI_THEME_STEAM), library_hints, 6, atlas, 0, 0, UI_ALIGN_LEFT, 0, &width) == 0 && width > 600);
    dl_reset(dl);
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), library_hints, 6, atlas, 1800, 978, UI_ALIGN_RIGHT, 0, &width2) == 0 && width2 == width);
    uint32_t count;
    const DlInstance *in = dl_instances(dl, &count);
    float left = 1e9f, right = -1e9f;
    for (uint32_t i = 0; i < count; ++i) {
        DlRect b;
        if (!dl_instance_bounds(&in[i], 0, &b)) {
            if (b.x < left)
                left = b.x;
            if (b.x + b.w > right)
                right = b.x + b.w;
        }
    }
    CHECK(right <= 1800.5f && right > 1790.0f && left >= 1800.0f - width - 0.5f && left < 1800.0f - width + 10.0f);
    dl_reset(dl);
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), library_hints, 6, atlas, 960, 978, UI_ALIGN_CENTER, UI_ICON_STYLE_COLOR, NULL) == 0);
    UiHint many[UI_HINT_LIMIT + 1];
    for (int i = 0; i <= (int)UI_HINT_LIMIT; ++i)
        many[i] = library_hints[0];
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), many, UI_HINT_LIMIT + 1, atlas, 0, 0, 0, 0, NULL) == -1 && errno == EINVAL);
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), many, UI_HINT_LIMIT, atlas, 0, 0, 0, 0, NULL) == 0);
    UiHint broken[] = {{{UI_ICON_NONE, UI_ICON_NONE}, NULL}};
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), broken, 1, atlas, 0, 0, 0, 0, NULL) == -1);
    UiHint bad_icon[] = {{{(UiIcon)99, UI_ICON_NONE}, "x"}};
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), bad_icon, 1, atlas, 0, 0, 0, 0, NULL) == -1);
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), library_hints, 1, NULL, 0, 0, 0, 0, NULL) == -1);
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), NULL, 1, atlas, 0, 0, 0, 0, NULL) == -1 && ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), NULL, 0, atlas, 0, 0, 0, 0, NULL) == 0);
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), library_hints, 1, atlas, 0, 0, 5, 0, NULL) == -1);
    UiHint euro[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, "Kup €"}};
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), euro, 1, atlas, 0, 0, 0, 0, NULL) == 1);
    UiHint text_only[] = {{{UI_ICON_NONE, UI_ICON_NONE}, "Tylko tekst"}};
    CHECK(ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), text_only, 1, atlas, 0, 0, 0, UI_ICON_STYLE_DISABLED, NULL) == 0);
    dl_stats(dl, &s);
    CHECK(s.depth == 0);
    /* Every Polish label of the planned hint bars renders without missing glyphs. */
    static const char *const labels[] = {"Wybierz", "Wstecz", "Szukaj", "Opcje", "Zakładki", "Litera", "Menu",
                                         "Ulubione", "Wstrzymaj", "Wznów", "Anuluj", "Potwierdź", "Graj",
                                         "Zainstaluj", "Zarządzaj", "Przewijaj", "Zmień", "Zakończ", "Usuń"};
    int missing = 0;
    for (unsigned i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
        UiHint h = {{UI_ICON_CROSS, UI_ICON_NONE}, labels[i]};
        dl_reset(dl);
        missing += ui_hint_bar(dl, ui_palette(UI_THEME_STEAM), &h, 1, atlas, 0, 0, 0, 0, NULL);
    }
    CHECK(missing == 0);
    printf("\"icons\":{\"count\":%d,\"outside\":%d,\"empty\":%d,\"hint_width\":%.0f},", UI_ICON_COUNT - 1,
           total_outside, empty, width);
    dl_destroy(dl);
}

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static int perf(int frames)
{
    const size_t n = 1920u * 1080u;
    uint32_t *pixels = memory_alloc(n * 4);
    DrawList *dl = dl_create(0, 0);
    if (!pixels || !dl || frames < 1 || frames > 10000)
        return 1;
    DrawCpuTarget t;
    draw_cpu_target(&t, pixels, 1920, 1080, 0);
    double record = 0, render = 0, best = 1e9;
    DrawCpuStats st;
    for (int i = 0; i < frames; ++i) {
        double a = now_ms();
        dl_reset(dl);
        scene_library(dl);
        double b = now_ms();
        draw_cpu_render(dl, &t, &sources, NULL, &st);
        double c = now_ms();
        record += b - a;
        render += c - b;
        if (c - b < best)
            best = c - b;
    }
    DlStats ds;
    dl_stats(dl, &ds);
    printf("{\"frames\":%d,\"record_ms\":%.3f,\"render_ms\":%.3f,\"best_render_ms\":%.3f,\"instances\":%u,"
           "\"pixels\":%llu}\n",
           frames, record / frames, render / frames, best, ds.instances, (unsigned long long)st.pixels);
    dl_destroy(dl);
    memory_free(pixels);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    make_textures();
    atlas = font_atlas_create();
    if (!atlas) {
        fprintf(stderr, "atlas: %d\n", errno);
        return 3;
    }
    sources = (DrawCpuSources){atlas, lookup, NULL};
    int rc = 0;
    if (!strcmp(argv[1], "scenes") && argc == 3)
        rc = write_scenes(argv[2]);
    else if (!strcmp(argv[1], "checks")) {
        printf("{");
        check_api();
        check_atlas();
        check_malformed();
        check_damage();
        font_atlas_destroy(atlas);
        atlas = NULL;
        MemoryStats m;
        memory_stats(&m);
        printf("\"failures\":%d,\"managed_end\":%llu}\n", failures, (unsigned long long)m.current);
        return failures ? 1 : 0;
    } else if (!strcmp(argv[1], "icons")) {
        printf("{");
        check_icons();
        font_atlas_destroy(atlas);
        atlas = NULL;
        MemoryStats m;
        memory_stats(&m);
        printf("\"failures\":%d,\"managed_end\":%llu}\n", failures, (unsigned long long)m.current);
        return failures ? 1 : 0;
    } else if (!strcmp(argv[1], "perf") && argc == 3)
        rc = perf(atoi(argv[2]));
    else
        rc = 2;
    font_atlas_destroy(atlas);
    MemoryStats m;
    memory_stats(&m);
    if (m.current)
        return 4;
    return rc;
}
