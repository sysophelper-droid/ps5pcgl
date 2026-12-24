/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_THEME_H
#define PS5PCGL_UI_THEME_H
#include <stdint.h>
/* UI 2.0 design tokens shared by every screen and both draw backends.
 * Colours are 0xRRGGBB (pass through dl_rgb/dl_rgba). The first block is the
 * palette of the current CPU renderer (renderer.c) and must stay identical so
 * migrated and old screens look the same. Header only, no state. */

/* ---- Palette (identical to renderer.c) ---- */
#define UI_COLOR_BACKGROUND 0x172638u /* screen background */
#define UI_COLOR_TEXT 0xedf4f8u       /* primary text, icons (mono) */
#define UI_COLOR_ACCENT 0x7eccefu     /* focus, brand bar, progress */
#define UI_COLOR_MUTED 0x9cb1c4u      /* secondary text, disabled icons */
#define UI_COLOR_PANEL 0x23374cu      /* cards, tiles, buttons */
#define UI_COLOR_SELECTED 0x304c65u   /* focused fill, cover frame */
#define UI_COLOR_OVERLAY 0x0f1b29u    /* dialogs scrim, deep panels */
#define UI_COLOR_DIVIDER 0x34485du    /* thin separators */

/* ---- Palette additions for UI 2.0 ---- */
#define UI_COLOR_BACKGROUND_TOP 0x1b2d42u    /* vertical background gradient */
#define UI_COLOR_BACKGROUND_BOTTOM 0x111d2bu
#define UI_COLOR_SUCCESS 0x6fd29au /* "Zainstalowano", "Działa" */
#define UI_COLOR_WARNING 0xf2c46du /* "Problemy", low space */
#define UI_COLOR_DANGER 0xef7a7au  /* errors, "Niewspierane" */
#define UI_COLOR_SHADOW 0x04080du  /* drop shadows (used with alpha) */
#define UI_COLOR_ICON_DISC 0x304c65u /* face button disc (mono/colour styles) */
#define UI_COLOR_ICON_INK 0x0f1b29u  /* symbol colour on an inverse (white) disc */

#define UI_ALPHA_GLOW 0.45f

/* The indices are persisted. Each frame has its own immutable palette, including
 * hints and provider icons. Keep the Steam defaults above for the GPU probe. */
enum { UI_THEME_STEAM, UI_THEME_EPIC, UI_THEME_GOG, UI_THEME_CHRISTMAS, UI_THEME_COUNT };
typedef struct {
    uint32_t background, text, accent, muted, panel, selected, overlay, divider;
    uint32_t background_top, background_bottom, success, warning, danger, shadow;
    uint32_t icon_disc, icon_ink, focus, apply;
    float glow;
} UiPalette;

static inline const UiPalette *ui_palette(unsigned theme)
{
    static const UiPalette colors[UI_THEME_COUNT] = {
        [UI_THEME_STEAM] = {
            UI_COLOR_BACKGROUND, UI_COLOR_TEXT, UI_COLOR_ACCENT, UI_COLOR_MUTED, UI_COLOR_PANEL, UI_COLOR_SELECTED, UI_COLOR_OVERLAY, UI_COLOR_DIVIDER,
            UI_COLOR_BACKGROUND_TOP, UI_COLOR_BACKGROUND_BOTTOM, UI_COLOR_SUCCESS, UI_COLOR_WARNING, UI_COLOR_DANGER, UI_COLOR_SHADOW,
            UI_COLOR_ICON_DISC, UI_COLOR_ICON_INK, UI_COLOR_ACCENT, 0x2b5a78, UI_ALPHA_GLOW
        },
        [UI_THEME_EPIC] = {
            0x121214, 0xf5f5f7, 0x32bbff, 0xbbbbc2, 0x252529, 0x37383e, 0x0b0b0e, 0x39393e,
            0x18181c, 0x0d0d10, 0x70e1ae, 0xffc467, 0xff848c, 0x000003,
            0x3b3b40, 0x0b0b0e, 0xfafafa, 0x155579, 0.12f
        },
        [UI_THEME_GOG] = {
            0x1b1229, 0xf8f4ff, 0xd09aff, 0xc3b3d5, 0x332443, 0x573379, 0x110b20, 0x49335f,
            0x311946, 0x100c1e, 0x76e6be, 0xffc97c, 0xff869d, 0x06020d,
            0x513965, 0x110b20, 0xd09aff, 0x61358b, UI_ALPHA_GLOW
        },
        [UI_THEME_CHRISTMAS] = {
            0x07231f, 0xfff8eb, 0xffda88, 0xc7ddd4, 0x104238, 0x912036, 0x041c19, 0x426458,
            0x103c30, 0x310d18, 0x8af3bb, 0xffac68, 0xff8792, 0x000f0d,
            0x28594a, 0x041c19, 0xffda88, 0x186049, UI_ALPHA_GLOW
        }
    };
    return &colors[theme < UI_THEME_COUNT ? theme : UI_THEME_STEAM];
}

/* DualSense face button symbol colours (PlayStation convention). */
#define UI_PAD_CROSS 0x8fb3efu
#define UI_PAD_CIRCLE 0xf2727fu
#define UI_PAD_TRIANGLE 0x4fd1b5u
#define UI_PAD_SQUARE 0xe596d9u

/* Alpha values used with the palette. */
#define UI_ALPHA_SHADOW 0.55f
#define UI_ALPHA_SCRIM 0.78f
#define UI_ALPHA_DISABLED 0.40f

/* ---- Spacing grid (virtual pixels, 1920x1080 canvas) ---- */
#define UI_SPACE_UNIT 8
#define UI_SPACE_XS 8
#define UI_SPACE_S 16
#define UI_SPACE_M 24
#define UI_SPACE_L 32
#define UI_SPACE_XL 48
#define UI_SPACE_XXL 64
#define UI_MARGIN_X 120     /* left/right safe margin (matches renderer.c) */
#define UI_MARGIN_TOP 95    /* brand bar y */
#define UI_TITLE_Y 175      /* screen title (role heading), top of line */
#define UI_HINT_BAR_Y 978   /* footer hint row, top (matches renderer.c) */
#define UI_HINT_BAR_HEIGHT 44
#define UI_HINT_ICON_SIZE 40
#define UI_HINT_GAP 36      /* between hints */
#define UI_HINT_LABEL_GAP 12 /* icon -> label */

/* ---- Corner radii ---- */
#define UI_RADIUS_SMALL 8
#define UI_RADIUS_MEDIUM 14
#define UI_RADIUS_LARGE 22
#define UI_RADIUS_COVER 12
#define UI_FOCUS_RING 4      /* focus outline thickness */
#define UI_FOCUS_GAP 4       /* space between card and focus outline */
#define UI_SHADOW_SOFTNESS 18
#define UI_SHADOW_OFFSET_Y 10
#define UI_GLOW_SPREAD 14

/* ---- Cover sizes (2:3, source covers are 180x270) ---- */
#define UI_COVER_SOURCE_W 180
#define UI_COVER_SOURCE_H 270
#define UI_COVER_GRID_W 228
#define UI_COVER_GRID_H 342
#define UI_COVER_GRID_GAP_X 24
#define UI_COVER_GRID_GAP_Y 72 /* room for the name under the cover */
#define UI_COVER_GRID_COLUMNS 6
#define UI_COVER_CAROUSEL_W 300
#define UI_COVER_CAROUSEL_H 450
#define UI_COVER_CAROUSEL_GAP 32
#define UI_COVER_DETAIL_W 420
#define UI_COVER_DETAIL_H 630
#define UI_PROVIDER_BADGE 36       /* item 66: platform logo badge on grid/carousel covers (install badge height) */
#define UI_PROVIDER_LOGO_DETAIL 28 /* platform logo above the title in the details */
#define UI_FOCUS_SCALE 1.06f /* focused card zoom (dl_push_transform) */

/* ---- Typography (roles of assets/font_data.h / font_atlas) ---- */
#define UI_FONT_HEADING 0 /* BarlowSemiCondensed-SemiBold 96 px */
#define UI_FONT_BODY 1    /* Barlow-Regular 42 px */
#define UI_FONT_SMALL 2   /* Barlow-Regular 28 px */
#define UI_FONT_POLISH 3  /* Barlow-Regular 62 px */

/* ---- Animation timing (milliseconds) ---- */
#define UI_FRAME_MS 16             /* 60 fps target */
#define UI_ANIM_FOCUS_MS 120       /* focus move / card zoom */
#define UI_ANIM_SCROLL_MS 180      /* grid / carousel scroll */
#define UI_ANIM_TRANSITION_MS 220  /* screen push/pop slide + fade */
#define UI_ANIM_FADE_MS 160        /* dialogs, hint bar changes */
#define UI_ANIM_SPINNER_PERIOD_MS 900
#define UI_ANIM_COVER_FADE_MS 140  /* cover appears after decode */

/* Cubic ease-out on t in [0,1] (pure arithmetic, identical on every backend). */
static inline float ui_ease_out(float t)
{
    if (!(t > 0.0f))
        return 0.0f;
    if (t >= 1.0f)
        return 1.0f;
    float u = 1.0f - t;
    return 1.0f - u * u * u;
}

/* Progress of an animation that started at start_ms and lasts duration_ms. */
static inline float ui_anim_progress(unsigned now_ms, unsigned start_ms, unsigned duration_ms)
{
    unsigned elapsed = now_ms - start_ms; /* wraps correctly for unsigned clocks */
    if (!duration_ms || elapsed >= duration_ms)
        return 1.0f;
    return (float)elapsed / (float)duration_ms;
}
#endif
