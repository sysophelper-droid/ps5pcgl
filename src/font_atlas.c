/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): R8 glyph coverage atlas of the baked fonts | Atlas pokrycia glifów R8 wbudowanych czcionek */
#include "font_atlas.h"
#include "memory_budget.h"
#include "../assets/font_data.h"
#include <errno.h>
#include <string.h>

/* Every face of the generated data, in role order (same as renderer.c). */
static const struct {const UiFace *face; size_t alpha_bytes; int line;} faces[FONT_ROLE_COUNT] = {
    {&ui_face_heading, sizeof(ui_alpha_heading), 116},
    {&ui_face_body, sizeof(ui_alpha_body), 56},
    {&ui_face_small, sizeof(ui_alpha_small), 38},
    {&ui_face_polish, sizeof(ui_alpha_polish), 80},
};
#define DIRECT_CODES 0x180u /* Latin-1 + Latin Extended-A: table lookup */
#define GLYPH_SIDE_LIMIT 256 /* bound on a single glyph bitmap */
#define METRIC_LIMIT 1024    /* bound on left/top/advance */

struct FontAtlas {
    uint8_t *pixels;
    unsigned width, height;
    size_t bytes;
    unsigned count[FONT_ROLE_COUNT];
    uint16_t direct[FONT_ROLE_COUNT][DIRECT_CODES]; /* glyph index + 1, 0 = none */
    FontGlyph glyphs[FONT_ROLE_COUNT][FONT_ATLAS_GLYPH_LIMIT];
};

uint32_t font_utf8_next(const char **text)
{
    const unsigned char *p = (const unsigned char *)*text;
    if (!*p)
        return 0;
    if (*p < 128) {
        *text += 1;
        return *p;
    }
    unsigned length = *p >= 0xc2 && *p <= 0xdf ? 2 : *p >= 0xe0 && *p <= 0xef ? 3 : *p >= 0xf0 && *p <= 0xf4 ? 4 : 0;
    uint32_t code = length ? *p & ((1u << (7 - length)) - 1u) : 0;
    for (unsigned i = 1; i < length; ++i) {
        if (!p[i] || (p[i] & 0xc0) != 0x80) {
            length = 0;
            break;
        }
        code = (code << 6) | (p[i] & 0x3f);
    }
    if (!length || (length == 3 && code < 0x800) || (length == 4 && code < 0x10000) ||
        (code >= 0xd800 && code <= 0xdfff) || code > 0x10ffff) {
        *text += 1;
        return '?';
    }
    *text += length;
    return code;
}

static int validate_face(int role)
{
    const UiFace *f = faces[role].face;
    if (!f || !f->glyphs || !f->alpha || !f->count || f->count > FONT_ATLAS_GLYPH_LIMIT || f->ascent <= 0 ||
        f->ascent > GLYPH_SIDE_LIMIT)
        return -1;
    int question = 0;
    for (unsigned i = 0; i < f->count; ++i) {
        const UiGlyph *g = &f->glyphs[i];
        if (i && g->code <= f->glyphs[i - 1].code)
            return -1; /* lookup relies on strictly ascending codes */
        if (g->code > 0x10ffff || g->width < 0 || g->height < 0 || g->width > GLYPH_SIDE_LIMIT ||
            g->height > GLYPH_SIDE_LIMIT || g->left < -METRIC_LIMIT || g->left > METRIC_LIMIT ||
            g->top < -METRIC_LIMIT || g->top > METRIC_LIMIT || g->advance < 0 || g->advance > METRIC_LIMIT)
            return -1;
        size_t area = (size_t)g->width * (size_t)g->height;
        if (g->offset > faces[role].alpha_bytes || area > faces[role].alpha_bytes - g->offset)
            return -1;
        question |= g->code == '?';
    }
    return question ? 0 : -1;
}

typedef struct {uint16_t role, index, width, height;} PackItem;

/* Glyphs added after the base set (U+0180..U+1FFF: Romanian comma-below letters, docs/I18N.md) are packed after it, so
 * the place of every earlier glyph - and the pixels of every screen - stays as it was. */
static int pack_late(const PackItem *p)
{
    unsigned code = faces[p->role].face->glyphs[p->index].code;
    return code >= 0x180u && code < 0x2000u;
}
static int pack_before(const PackItem *a, const PackItem *b)
{
    if (pack_late(a) != pack_late(b))
        return pack_late(b);
    if (a->height != b->height)
        return a->height > b->height;
    if (a->width != b->width)
        return a->width > b->width;
    if (a->role != b->role)
        return a->role < b->role;
    return a->index < b->index;
}

FontAtlas *font_atlas_create(void)
{
    for (int role = 0; role < FONT_ROLE_COUNT; ++role)
        if (validate_face(role)) {
            errno = EINVAL;
            return NULL;
        }
    FontAtlas *a = memory_calloc(1, sizeof(*a));
    PackItem *items = memory_calloc(FONT_ROLE_COUNT * FONT_ATLAS_GLYPH_LIMIT, sizeof(*items));
    if (!a || !items) {
        int error = errno;
        memory_free(items);
        memory_free(a);
        errno = error;
        return NULL;
    }
    unsigned total = 0;
    for (int role = 0; role < FONT_ROLE_COUNT; ++role) {
        const UiFace *f = faces[role].face;
        a->count[role] = f->count;
        for (unsigned i = 0; i < f->count; ++i) {
            const UiGlyph *g = &f->glyphs[i];
            FontGlyph *out = &a->glyphs[role][i];
            out->code = g->code;
            out->width = (uint16_t)g->width;
            out->height = (uint16_t)g->height;
            out->left = (int16_t)g->left;
            out->top = (int16_t)g->top;
            out->advance = (int16_t)g->advance;
            if (g->code < DIRECT_CODES)
                a->direct[role][g->code] = (uint16_t)(i + 1);
            if (g->width && g->height)
                items[total++] = (PackItem){(uint16_t)role, (uint16_t)i, (uint16_t)g->width, (uint16_t)g->height};
        }
    }
    /* Deterministic insertion sort (tallest first) for tight shelves. */
    for (unsigned i = 1; i < total; ++i) {
        PackItem item = items[i];
        unsigned j = i;
        while (j && pack_before(&item, &items[j - 1])) {
            items[j] = items[j - 1];
            --j;
        }
        items[j] = item;
    }
    unsigned x = FONT_ATLAS_PADDING, y = FONT_ATLAS_PADDING, shelf = 0;
    for (unsigned i = 0; i < total; ++i) {
        PackItem *it = &items[i];
        if (x + it->width + FONT_ATLAS_PADDING > FONT_ATLAS_WIDTH) {
            y += shelf + FONT_ATLAS_PADDING;
            x = FONT_ATLAS_PADDING;
            shelf = 0;
        }
        if (y + it->height + FONT_ATLAS_PADDING > FONT_ATLAS_MAX_HEIGHT) {
            memory_free(items);
            memory_free(a);
            errno = EFBIG;
            return NULL;
        }
        FontGlyph *g = &a->glyphs[it->role][it->index];
        g->x = (uint16_t)x;
        g->y = (uint16_t)y;
        x += it->width + FONT_ATLAS_PADDING;
        if (it->height > shelf)
            shelf = it->height;
    }
    a->width = FONT_ATLAS_WIDTH;
    a->height = (y + shelf + FONT_ATLAS_PADDING + 7u) & ~7u;
    a->bytes = (size_t)a->width * a->height;
    a->pixels = memory_calloc(1, a->bytes);
    if (!a->pixels) {
        int error = errno;
        memory_free(items);
        memory_free(a);
        errno = error;
        return NULL;
    }
    for (unsigned i = 0; i < total; ++i) {
        const PackItem *it = &items[i];
        const UiGlyph *src = &faces[it->role].face->glyphs[it->index];
        const FontGlyph *g = &a->glyphs[it->role][it->index];
        const unsigned char *alpha = faces[it->role].face->alpha + src->offset;
        for (unsigned row = 0; row < g->height; ++row)
            memcpy(a->pixels + (size_t)(g->y + row) * a->width + g->x, alpha + (size_t)row * g->width, g->width);
    }
    memory_free(items);
    return a;
}

void font_atlas_destroy(FontAtlas *atlas)
{
    if (!atlas)
        return;
    memory_free(atlas->pixels);
    memory_free(atlas);
}

const uint8_t *font_atlas_pixels(const FontAtlas *atlas, unsigned *width, unsigned *height)
{
    if (width)
        *width = atlas ? atlas->width : 0;
    if (height)
        *height = atlas ? atlas->height : 0;
    return atlas ? atlas->pixels : NULL;
}

size_t font_atlas_bytes(const FontAtlas *atlas)
{
    return atlas ? atlas->bytes : 0;
}

const FontGlyph *font_atlas_glyph(const FontAtlas *atlas, int role, uint32_t code)
{
    if (!atlas || role < 0 || role >= FONT_ROLE_COUNT)
        return NULL;
    if (code < DIRECT_CODES)
        return atlas->direct[role][code] ? &atlas->glyphs[role][atlas->direct[role][code] - 1] : NULL;
    unsigned lo = 0, hi = atlas->count[role];
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        uint32_t c = atlas->glyphs[role][mid].code;
        if (c == code)
            return &atlas->glyphs[role][mid];
        if (c < code)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

const FontGlyph *font_atlas_glyph_or_fallback(const FontAtlas *atlas, int role, uint32_t code, int *missing)
{
    const FontGlyph *g = font_atlas_glyph(atlas, role, code);
    if (g)
        return g;
    if (missing)
        ++*missing;
    return font_atlas_glyph(atlas, role, '?');
}

int font_atlas_ascent(int role)
{
    return role < 0 || role >= FONT_ROLE_COUNT ? -1 : faces[role].face->ascent;
}

int font_atlas_line_height(int role)
{
    return role < 0 || role >= FONT_ROLE_COUNT ? -1 : faces[role].line;
}

int font_atlas_text_width(const FontAtlas *atlas, int role, const char *text)
{
    if (!atlas || !text || role < 0 || role >= FONT_ROLE_COUNT || strnlen(text, FONT_TEXT_LIMIT) >= FONT_TEXT_LIMIT) {
        errno = EINVAL;
        return -1;
    }
    int width = 0;
    while (*text)
        width += font_atlas_glyph_or_fallback(atlas, role, font_utf8_next(&text), NULL)->advance;
    return width;
}

int font_atlas_has_glyph(const FontAtlas *atlas, uint32_t code)
{
    for (int role = 0; role < FONT_ROLE_COUNT; ++role)
        if (!font_atlas_glyph(atlas, role, code))
            return 0;
    return 1;
}
