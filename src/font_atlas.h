/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_FONT_ATLAS_H
#define PS5PCGL_FONT_ATLAS_H
#include <stddef.h>
#include <stdint.h>
/* One R8 coverage atlas holding the baked glyphs of assets/font_data.h
 * (4 roles x 327 glyphs, Polish set). Built once at start-up with a shelf
 * packer; the CPU backend samples it and the Vulkan backend uploads it as a
 * single R8_UNORM image (draw_list glyph instances carry its uv rectangle).
 * The atlas is immutable after font_atlas_create and may be read from any
 * thread; creation/destruction belong to one owner. */
#define FONT_ROLE_HEADING 0
#define FONT_ROLE_BODY 1
#define FONT_ROLE_SMALL 2
#define FONT_ROLE_POLISH 3
#define FONT_ROLE_COUNT 4
#define FONT_ATLAS_WIDTH 2048u   /* power of two: u coordinates are exact */
#define FONT_ATLAS_MAX_HEIGHT 4096u
#define FONT_ATLAS_PADDING 1u    /* empty texels between glyphs (linear filtering) */
#define FONT_ATLAS_GLYPH_LIMIT 512u /* per role, bound on generated data */
#define FONT_TEXT_LIMIT 4096u    /* bytes accepted by text helpers (incl. NUL) */

typedef struct FontAtlas FontAtlas;
typedef struct {
    uint32_t code;
    uint16_t x, y, width, height; /* texel rectangle in the atlas */
    int16_t left, top, advance;   /* pen offsets: quad = (pen+left, baseline+top) */
} FontGlyph;

/* Validates the generated data, packs it and allocates the pixels through
 * memory_budget. NULL with errno (ENOMEM, EINVAL for corrupt font data,
 * EFBIG when the atlas would exceed FONT_ATLAS_MAX_HEIGHT). */
FontAtlas *font_atlas_create(void);
void font_atlas_destroy(FontAtlas *atlas);
/* R8 coverage pixels, row stride = width bytes. */
const uint8_t *font_atlas_pixels(const FontAtlas *atlas, unsigned *width, unsigned *height);
/* Bytes charged to the memory budget for the pixels. */
size_t font_atlas_bytes(const FontAtlas *atlas);
/* NULL when the role is invalid or the face has no such glyph. */
const FontGlyph *font_atlas_glyph(const FontAtlas *atlas, int role, uint32_t code);
/* Glyph for code, '?' when missing (*missing incremented if non-NULL). */
const FontGlyph *font_atlas_glyph_or_fallback(const FontAtlas *atlas, int role, uint32_t code, int *missing);
int font_atlas_ascent(int role);      /* pixel size of the role, -1 if invalid */
int font_atlas_line_height(int role); /* recommended line advance, -1 if invalid */
/* Width in pixels (missing glyphs measured as '?'); -1 with errno EINVAL for
 * an invalid role/NULL/over-long (>= FONT_TEXT_LIMIT bytes) text. */
int font_atlas_text_width(const FontAtlas *atlas, int role, const char *text);
/* 1 when every face has the code point (same rule as renderer ui_has_glyph). */
int font_atlas_has_glyph(const FontAtlas *atlas, uint32_t code);
/* UTF-8 decoder with the renderer's rules: invalid sequences -> '?' (one byte
 * consumed), 0 at the terminating NUL (pointer not advanced). */
uint32_t font_utf8_next(const char **text);
#endif
