/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): CPU rasteriser of the draw list (fallback renderer, host previews) | Rasteryzator CPU listy rysowania (renderer zapasowy, podglądy na hoście) */
/* CPU rasteriser for draw lists. The shape mathematics (round_box, triangle,
 * star5, the ring sector, capsule, chamfer, shadow falloff, glyph coverage,
 * border mixing and anti-aliasing) is a C port of PS5_VKHomebrewUI
 * src/gfx/vk/shaders/batch.frag and the quad growth/gradient rule of
 * batch.vert (Copyright (C) 2026 BlackBearReloaded, Copyright (C) 2026
 * Mihawk, GPL-3.0-or-later, rev 2188642afbcc8d84d36149124f3d9e39dc1b1a05).
 * Rounded rectangles and shadows are filled by spans: the solid interior of a
 * row is computed analytically and only the anti-aliased edge runs the full
 * distance function, which keeps a 1080p frame within the CPU budget. */
#include "draw_cpu.h"
#include "font_atlas.h"
#include <errno.h>
#include <string.h>

/* Identical float results on arm64 hosts (FMA fusion) and the x86-64 console. */
#pragma clang fp contract(off)

#define SPAN_EPSILON 0.02f /* pixels: borderline pixels take the exact path */
#define INT_LIMIT 1.0e8f

typedef struct {float r, g, b, a;} C4;
typedef struct {int x0, y0, x1, y1;} Box; /* pixels [x0,x1) x [y0,y1) */
typedef struct {
    const DrawCpuTarget *t;
    float inv, px;
    uint64_t pixels;
} Ctx;
typedef struct {
    int shape, rotated, horizontal;
    float x, y, w, h, cx, cy, hx, hy, pad, cs, sn;
    float arc_cm, arc_sm, arc_sh, arc_ch; /* arc: mid angle and half sweep */
    int uniform;                         /* top == bottom: no gradient */
    float inv_span, inv_soft;            /* 1/(size+2pad) along the gradient, 1/(2*softness) */
    C4 top, bottom, border;
    float p[4], e[4];
} Prep;

static inline float absf(float v) { return v < 0.0f ? -v : v; }
static inline float minf(float a, float b) { return a < b ? a : b; }
static inline float maxf(float a, float b) { return a > b ? a : b; }
static inline float clamp01(float v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; }
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float fsqrt(float v) { return __builtin_sqrtf(v > 0.0f ? v : 0.0f); }
static inline float signf(float v) { return v > 0.0f ? 1.0f : v < 0.0f ? -1.0f : 0.0f; }
static inline int finite(float v) { return v == v && v - v == 0.0f; }

/* Saturating conversions: NaN and huge values never reach the int cast. */
static inline float int_range(float v)
{
    if (!(v >= -INT_LIMIT))
        return -INT_LIMIT;
    return v <= INT_LIMIT ? v : INT_LIMIT;
}

static inline int floor_i(float v)
{
    v = int_range(v);
    int t = (int)v;
    return (float)t > v ? t - 1 : t;
}

static inline int ceil_i(float v)
{
    v = int_range(v);
    int t = (int)v;
    return (float)t < v ? t + 1 : t;
}

static inline float length2(float x, float y) { return fsqrt(x * x + y * y); }

static inline C4 mix4(C4 a, C4 b, float t)
{
    float u = 1.0f - t;
    C4 c = {a.r * u + b.r * t, a.g * u + b.g * t, a.b * u + b.b * t, a.a * u + b.a * t};
    return c;
}

static inline uint32_t channel(float v)
{
    v = v + 0.5f;
    return v >= 255.0f ? 255u : v > 0.0f ? (uint32_t)v : 0u;
}

/* Straight-alpha source over destination (see draw_cpu.h) with 8-bit
 * fixed-point weights (two lanes per 32-bit operation): out = (src*w +
 * dst*(256-w) + 128) >> 8, w = round(a*256). Within one level of the float
 * GPU blend, and deterministic. */
static inline uint32_t weight(float a)
{
    float w = a * 256.0f + 0.5f;
    return w >= 256.0f ? 256u : (uint32_t)w;
}

static inline uint32_t src_pixel(float r, float g, float b)
{
    return 0xff000000u | (channel(b * 255.0f) << 16) | (channel(g * 255.0f) << 8) | channel(r * 255.0f);
}

static inline uint32_t blend_px(uint32_t dst, uint32_t src, uint32_t w)
{
    uint32_t iw = 256u - w;
    uint32_t rb = ((((dst & 0x00ff00ffu) * iw) + ((src & 0x00ff00ffu) * w) + 0x00800080u) >> 8) & 0x00ff00ffu;
    uint32_t ga = (((((dst >> 8) & 0x00ff00ffu) * iw) + (((src >> 8) & 0x00ff00ffu) * w) + 0x00800080u) >> 8) &
                  0x00ff00ffu;
    return rb | (ga << 8);
}

static inline void put(Ctx *c, uint32_t *d, float r, float g, float b, float a)
{
    if (!(a > 0.0f))
        return; /* batch.frag discards a <= 0 */
    uint32_t w = weight(a);
    if (!w)
        return;
    ++c->pixels;
    uint32_t src = src_pixel(r, g, b);
    *d = w == 256u ? src : blend_px(*d, src, w);
}

/* Constant colour over a pixel range [i0, i1]. */
static inline void put_span(Ctx *c, uint32_t *row, int i0, int i1, C4 k)
{
    if (i0 > i1 || !(k.a > 0.0f))
        return;
    uint32_t w = weight(k.a), src = src_pixel(k.r, k.g, k.b);
    if (!w)
        return;
    c->pixels += (uint64_t)(i1 - i0 + 1);
    if (w == 256u) {
        for (int i = i0; i <= i1; ++i)
            row[i] = src;
        return;
    }
    for (int i = i0; i <= i1; ++i)
        row[i] = blend_px(row[i], src, w);
}

static inline uint32_t *row_ptr(const Ctx *c, int y)
{
    return c->t->pixels + (size_t)y * c->t->stride;
}

static inline float vx_of(const Ctx *c, int i) { return ((float)i + 0.5f - c->t->offset_x) * c->inv; }
static inline float vy_of(const Ctx *c, int j) { return ((float)j + 0.5f - c->t->offset_y) * c->inv; }

/* ---- distance functions (batch.frag) ---- */

static inline float round_box(float px, float py, float bx, float by, float r)
{
    float qx = absf(px) - bx + r, qy = absf(py) - by + r;
    /* length(max(q,0)) + min(max(q.x,q.y),0) - r; the square root is only
     * needed in the corner quadrant (elsewhere it equals max(q.x,q.y)). */
    if (qx > 0.0f && qy > 0.0f)
        return fsqrt(qx * qx + qy * qy) - r;
    return maxf(qx, qy) - r;
}

static float triangle(float px, float py, float hx, float hy)
{
    float p0x = 0.0f, p0y = -hy, p1x = -hx, p1y = hy, p2x = hx, p2y = hy;
    float e0x = p1x - p0x, e0y = p1y - p0y, e1x = p2x - p1x, e1y = p2y - p1y, e2x = p0x - p2x, e2y = p0y - p2y;
    float v0x = px - p0x, v0y = py - p0y, v1x = px - p1x, v1y = py - p1y, v2x = px - p2x, v2y = py - p2y;
    float h0 = clamp01((v0x * e0x + v0y * e0y) / (e0x * e0x + e0y * e0y));
    float h1 = clamp01((v1x * e1x + v1y * e1y) / (e1x * e1x + e1y * e1y));
    float h2 = clamp01((v2x * e2x + v2y * e2y) / (e2x * e2x + e2y * e2y));
    float q0x = v0x - e0x * h0, q0y = v0y - e0y * h0;
    float q1x = v1x - e1x * h1, q1y = v1y - e1y * h1;
    float q2x = v2x - e2x * h2, q2y = v2y - e2y * h2;
    float s = signf(e0x * e2y - e0y * e2x);
    float dx = q0x * q0x + q0y * q0y, dy = s * (v0x * e0y - v0y * e0x);
    float ax = q1x * q1x + q1y * q1y, ay = s * (v1x * e1y - v1y * e1x);
    float bx = q2x * q2x + q2y * q2y, by = s * (v2x * e2y - v2y * e2x);
    dx = minf(minf(dx, ax), bx); /* GLSL min(vec2, vec2) is per component */
    dy = minf(minf(dy, ay), by);
    return -fsqrt(dx) * signf(dy);
}

static float star5(float px, float py, float r, float rf)
{
    const float k1x = 0.809016994375f, k1y = -0.587785252292f, k2x = -k1x, k2y = k1y;
    px = absf(px);
    float d1 = 2.0f * maxf(k1x * px + k1y * py, 0.0f);
    px -= d1 * k1x;
    py -= d1 * k1y;
    float d2 = 2.0f * maxf(k2x * px + k2y * py, 0.0f);
    px -= d2 * k2x;
    py -= d2 * k2y;
    px = absf(px);
    py -= r;
    float bax = rf * -k1y, bay = rf * k1x - 1.0f;
    float h = clampf((px * bax + py * bay) / (bax * bax + bay * bay), 0.0f, r);
    return length2(px - bax * h, py - bay * h) * signf(py * bax - px * bay);
}

/* |lx| <= *X <=> round_box(lx, ly) <= T on this row. */
static int box_span(float ly, float hx, float hy, float r, float T, float *X)
{
    float qy = absf(ly) - hy + r, k = T + r;
    if (qy > k)
        return 0;
    *X = qy <= 0.0f ? hx + T : hx - r + fsqrt(k * k - qy * qy);
    return *X >= 0.0f;
}

/* Inclusive pixel range whose centres satisfy |vx - cx| <= X. */
static void span_pixels(const Ctx *c, float cx, float X, int *lo, int *hi)
{
    float s = c->t->scale, o = c->t->offset_x;
    *lo = ceil_i((cx - X) * s + o - 0.5f);
    *hi = floor_i((cx + X) * s + o - 0.5f);
}

/* ---- per-instance shading ---- */

static inline float gradient_t(const Prep *P, float lx, float ly)
{
    if (P->horizontal)
        return clamp01((lx + P->hx + P->pad) * P->inv_span);
    return clamp01((ly + P->hy + P->pad) * P->inv_span);
}

static inline C4 fill_at(const Prep *P, float lx, float ly)
{
    return P->uniform ? P->top : mix4(P->top, P->bottom, gradient_t(P, lx, ly));
}

/* 1 - smoothstep(-s, s, d) with a precomputed 1/(2s). */
static inline float shadow_alpha(const Prep *P, float d)
{
    float t = clamp01((d + P->p[2]) * P->inv_soft);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

static C4 shade_box_color(const Prep *P, C4 fill, float d, float px)
{
    C4 color = fill;
    if (P->p[1] > 0.0f) {
        float inner = clamp01(0.5f - (d + P->p[1]) / px);
        color = mix4(P->border, fill, inner);
    }
    color.a *= clamp01(0.5f - d / px);
    return color;
}

/* Generic path: every shape except images and glyphs, any rotation. */
static C4 shade(const Prep *P, float vx, float vy, float px)
{
    float lx = vx - P->cx, ly = vy - P->cy;
    if (P->rotated) {
        float rx = P->cs * lx + P->sn * ly, ry = -P->sn * lx + P->cs * ly;
        lx = rx;
        ly = ry;
    }
    C4 fill = fill_at(P, lx, ly), color = fill;
    float d;
    switch (P->shape) {
    case DL_SHAPE_ROUNDED_RECT: {
        float radius = minf(P->p[0], minf(P->hx, P->hy));
        return shade_box_color(P, fill, round_box(lx, ly, P->hx, P->hy, radius), px);
    }
    case DL_SHAPE_SHADOW: {
        float radius = minf(P->p[0], minf(P->hx, P->hy));
        d = round_box(lx, ly, P->hx, P->hy, radius);
        color.a = fill.a * shadow_alpha(P, d);
        return color;
    }
    case DL_SHAPE_CAPSULE: {
        float pax = vx - P->e[0], pay = vy - P->e[1], bax = P->e[2] - P->e[0], bay = P->e[3] - P->e[1];
        float h = clamp01((pax * bax + pay * bay) / maxf(bax * bax + bay * bay, 1e-6f));
        d = length2(pax - bax * h, pay - bay * h) - 0.5f * P->p[1];
        color.a = fill.a * clamp01(0.5f - d / px);
        return color;
    }
    case DL_SHAPE_CHAMFER: {
        float cut = minf(P->p[0], minf(P->hx, P->hy));
        float qx = absf(lx) - P->hx, qy = absf(ly) - P->hy;
        float box = length2(maxf(qx, 0.0f), maxf(qy, 0.0f)) + minf(maxf(qx, qy), 0.0f);
        d = maxf(box, (qx + qy + cut) * 0.70710678f);
        return shade_box_color(P, fill, d, px);
    }
    case DL_SHAPE_ARC: {
        float rb = 0.5f * P->p[1], ra = minf(P->hx, P->hy) - rb;
        float qx = lx, qy = -ly, cm = P->arc_cm, sm = P->arc_sm, shalf = P->arc_sh, chalf = P->arc_ch;
        float rx = absf(qx * cm - qy * sm), ry = qx * sm + qy * cm;
        float ring = absf(length2(rx, ry) - ra);
        if (P->e[1] > 0.5f)
            d = maxf(ring - rb, rx * chalf - ry * shalf);
        else
            d = ((chalf * rx > shalf * ry) ? length2(rx - shalf * ra, ry - chalf * ra) : ring) - rb;
        color.a = fill.a * clamp01(0.5f - d / px);
        return color;
    }
    case DL_SHAPE_STAR:
        d = star5(lx, -ly, minf(P->hx, P->hy), 0.45f);
        if (P->p[1] > 0.0f)
            d = absf(d + 0.5f * P->p[1]) - 0.5f * P->p[1];
        color.a = fill.a * clamp01(0.5f - d / px);
        return color;
    default: /* triangle */
        d = triangle(lx, ly, P->hx, P->hy);
        if (P->p[1] > 0.0f)
            d = absf(d + 0.5f * P->p[1]) - 0.5f * P->p[1];
        color.a = fill.a * clamp01(0.5f - d / px);
        return color;
    }
}

static void draw_generic(Ctx *c, const Prep *P, Box b)
{
    for (int j = b.y0; j < b.y1; ++j) {
        uint32_t *row = row_ptr(c, j);
        float vy = vy_of(c, j);
        for (int i = b.x0; i < b.x1; ++i) {
            C4 k = shade(P, vx_of(c, i), vy, c->px);
            put(c, row + i, k.r, k.g, k.b, k.a);
        }
    }
}

/* Edge pixel of an unrotated rounded rectangle or shadow (no shape switch). */
static inline C4 edge_box(const Prep *P, float vx, float ly, float radius, float px)
{
    float lx = vx - P->cx;
    C4 fill = fill_at(P, lx, ly);
    float d = round_box(lx, ly, P->hx, P->hy, radius);
    if (P->shape == DL_SHAPE_SHADOW) {
        fill.a *= shadow_alpha(P, d);
        return fill;
    }
    return shade_box_color(P, fill, d, px);
}

/* Unrotated rounded rectangles (fill/border) and shadows: span filling. */
static void draw_box_spans(Ctx *c, const Prep *P, Box b)
{
    int shadow = P->shape == DL_SHAPE_SHADOW;
    float px = c->px, eps = SPAN_EPSILON * px, radius = minf(P->p[0], minf(P->hx, P->hy));
    float t_out = shadow ? P->p[2] : 0.5f * px;
    float t_in = shadow ? -P->p[2] : -0.5f * px - (P->p[1] > 0.0f ? P->p[1] : 0.0f);
    for (int j = b.y0; j < b.y1; ++j) {
        float vy = vy_of(c, j), ly = vy - P->cy, xo, xi;
        if (!box_span(ly, P->hx, P->hy, radius, t_out, &xo))
            continue;
        int o0, o1, i0 = 0, i1 = -1;
        span_pixels(c, P->cx, xo + eps, &o0, &o1);
        if (o0 < b.x0)
            o0 = b.x0;
        if (o1 > b.x1 - 1)
            o1 = b.x1 - 1;
        if (o0 > o1)
            continue;
        if (box_span(ly, P->hx, P->hy, radius, t_in, &xi) && xi > eps) {
            span_pixels(c, P->cx, xi - eps, &i0, &i1);
            if (i0 < o0)
                i0 = o0;
            if (i1 > o1)
                i1 = o1;
        }
        uint32_t *row = row_ptr(c, j);
        if (i0 > i1) { /* no solid interior on this row */
            for (int i = o0; i <= o1; ++i) {
                C4 k = edge_box(P, vx_of(c, i), ly, radius, px);
                put(c, row + i, k.r, k.g, k.b, k.a);
            }
            continue;
        }
        for (int i = o0; i < i0; ++i) {
            C4 k = edge_box(P, vx_of(c, i), ly, radius, px);
            put(c, row + i, k.r, k.g, k.b, k.a);
        }
        if (P->horizontal) {
            for (int i = i0; i <= i1; ++i) {
                C4 k = mix4(P->top, P->bottom, gradient_t(P, vx_of(c, i) - P->cx, ly));
                put(c, row + i, k.r, k.g, k.b, k.a);
            }
        } else {
            put_span(c, row, i0, i1, mix4(P->top, P->bottom, gradient_t(P, 0.0f, ly)));
        }
        for (int i = i1 + 1; i <= o1; ++i) {
            C4 k = edge_box(P, vx_of(c, i), ly, radius, px);
            put(c, row + i, k.r, k.g, k.b, k.a);
        }
    }
}

/* ---- textures ---- */

static int texture_valid(const DlTexture *t)
{
    uint32_t bpp = t->format == DL_TEXTURE_R8 ? 1u : 4u;
    return t->pixels && t->width && t->height && t->width <= DRAW_CPU_TEXTURE_LIMIT &&
           t->height <= DRAW_CPU_TEXTURE_LIMIT &&
           (t->format == DL_TEXTURE_RGBA8 || t->format == DL_TEXTURE_XRGB32 || t->format == DL_TEXTURE_R8) &&
           t->stride >= t->width * bpp && t->stride <= DRAW_CPU_TEXTURE_LIMIT * 4u;
}

/* Canonical texel: R | G<<8 | B<<16 | A<<24. */
static inline uint32_t fetch(const DlTexture *t, int x, int y)
{
    const unsigned char *row = (const unsigned char *)t->pixels + (size_t)y * t->stride;
    if (t->format == DL_TEXTURE_XRGB32) {
        uint32_t v;
        memcpy(&v, row + (size_t)x * 4u, 4);
        return 0xff000000u | ((v & 255u) << 16) | (v & 0xff00u) | ((v >> 16) & 255u);
    }
    if (t->format == DL_TEXTURE_R8)
        return ((uint32_t)row[x] << 24) | 0x00ffffffu;
    const unsigned char *p = row + (size_t)x * 4u;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint32_t lerp2(uint32_t a, uint32_t b, uint32_t w)
{
    uint32_t iw = 256u - w;
    uint32_t rb = ((((a & 0x00ff00ffu) * iw) + ((b & 0x00ff00ffu) * w)) >> 8) & 0x00ff00ffu;
    uint32_t ga = (((((a >> 8) & 0x00ff00ffu) * iw) + (((b >> 8) & 0x00ff00ffu) * w)) >> 8) & 0x00ff00ffu;
    return rb | (ga << 8);
}

/* Texel-space coordinate -> clamped indices and 8-bit weight. */
static inline void texel(float f, uint32_t size, int *i0, int *i1, uint32_t *w)
{
    f = !(f >= -2.0f) ? -2.0f : f <= (float)size + 1.0f ? f : (float)size + 1.0f; /* clamp-to-edge */
    int base = floor_i(f);
    float frac = f - (float)base;
    uint32_t weight = (uint32_t)(frac * 256.0f + 0.5f);
    *w = weight > 256u ? 256u : weight;
    int last = (int)size - 1;
    *i0 = base < 0 ? 0 : base > last ? last : base;
    *i1 = base + 1 < 0 ? 0 : base + 1 > last ? last : base + 1;
}

/* Rounded-corner mask classification for one row: returns 0 when the row is
 * empty, else the outer [o0,o1] and interior [i0,i1] pixel ranges. */
static int mask_row(const Ctx *c, const Prep *P, float radius, float ly, Box b, int *o0, int *o1, int *i0, int *i1)
{
    float eps = SPAN_EPSILON * c->px, xo, xi;
    *o0 = b.x0;
    *o1 = b.x1 - 1;
    *i0 = b.x0;
    *i1 = b.x1 - 1;
    if (!(radius > 0.0f))
        return 1;
    if (!box_span(ly, P->hx, P->hy, radius, 0.5f * c->px, &xo))
        return 0;
    int lo, hi;
    span_pixels(c, P->cx, xo + eps, &lo, &hi);
    *o0 = lo > b.x0 ? lo : b.x0;
    *o1 = hi < b.x1 - 1 ? hi : b.x1 - 1;
    *i0 = 1;
    *i1 = 0;
    if (box_span(ly, P->hx, P->hy, radius, -0.5f * c->px, &xi) && xi > eps) {
        span_pixels(c, P->cx, xi - eps, &lo, &hi);
        *i0 = lo > *o0 ? lo : *o0;
        *i1 = hi < *o1 ? hi : *o1;
    }
    return *o0 <= *o1;
}

static inline uint32_t xrgb_texel(const unsigned char *row, int x)
{
    uint32_t v;
    memcpy(&v, row + (size_t)x * 4u, 4);
    return v;
}

/* 0x00RRGGBB (lerped lane-wise, so identical to converting first) -> pixel. */
static inline uint32_t xrgb_pixel(uint32_t v)
{
    return 0xff000000u | ((v & 255u) << 16) | (v & 0xff00u) | ((v >> 16) & 255u);
}

static void draw_textured(Ctx *c, const Prep *P, Box b, const DlTexture *tex)
{
    int glyph = P->shape == DL_SHAPE_GLYPH;
    float radius = glyph ? 0.0f : minf(P->p[0], minf(P->hx, P->hy)), px = c->px;
    float du = P->e[2] - P->e[0], dv = P->e[3] - P->e[1];
    float tw = (float)tex->width, th = (float)tex->height;
    /* Texel x is linear in the pixel index: fx = ax + i * bx. */
    float per_unit = du / P->w; /* u per virtual pixel */
    float ax = (P->e[0] + ((0.5f - c->t->offset_x) * c->inv - P->x) * per_unit) * tw - 0.5f;
    float bx = c->inv * per_unit * tw;
    int plain = !glyph && tex->format == DL_TEXTURE_XRGB32 && P->top.r >= 1.0f && P->top.g >= 1.0f &&
                P->top.b >= 1.0f && P->top.a >= 1.0f && P->bottom.r >= 1.0f && P->bottom.g >= 1.0f &&
                P->bottom.b >= 1.0f && P->bottom.a >= 1.0f;
    /* Texel columns are the same on every row: compute them once per chunk
     * of COLUMN_CHUNK pixels (small fixed stack buffer). */
    enum {COLUMN_CHUNK = 256};
    int16_t cx0[COLUMN_CHUNK], cx1[COLUMN_CHUNK];
    uint16_t cwx[COLUMN_CHUNK];
    for (int chunk = b.x0; chunk < b.x1; chunk += COLUMN_CHUNK) {
        Box part = b;
        part.x0 = chunk;
        part.x1 = b.x1 - chunk > COLUMN_CHUNK ? chunk + COLUMN_CHUNK : b.x1;
        for (int i = part.x0; i < part.x1; ++i) {
            int x0, x1;
            uint32_t wx;
            texel(ax + (float)i * bx, tex->width, &x0, &x1, &wx);
            cx0[i - chunk] = (int16_t)x0;
            cx1[i - chunk] = (int16_t)x1;
            cwx[i - chunk] = (uint16_t)wx;
        }
        for (int j = part.y0; j < part.y1; ++j) {
            float vy = vy_of(c, j), ly = vy - P->cy;
            int o0, o1, i0, i1;
            if (!mask_row(c, P, radius, ly, part, &o0, &o1, &i0, &i1))
                continue;
            float v = P->e[1] + ((vy - P->y) / P->h) * dv;
            int y0, y1;
            uint32_t wy;
            texel(v * th - 0.5f, tex->height, &y0, &y1, &wy);
            C4 tint = mix4(P->top, P->bottom, clamp01((vy - P->y) / maxf(P->h, 1e-3f)));
            uint32_t *row = row_ptr(c, j);
            const unsigned char *r0 = (const unsigned char *)tex->pixels + (size_t)y0 * tex->stride;
            const unsigned char *r1 = (const unsigned char *)tex->pixels + (size_t)y1 * tex->stride;
            if (plain && i0 <= i1) { /* opaque cover interior: sample and store */
                for (int i = i0; i <= i1; ++i) {
                    int x0 = cx0[i - chunk], x1 = cx1[i - chunk];
                    uint32_t wx = cwx[i - chunk];
                    uint32_t s = lerp2(lerp2(xrgb_texel(r0, x0), xrgb_texel(r0, x1), wx),
                                       lerp2(xrgb_texel(r1, x0), xrgb_texel(r1, x1), wx), wy);
                    row[i] = xrgb_pixel(s);
                }
                c->pixels += (uint64_t)(i1 - i0 + 1);
            }
            for (int i = o0; i <= o1; ++i) {
                int inside = i >= i0 && i <= i1;
                if (plain && inside) {
                    i = i1;
                    continue;
                }
                int x0 = cx0[i - chunk], x1 = cx1[i - chunk];
                uint32_t wx = cwx[i - chunk];
                if (glyph) {
                    uint32_t a00 = r0[x0], a01 = r0[x1], a10 = r1[x0], a11 = r1[x1];
                    uint32_t top = a00 * (256u - wx) + a01 * wx, bottom = a10 * (256u - wx) + a11 * wx;
                    float cov = (float)((top * (256u - wy) + bottom * wy) >> 16) / 255.0f, a;
                    if (P->p[0] > 0.0f) /* SDF glyph (future fonts) */
                        a = tint.a * clamp01(((cov - 0.5f) * 2.0f * P->p[0]) / px + 0.5f);
                    else
                        a = tint.a * cov;
                    put(c, row + i, tint.r, tint.g, tint.b, a);
                    continue;
                }
                uint32_t s = lerp2(lerp2(fetch(tex, x0, y0), fetch(tex, x1, y0), wx),
                                   lerp2(fetch(tex, x0, y1), fetch(tex, x1, y1), wx), wy);
                float r = (float)(s & 255u) / 255.0f * tint.r, g = (float)((s >> 8) & 255u) / 255.0f * tint.g;
                float bl = (float)((s >> 16) & 255u) / 255.0f * tint.b, a = (float)(s >> 24) / 255.0f * tint.a;
                if (!inside)
                    a *= clamp01(0.5f - round_box(vx_of(c, i) - P->cx, ly, P->hx, P->hy, radius) / px);
                put(c, row + i, r, g, bl, a);
            }
        }
    }
}

/* ---- driver ---- */

static int prepare(const DlInstance *in, float px, Prep *P, DlRect *bounds)
{
    if (dl_instance_bounds(in, px, bounds))
        return -1;
    memset(P, 0, sizeof(*P));
    P->shape = (int)in->params[3];
    P->x = in->rect[0];
    P->y = in->rect[1];
    P->w = in->rect[2];
    P->h = in->rect[3];
    P->hx = 0.5f * P->w;
    P->hy = 0.5f * P->h;
    P->cx = P->x + P->hx;
    P->cy = P->y + P->hy;
    memcpy(P->p, in->params, sizeof(P->p));
    memcpy(P->e, in->extra, sizeof(P->e));
    P->top = (C4){clamp01(in->color_top[0]), clamp01(in->color_top[1]), clamp01(in->color_top[2]),
                  clamp01(in->color_top[3])};
    P->bottom = (C4){clamp01(in->color_bottom[0]), clamp01(in->color_bottom[1]), clamp01(in->color_bottom[2]),
                     clamp01(in->color_bottom[3])};
    P->border = (C4){clamp01(in->border_color[0]), clamp01(in->border_color[1]), clamp01(in->border_color[2]),
                     clamp01(in->border_color[3])};
    for (int k = P->shape == DL_SHAPE_ARC ? 1 : 0; k < 3; ++k) /* arc params[0] is a signed start angle */
        if (P->p[k] < 0.0f)
            P->p[k] = 0.0f;
    if (P->shape == DL_SHAPE_SHADOW && P->p[2] < 1e-3f)
        P->p[2] = 1e-3f;
    P->pad = P->shape == DL_SHAPE_GLYPH || P->shape == DL_SHAPE_IMAGE ? 0.0f : P->p[2] + px;
    P->horizontal = P->shape == DL_SHAPE_ROUNDED_RECT && P->e[1] > 0.5f;
    P->uniform = !memcmp(&P->top, &P->bottom, sizeof(P->top));
    P->inv_span = 1.0f / maxf((P->horizontal ? P->w : P->h) + 2.0f * P->pad, 1e-3f);
    P->inv_soft = 1.0f / (2.0f * maxf(P->p[2], 1e-3f));
    int box = P->shape == DL_SHAPE_ROUNDED_RECT || P->shape == DL_SHAPE_SHADOW || P->shape == DL_SHAPE_TRIANGLE;
    if (box && P->e[0] != 0.0f) {
        P->rotated = 1;
        dl_sincos(P->e[0], &P->sn, &P->cs);
    }
    if (P->shape == DL_SHAPE_ARC) {
        float half = 0.5f * P->e[0];
        dl_sincos(P->p[0] + half, &P->arc_sm, &P->arc_cm);
        dl_sincos(half, &P->arc_sh, &P->arc_ch);
    }
    return 0;
}

static Box surface_box(const DrawCpuTarget *t, DlRect r, int centre_rule)
{
    float x0 = r.x * t->scale + t->offset_x, y0 = r.y * t->scale + t->offset_y;
    float x1 = (r.x + r.w) * t->scale + t->offset_x, y1 = (r.y + r.h) * t->scale + t->offset_y;
    Box b;
    if (centre_rule) { /* pixels whose centre lies in [x0, x1) */
        b.x0 = ceil_i(x0 - 0.5f);
        b.x1 = ceil_i(x1 - 0.5f);
        b.y0 = ceil_i(y0 - 0.5f);
        b.y1 = ceil_i(y1 - 0.5f);
    } else { /* every pixel touched */
        b.x0 = floor_i(x0);
        b.x1 = ceil_i(x1);
        b.y0 = floor_i(y0);
        b.y1 = ceil_i(y1);
    }
    return b;
}

static Box box_and(Box a, Box b)
{
    Box r = {a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0, a.x1 < b.x1 ? a.x1 : b.x1,
             a.y1 < b.y1 ? a.y1 : b.y1};
    return r;
}

static Box round_box_pixels(const DrawCpuTarget *t, DlRect r)
{
    float x0 = r.x * t->scale + t->offset_x, y0 = r.y * t->scale + t->offset_y;
    float x1 = (r.x + r.w) * t->scale + t->offset_x, y1 = (r.y + r.h) * t->scale + t->offset_y;
    Box b = {floor_i(x0 + 0.5f), floor_i(y0 + 0.5f), floor_i(x1 + 0.5f), floor_i(y1 + 0.5f)};
    return b;
}

static int target_valid(const DrawCpuTarget *t)
{
    return t && t->pixels && t->width && t->height && t->width <= DRAW_CPU_SIZE_LIMIT &&
           t->height <= DRAW_CPU_SIZE_LIMIT && t->stride >= t->width && t->stride <= DRAW_CPU_SIZE_LIMIT &&
           finite(t->scale) && t->scale > 0.0f && t->scale <= 16.0f && finite(t->offset_x) &&
           finite(t->offset_y) && absf(t->offset_x) <= 65536.0f && absf(t->offset_y) <= 65536.0f;
}

int draw_cpu_target(DrawCpuTarget *target, uint32_t *pixels, uint32_t width, uint32_t height, uint32_t stride)
{
    if (!target || !pixels || !width || !height || width > DRAW_CPU_SIZE_LIMIT || height > DRAW_CPU_SIZE_LIMIT ||
        (stride && (stride < width || stride > DRAW_CPU_SIZE_LIMIT))) {
        errno = EINVAL;
        return -1;
    }
    float sx = (float)width / DL_VIRTUAL_WIDTH, sy = (float)height / DL_VIRTUAL_HEIGHT;
    target->pixels = pixels;
    target->width = width;
    target->height = height;
    target->stride = stride ? stride : width;
    target->scale = minf(sx, sy);
    target->offset_x = ((float)width - DL_VIRTUAL_WIDTH * target->scale) * 0.5f;
    target->offset_y = ((float)height - DL_VIRTUAL_HEIGHT * target->scale) * 0.5f;
    return 0;
}

static int damage_box(const DrawCpuTarget *t, const DlRect *damage, Box *out)
{
    Box all = {0, 0, (int)t->width, (int)t->height};
    *out = all;
    if (!damage)
        return 0;
    if (!finite(damage->x) || !finite(damage->y) || !finite(damage->w) || !finite(damage->h) || damage->w < 0.0f ||
        damage->h < 0.0f)
        return -1;
    *out = box_and(all, surface_box(t, *damage, 0));
    return 0;
}

int draw_cpu_clear(const DrawCpuTarget *target, uint32_t rgb, const DlRect *damage)
{
    Box b;
    if (!target_valid(target) || damage_box(target, damage, &b)) {
        errno = EINVAL;
        return -1;
    }
    uint32_t v = draw_cpu_pixel(rgb, 255u);
    for (int j = b.y0; j < b.y1; ++j)
        for (int i = b.x0; i < b.x1; ++i)
            target->pixels[(size_t)j * target->stride + (size_t)i] = v;
    return 0;
}

int draw_cpu_render(const DrawList *dl, const DrawCpuTarget *target, const DrawCpuSources *sources,
                    const DlRect *damage, DrawCpuStats *stats)
{
    DrawCpuStats local;
    memset(&local, 0, sizeof(local));
    Box limit;
    if (!dl || !target_valid(target) || damage_box(target, damage, &limit)) {
        if (stats)
            *stats = local;
        errno = EINVAL;
        return -1;
    }
    Ctx c = {target, 1.0f / target->scale, 1.0f / target->scale, 0};
    /* The virtual canvas is the root clip on every backend. */
    limit = box_and(limit, round_box_pixels(target, dl_make_rect(0, 0, DL_VIRTUAL_WIDTH, DL_VIRTUAL_HEIGHT)));
    DlTexture atlas_texture;
    int have_atlas = 0;
    if (sources && sources->atlas) {
        unsigned w = 0, h = 0;
        const uint8_t *pixels = font_atlas_pixels(sources->atlas, &w, &h);
        atlas_texture = (DlTexture){pixels, w, h, w, DL_TEXTURE_R8};
        have_atlas = pixels && texture_valid(&atlas_texture);
    }
    uint32_t count = 0, run_count = 0;
    const DlInstance *instances = dl_instances(dl, &count);
    const DlRun *runs = dl_runs(dl, &run_count);
    for (uint32_t r = 0; r < run_count; ++r) {
        const DlRun *run = &runs[r];
        if (run->first > count || run->count > count - run->first) {
            local.invalid += run->count;
            continue;
        }
        Box clip = limit;
        if (run->clipped) {
            if (!finite(run->clip.x) || !finite(run->clip.y) || !finite(run->clip.w) || !finite(run->clip.h)) {
                local.invalid += run->count;
                continue;
            }
            clip = box_and(clip, round_box_pixels(target, run->clip));
        }
        DlTexture image;
        int have_image = 0;
        if (run->texture && sources && sources->lookup && !sources->lookup(sources->context, run->texture, &image))
            have_image = texture_valid(&image);
        for (uint32_t k = 0; k < run->count; ++k) {
            const DlInstance *in = &instances[run->first + k];
            Prep P;
            DlRect bounds;
            if (prepare(in, c.px, &P, &bounds)) {
                ++local.invalid;
                continue;
            }
            if ((P.shape == DL_SHAPE_GLYPH && !have_atlas) || (P.shape == DL_SHAPE_IMAGE && !have_image)) {
                ++local.missing_textures;
                continue;
            }
            Box b = box_and(clip, surface_box(target, bounds, 1));
            if (b.x0 >= b.x1 || b.y0 >= b.y1 || !(P.w > 0.0f) || !(P.h > 0.0f)) {
                ++local.culled;
                continue;
            }
            uint64_t before = c.pixels;
            if (P.shape == DL_SHAPE_GLYPH)
                draw_textured(&c, &P, b, &atlas_texture);
            else if (P.shape == DL_SHAPE_IMAGE)
                draw_textured(&c, &P, b, &image);
            else if ((P.shape == DL_SHAPE_ROUNDED_RECT || P.shape == DL_SHAPE_SHADOW) && !P.rotated)
                draw_box_spans(&c, &P, b);
            else
                draw_generic(&c, &P, b);
            if (c.pixels != before)
                ++local.drawn;
            else
                ++local.culled;
        }
    }
    local.pixels = c.pixels;
    if (stats)
        *stats = local;
    return 0;
}
