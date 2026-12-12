/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Backend-neutral 2D draw list recording (shapes, glyphs, images, clip stacks) | Nagrywanie niezależnej od backendu listy rysowania 2D (kształty, glify, obrazy, przycięcia) */
/* Draw list recording. Instance layout, shape parameters, run splitting and
 * the transform/opacity/clip stacks follow PS5_VKHomebrewUI
 * src/gfx/draw_list.{hpp,cpp} (Copyright (C) 2026 BlackBearReloaded,
 * GPL-3.0-or-later, rev 2188642afbcc8d84d36149124f3d9e39dc1b1a05), rewritten
 * in C with a fixed arena, input validation and culling. */
#include "draw_list.h"
#include "font_atlas.h"
#include "memory_budget.h"
#include <errno.h>
#include <string.h>

/* Identical float results on arm64 hosts (FMA fusion) and the x86-64 console. */
#pragma clang fp contract(off)

#define CULL_PAD 4.0f /* conservative anti-aliasing margin for viewport scale >= 0.25 */
#define ELLIPSIS 0x2026u

typedef struct {float scale, dx, dy;} Transform;
struct DrawList {
    DlInstance *instances;
    DlRun *runs;
    uint32_t count, capacity, run_count, run_capacity;
    uint32_t dropped, invalid, stack_errors;
    uint32_t clip_depth, transform_depth, opacity_depth;
    DlRect clips[DL_STACK_DEPTH];
    Transform transforms[DL_STACK_DEPTH], transform;
    float opacities[DL_STACK_DEPTH], opacity;
};

static int finite(float v)
{
    return v == v && v - v == 0.0f;
}

static float clamp01(float v)
{
    return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
}

static float floor_small(float v) /* |v| < 2^31 */
{
    float t = (float)(long long)v;
    return t > v ? t - 1.0f : t;
}

static float ceil_small(float v)
{
    float t = (float)(long long)v;
    return t < v ? t + 1.0f : t;
}

static float minf(float a, float b)
{
    return a < b ? a : b;
}

static float maxf(float a, float b)
{
    return a > b ? a : b;
}

static float absf(float v)
{
    return v < 0.0f ? -v : v;
}

void dl_sincos(float angle, float *sine, float *cosine)
{
    const float two_pi_hi = 6.28318548f, two_pi_lo = -1.7484555e-7f, half_pi = 1.57079637f, pi = 3.14159274f;
    float s = 0.0f, c = 1.0f;
    if (finite(angle) && absf(angle) <= 1.0e6f) {
        float k = floor_small(angle * 0.159154943f + 0.5f);
        float x = (angle - k * two_pi_hi) - k * two_pi_lo; /* [-pi, pi] */
        float sign = 1.0f;
        if (x > half_pi) {
            x = pi - x;
            sign = -1.0f;
        } else if (x < -half_pi) {
            x = -pi - x;
            sign = -1.0f;
        }
        float x2 = x * x;
        s = x * (1.0f + x2 * (-1.0f / 6.0f + x2 * (1.0f / 120.0f + x2 * (-1.0f / 5040.0f + x2 *
            (1.0f / 362880.0f + x2 * (-1.0f / 39916800.0f))))));
        c = sign * (1.0f + x2 * (-0.5f + x2 * (1.0f / 24.0f + x2 * (-1.0f / 720.0f + x2 * (1.0f / 40320.0f + x2 *
            (-1.0f / 3628800.0f + x2 * (1.0f / 479001600.0f)))))));
    }
    if (sine)
        *sine = s;
    if (cosine)
        *cosine = c;
}

size_t dl_bytes(uint32_t max_instances, uint32_t max_runs)
{
    if (!max_instances)
        max_instances = DL_DEFAULT_INSTANCES;
    if (!max_runs)
        max_runs = DL_DEFAULT_RUNS;
    if (max_instances > DL_INSTANCE_LIMIT || max_runs > DL_RUN_LIMIT)
        return 0;
    return sizeof(DrawList) + (size_t)max_instances * sizeof(DlInstance) + (size_t)max_runs * sizeof(DlRun);
}

DrawList *dl_create(uint32_t max_instances, uint32_t max_runs)
{
    size_t bytes = dl_bytes(max_instances, max_runs);
    if (!bytes) {
        errno = EINVAL;
        return NULL;
    }
    unsigned char *block = memory_alloc(bytes);
    if (!block)
        return NULL;
    DrawList *dl = (DrawList *)block;
    memset(dl, 0, sizeof(*dl));
    dl->capacity = max_instances ? max_instances : DL_DEFAULT_INSTANCES;
    dl->run_capacity = max_runs ? max_runs : DL_DEFAULT_RUNS;
    dl->instances = (DlInstance *)(block + sizeof(DrawList));
    dl->runs = (DlRun *)(block + sizeof(DrawList) + (size_t)dl->capacity * sizeof(DlInstance));
    dl_reset(dl);
    return dl;
}

void dl_destroy(DrawList *dl)
{
    memory_free(dl);
}

void dl_reset(DrawList *dl)
{
    if (!dl)
        return;
    dl->count = dl->run_count = dl->dropped = dl->invalid = dl->stack_errors = 0;
    dl->clip_depth = dl->transform_depth = dl->opacity_depth = 0;
    dl->transform = (Transform){1.0f, 0.0f, 0.0f};
    dl->opacity = 1.0f;
}

const DlInstance *dl_instances(const DrawList *dl, uint32_t *count)
{
    if (count)
        *count = dl ? dl->count : 0;
    return dl ? dl->instances : NULL;
}

const DlRun *dl_runs(const DrawList *dl, uint32_t *count)
{
    if (count)
        *count = dl ? dl->run_count : 0;
    return dl ? dl->runs : NULL;
}

void dl_stats(const DrawList *dl, DlStats *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    if (!dl)
        return;
    out->instances = dl->count;
    out->runs = dl->run_count;
    out->capacity = dl->capacity;
    out->run_capacity = dl->run_capacity;
    out->dropped = dl->dropped;
    out->invalid = dl->invalid;
    out->stack_errors = dl->stack_errors;
    out->depth = dl->clip_depth + dl->transform_depth + dl->opacity_depth;
}

DlColor dl_rgb(uint32_t rgb)
{
    return dl_rgba(rgb, 1.0f);
}

DlColor dl_rgba(uint32_t rgb, float alpha)
{
    DlColor c = {(float)((rgb >> 16) & 255u) / 255.0f, (float)((rgb >> 8) & 255u) / 255.0f,
                 (float)(rgb & 255u) / 255.0f, clamp01(alpha)};
    return c;
}

DlColor dl_with_alpha(DlColor c, float alpha)
{
    c.a = clamp01(c.a * clamp01(alpha));
    return c;
}

DlColor dl_mix(DlColor a, DlColor b, float t)
{
    t = clamp01(t);
    DlColor c = {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
    return c;
}

/* ---- geometry ---- */

static int rect_valid(DlRect r)
{
    return finite(r.x) && finite(r.y) && finite(r.w) && finite(r.h) && r.w >= 0.0f && r.h >= 0.0f &&
           absf(r.x) <= DL_COORD_LIMIT && absf(r.y) <= DL_COORD_LIMIT && r.w <= 2.0f * DL_COORD_LIMIT &&
           r.h <= 2.0f * DL_COORD_LIMIT;
}

static int length_valid(float v)
{
    return finite(v) && v >= 0.0f && v <= DL_COORD_LIMIT;
}

static int color_valid(DlColor c)
{
    return finite(c.r) && finite(c.g) && finite(c.b) && finite(c.a);
}

static DlRect intersect(DlRect a, DlRect b)
{
    float x0 = maxf(a.x, b.x), y0 = maxf(a.y, b.y);
    float x1 = minf(a.x + a.w, b.x + b.w), y1 = minf(a.y + a.h, b.y + b.h);
    DlRect r = {x0, y0, maxf(0.0f, x1 - x0), maxf(0.0f, y1 - y0)};
    return r;
}

static DlRect apply(const DrawList *dl, DlRect r)
{
    DlRect t = {r.x * dl->transform.scale + dl->transform.dx, r.y * dl->transform.scale + dl->transform.dy,
                r.w * dl->transform.scale, r.h * dl->transform.scale};
    return t;
}

static void set4(float *out, float a, float b, float c, float d)
{
    out[0] = a;
    out[1] = b;
    out[2] = c;
    out[3] = d;
}

static void set_color(const DrawList *dl, float *out, DlColor c)
{
    set4(out, clamp01(c.r), clamp01(c.g), clamp01(c.b), clamp01(clamp01(c.a) * dl->opacity));
}

int dl_instance_bounds(const DlInstance *in, float pixel, DlRect *out)
{
    if (!in || !out || !finite(pixel) || pixel < 0.0f)
        return -1;
    for (unsigned i = 0; i < 24; ++i)
        if (!finite(((const float *)in)[i]))
            return -1;
    float shape = in->params[3];
    if (!(shape >= 0.0f && shape < (float)DL_SHAPE_COUNT) || in->rect[2] < 0.0f || in->rect[3] < 0.0f)
        return -1;
    int s = (int)shape;
    if ((float)s != shape)
        return -1;
    float pad = s == DL_SHAPE_GLYPH || s == DL_SHAPE_IMAGE ? 0.0f : maxf(0.0f, in->params[2]) + pixel;
    float hw = 0.5f * in->rect[2] + pad, hh = 0.5f * in->rect[3] + pad;
    float cx = in->rect[0] + 0.5f * in->rect[2], cy = in->rect[1] + 0.5f * in->rect[3];
    int box = s == DL_SHAPE_ROUNDED_RECT || s == DL_SHAPE_SHADOW || s == DL_SHAPE_TRIANGLE;
    if (box && in->extra[0] != 0.0f) {
        float sn, cs;
        dl_sincos(in->extra[0], &sn, &cs);
        float rw = absf(cs) * hw + absf(sn) * hh, rh = absf(sn) * hw + absf(cs) * hh;
        hw = rw;
        hh = rh;
        *out = dl_make_rect(cx - hw, cy - hh, 2.0f * hw, 2.0f * hh);
        return 0;
    }
    /* Unrotated: the edges as the GPU quad has them (rect.xy - pad, rect.xy + size + pad); centre - half
     * can land one ulp inside an edge on a pixel centre and drop that row (item 60, lavapipe views). */
    *out = dl_make_rect(in->rect[0] - pad, in->rect[1] - pad, in->rect[2] + 2.0f * pad, in->rect[3] + 2.0f * pad);
    return 0;
}

static int fail(DrawList *dl, int error)
{
    if (dl) {
        if (error == ENOSPC)
            ++dl->dropped;
        else
            ++dl->invalid;
    }
    errno = error;
    return -1;
}

/* Validates, culls and appends one instance (texture != 0 only for images). */
static int commit(DrawList *dl, const DlInstance *in, uint32_t texture)
{
    DlRect bounds;
    /* The transformed instance must stay in range too (zoom stacks multiply
     * sizes): both edges within +-2 limits, extent within 4 limits. */
    if (dl_instance_bounds(in, CULL_PAD, &bounds) || absf(bounds.x) > 2.0f * DL_COORD_LIMIT ||
        absf(bounds.y) > 2.0f * DL_COORD_LIMIT || bounds.w > 4.0f * DL_COORD_LIMIT ||
        bounds.h > 4.0f * DL_COORD_LIMIT)
        return fail(dl, EINVAL);
    int shape = (int)in->params[3];
    float alpha = maxf(in->color_top[3], in->color_bottom[3]);
    if ((shape == DL_SHAPE_ROUNDED_RECT || shape == DL_SHAPE_CHAMFER) && in->params[1] > 0.0f)
        alpha = maxf(alpha, in->border_color[3]);
    if (alpha <= 0.0f || in->rect[2] <= 0.0f || in->rect[3] <= 0.0f)
        return 0;
    DlRect canvas = {0.0f, 0.0f, DL_VIRTUAL_WIDTH, DL_VIRTUAL_HEIGHT};
    DlRect visible = dl->clip_depth ? dl->clips[dl->clip_depth - 1] : canvas;
    DlRect hit = intersect(intersect(bounds, visible), canvas);
    if (hit.w <= 0.0f || hit.h <= 0.0f)
        return 0;
    if (dl->count >= dl->capacity)
        return fail(dl, ENOSPC);
    uint32_t clipped = dl->clip_depth ? 1u : 0u;
    DlRect clip = clipped ? dl->clips[dl->clip_depth - 1] : dl_make_rect(0, 0, 0, 0);
    DlRun *last = dl->run_count ? &dl->runs[dl->run_count - 1] : NULL;
    int same_clip = last && last->clipped == clipped &&
                    (!clipped || (last->clip.x == clip.x && last->clip.y == clip.y && last->clip.w == clip.w &&
                                  last->clip.h == clip.h));
    if (!last || !same_clip || (texture && last->texture && last->texture != texture)) {
        if (dl->run_count >= dl->run_capacity)
            return fail(dl, ENOSPC);
        last = &dl->runs[dl->run_count++];
        last->first = dl->count;
        last->count = 0;
        last->texture = texture;
        last->clipped = clipped;
        last->clip = clip;
    }
    if (texture)
        last->texture = texture; /* untextured instances share a textured run */
    ++last->count;
    dl->instances[dl->count++] = *in;
    return 0;
}

static int box_shape(DrawList *dl, DlRect r, float radius, DlColor top, DlColor bottom, float border,
                     DlColor border_color, float shape, float softness, float angle, float horizontal)
{
    if (!dl)
        return fail(dl, EINVAL);
    if (!rect_valid(r) || !length_valid(radius) || !length_valid(border) || !length_valid(softness) ||
        !color_valid(top) || !color_valid(bottom) || !color_valid(border_color) || !finite(angle) ||
        absf(angle) > DL_ANGLE_LIMIT)
        return fail(dl, EINVAL);
    DlInstance in;
    memset(&in, 0, sizeof(in));
    DlRect t = apply(dl, r);
    set4(in.rect, t.x, t.y, t.w, t.h);
    set_color(dl, in.color_top, top);
    set_color(dl, in.color_bottom, bottom);
    set_color(dl, in.border_color, border_color);
    float scale = dl->transform.scale, soft = softness * scale;
    if (shape == (float)DL_SHAPE_SHADOW && soft < 0.5f)
        soft = 0.5f; /* the shader needs a non-zero band: smoothstep(-s, s, d) */
    set4(in.params, radius * scale, border * scale, soft, shape);
    set4(in.extra, angle, horizontal, 0.0f, 0.0f);
    return commit(dl, &in, 0);
}

int dl_rect(DrawList *dl, DlRect r, DlColor fill)
{
    return box_shape(dl, r, 0.0f, fill, fill, 0.0f, fill, DL_SHAPE_ROUNDED_RECT, 0.0f, 0.0f, 0.0f);
}

int dl_rounded_rect(DrawList *dl, DlRect r, float radius, DlColor fill)
{
    return box_shape(dl, r, radius, fill, fill, 0.0f, fill, DL_SHAPE_ROUNDED_RECT, 0.0f, 0.0f, 0.0f);
}

int dl_bordered_rect(DrawList *dl, DlRect r, float radius, DlColor fill, float border, DlColor border_color)
{
    return box_shape(dl, r, radius, fill, fill, border, border_color, DL_SHAPE_ROUNDED_RECT, 0.0f, 0.0f, 0.0f);
}

int dl_gradient(DrawList *dl, DlRect r, float radius, DlColor top, DlColor bottom)
{
    return box_shape(dl, r, radius, top, bottom, 0.0f, top, DL_SHAPE_ROUNDED_RECT, 0.0f, 0.0f, 0.0f);
}

int dl_gradient_h(DrawList *dl, DlRect r, float radius, DlColor left, DlColor right)
{
    return box_shape(dl, r, radius, left, right, 0.0f, left, DL_SHAPE_ROUNDED_RECT, 0.0f, 0.0f, 1.0f);
}

int dl_rotated_rect(DrawList *dl, DlRect r, float radius, float angle, DlColor fill)
{
    return box_shape(dl, r, radius, fill, fill, 0.0f, fill, DL_SHAPE_ROUNDED_RECT, 0.0f, angle, 0.0f);
}

int dl_chamfer_rect(DrawList *dl, DlRect r, float cut, DlColor fill, float border, DlColor border_color)
{
    return box_shape(dl, r, cut, fill, fill, border, border_color, DL_SHAPE_CHAMFER, 0.0f, 0.0f, 0.0f);
}

int dl_shadow(DrawList *dl, DlRect r, float radius, float softness, DlColor color)
{
    return box_shape(dl, r, radius, color, color, 0.0f, color, DL_SHAPE_SHADOW, softness, 0.0f, 0.0f);
}

int dl_glow(DrawList *dl, DlRect r, float radius, float spread, DlColor color)
{
    return dl_shadow(dl, r, radius, spread, color);
}

int dl_circle(DrawList *dl, float cx, float cy, float radius, DlColor fill)
{
    if (!finite(cx) || !finite(cy) || !length_valid(radius))
        return fail(dl, EINVAL);
    return dl_rounded_rect(dl, dl_make_rect(cx - radius, cy - radius, 2.0f * radius, 2.0f * radius), radius, fill);
}

int dl_ring(DrawList *dl, float cx, float cy, float radius, float thickness, DlColor color)
{
    if (!finite(cx) || !finite(cy) || !length_valid(radius))
        return fail(dl, EINVAL);
    DlColor clear = color;
    clear.a = 0.0f;
    return dl_bordered_rect(dl, dl_make_rect(cx - radius, cy - radius, 2.0f * radius, 2.0f * radius), radius, clear,
                            thickness, color);
}

int dl_arc(DrawList *dl, float cx, float cy, float radius, float thickness, float start, float sweep, DlColor color,
           int round_caps)
{
    if (!dl || !finite(cx) || !finite(cy) || !length_valid(radius) || !length_valid(thickness) || !finite(start) ||
        !finite(sweep) || absf(start) > DL_ANGLE_LIMIT || absf(sweep) > DL_ANGLE_LIMIT || !color_valid(color))
        return fail(dl, EINVAL);
    if (sweep <= 0.0f || thickness <= 0.0f)
        return 0;
    DlRect r = {cx - radius, cy - radius, 2.0f * radius, 2.0f * radius};
    if (!rect_valid(r))
        return fail(dl, EINVAL);
    DlInstance in;
    memset(&in, 0, sizeof(in));
    DlRect t = apply(dl, r);
    set4(in.rect, t.x, t.y, t.w, t.h);
    set_color(dl, in.color_top, color);
    set_color(dl, in.color_bottom, color);
    set4(in.params, start, thickness * dl->transform.scale, 0.0f, DL_SHAPE_ARC);
    set4(in.extra, minf(sweep, 6.2831853f), round_caps ? 0.0f : 1.0f, 0.0f, 0.0f);
    return commit(dl, &in, 0);
}

int dl_capsule(DrawList *dl, float x1, float y1, float x2, float y2, float thickness, DlColor color)
{
    if (!dl || !finite(x1) || !finite(y1) || !finite(x2) || !finite(y2) || !length_valid(thickness) ||
        !color_valid(color))
        return fail(dl, EINVAL);
    if (thickness <= 0.0f)
        return 0;
    float half = 0.5f * thickness;
    DlRect bounds = {minf(x1, x2) - half, minf(y1, y2) - half, absf(x2 - x1) + thickness, absf(y2 - y1) + thickness};
    if (!rect_valid(bounds))
        return fail(dl, EINVAL);
    DlInstance in;
    memset(&in, 0, sizeof(in));
    DlRect t = apply(dl, bounds);
    const Transform *m = &dl->transform;
    set4(in.rect, t.x, t.y, t.w, t.h);
    set_color(dl, in.color_top, color);
    set_color(dl, in.color_bottom, color);
    set4(in.params, 0.0f, thickness * m->scale, 0.0f, DL_SHAPE_CAPSULE);
    set4(in.extra, x1 * m->scale + m->dx, y1 * m->scale + m->dy, x2 * m->scale + m->dx, y2 * m->scale + m->dy);
    return commit(dl, &in, 0);
}

int dl_triangle(DrawList *dl, DlRect r, DlColor fill, float outline, float angle)
{
    return box_shape(dl, r, 0.0f, fill, fill, outline, fill, DL_SHAPE_TRIANGLE, 0.0f, angle, 0.0f);
}

int dl_star(DrawList *dl, float cx, float cy, float radius, DlColor fill, float outline)
{
    if (!finite(cx) || !finite(cy) || !length_valid(radius))
        return fail(dl, EINVAL);
    return box_shape(dl, dl_make_rect(cx - radius, cy - radius, 2.0f * radius, 2.0f * radius), 0.0f, fill, fill,
                     outline, fill, DL_SHAPE_STAR, 0.0f, 0.0f, 0.0f);
}

int dl_image_gradient(DrawList *dl, uint32_t texture, DlRect r, DlRect uv, DlColor top, DlColor bottom,
                      float radius)
{
    if (!dl || !texture || (texture & 0xfffffff0u) == DL_FONT_HANDLE_BASE || !rect_valid(r) ||
        !finite(uv.x) || !finite(uv.y) || !finite(uv.w) || !finite(uv.h) || absf(uv.x) > 64.0f ||
        absf(uv.y) > 64.0f || absf(uv.w) > 64.0f || absf(uv.h) > 64.0f || !length_valid(radius) ||
        !color_valid(top) || !color_valid(bottom))
        return fail(dl, EINVAL);
    DlInstance in;
    memset(&in, 0, sizeof(in));
    DlRect t = apply(dl, r);
    set4(in.rect, t.x, t.y, t.w, t.h);
    set_color(dl, in.color_top, top);
    set_color(dl, in.color_bottom, bottom);
    set4(in.params, radius * dl->transform.scale, 0.0f, 0.0f, DL_SHAPE_IMAGE);
    set4(in.extra, uv.x, uv.y, uv.x + uv.w, uv.y + uv.h);
    return commit(dl, &in, texture);
}

int dl_image(DrawList *dl, uint32_t texture, DlRect r, DlRect uv, DlColor tint, float radius)
{
    return dl_image_gradient(dl, texture, r, uv, tint, tint, radius);
}

/* ---- text ---- */

static int glyph_instance(DrawList *dl, const FontGlyph *g, float pen, float baseline, DlColor color,
                          float atlas_w, float atlas_h)
{
    if (!g->width || !g->height)
        return 0;
    DlInstance in;
    memset(&in, 0, sizeof(in));
    DlRect t = apply(dl, dl_make_rect(pen + (float)g->left, baseline + (float)g->top, (float)g->width,
                                      (float)g->height));
    set4(in.rect, t.x, t.y, t.w, t.h);
    set_color(dl, in.color_top, color);
    set_color(dl, in.color_bottom, color);
    set4(in.params, 0.0f, 0.0f, (float)DL_FONT_SLOT, DL_SHAPE_GLYPH);
    set4(in.extra, (float)g->x / atlas_w, (float)g->y / atlas_h, (float)(g->x + g->width) / atlas_w,
         (float)(g->y + g->height) / atlas_h);
    return commit(dl, &in, 0);
}

static int text_args(DrawList *dl, const struct FontAtlas *atlas, int role, const char *text, float x,
                     float baseline, DlColor color, float *atlas_w, float *atlas_h)
{
    unsigned w = 0, h = 0;
    if (!dl || !atlas || !text || role < 0 || role >= FONT_ROLE_COUNT || !finite(x) || !finite(baseline) ||
        absf(x) > DL_COORD_LIMIT || absf(baseline) > DL_COORD_LIMIT || !color_valid(color) ||
        strnlen(text, FONT_TEXT_LIMIT) >= FONT_TEXT_LIMIT || !font_atlas_pixels(atlas, &w, &h) || !w || !h)
        return -1;
    *atlas_w = (float)w;
    *atlas_h = (float)h;
    return 0;
}

static DlTextCapture capture_fn;
static void *capture_context;
static int capture_held;
void dl_text_capture(DlTextCapture fn, void *context)
{
    capture_fn = fn;
    capture_context = context;
    capture_held = 0;
}
void dl_text_capture_hold(int delta)
{
    capture_held += delta;
}
void dl_text_capture_emit(const char *text, int cut)
{
    if (capture_fn && capture_held <= 0 && text)
        capture_fn(capture_context, text, cut);
}

int dl_text(DrawList *dl, const struct FontAtlas *atlas, int role, const char *text, float x, float baseline,
            DlColor color, float *advance)
{
    float aw, ah;
    if (advance)
        *advance = 0.0f;
    dl_text_capture_emit(text, 0);
    if (text_args(dl, atlas, role, text, x, baseline, color, &aw, &ah))
        return fail(dl, EINVAL);
    float pen = floor_small(x + 0.5f), base = floor_small(baseline + 0.5f);
    int missing = 0, full = 0;
    while (*text) {
        const FontGlyph *g = font_atlas_glyph_or_fallback(atlas, role, font_utf8_next(&text), &missing);
        if (glyph_instance(dl, g, pen, base, color, aw, ah) && errno == ENOSPC)
            full = 1;
        pen += (float)g->advance;
    }
    if (advance)
        *advance = pen - floor_small(x + 0.5f);
    if (full) {
        errno = ENOSPC;
        return -1;
    }
    return missing;
}

int dl_text_fit(DrawList *dl, const struct FontAtlas *atlas, int role, const char *text, float x, float baseline,
                float max_width, DlColor color, float *advance)
{
    float aw, ah;
    if (advance)
        *advance = 0.0f;
    if (text_args(dl, atlas, role, text, x, baseline, color, &aw, &ah) || !finite(max_width) || max_width < 0.0f)
        return fail(dl, EINVAL);
    const FontGlyph *dot = font_atlas_glyph(atlas, role, ELLIPSIS);
    const FontGlyph *period = font_atlas_glyph(atlas, role, '.');
    int ellipsis_width = dot ? dot->advance : period ? 3 * period->advance : 0;
    int total = 0;
    for (const char *p = text; *p;)
        total += font_atlas_glyph_or_fallback(atlas, role, font_utf8_next(&p), NULL)->advance;
    int limit = (int)floor_small(minf(max_width, 2.0f * DL_COORD_LIMIT));
    int cut = total > limit, budget = cut ? limit - ellipsis_width : limit, used = 0, full = 0;
    dl_text_capture_emit(text, cut);
    float pen = floor_small(x + 0.5f), base = floor_small(baseline + 0.5f), start = pen;
    while (*text && budget >= 0) {
        const FontGlyph *g = font_atlas_glyph_or_fallback(atlas, role, font_utf8_next(&text), NULL);
        if (used + g->advance > budget)
            break;
        if (glyph_instance(dl, g, pen, base, color, aw, ah) && errno == ENOSPC)
            full = 1;
        pen += (float)g->advance;
        used += g->advance;
    }
    if (cut && (dot || period) && ellipsis_width <= limit) {
        for (int i = 0; i < (dot ? 1 : 3); ++i) {
            const FontGlyph *g = dot ? dot : period;
            if (glyph_instance(dl, g, pen, base, color, aw, ah) && errno == ENOSPC)
                full = 1;
            pen += (float)g->advance;
        }
    }
    if (advance)
        *advance = pen - start;
    if (full) {
        errno = ENOSPC;
        return -1;
    }
    return 0;
}

/* ---- state ---- */

int dl_push_clip(DrawList *dl, DlRect r)
{
    if (!dl || !rect_valid(r))
        return fail(dl, EINVAL);
    if (dl->clip_depth >= DL_STACK_DEPTH) {
        ++dl->stack_errors;
        errno = EOVERFLOW;
        return -1;
    }
    DlRect t = apply(dl, r);
    dl->clips[dl->clip_depth] = dl->clip_depth ? intersect(dl->clips[dl->clip_depth - 1], t) : t;
    ++dl->clip_depth;
    return 0;
}

void dl_pop_clip(DrawList *dl)
{
    if (!dl)
        return;
    if (dl->clip_depth)
        --dl->clip_depth;
    else
        ++dl->stack_errors;
}

int dl_push_transform(DrawList *dl, float scale, float origin_x, float origin_y, float dx, float dy)
{
    if (!dl || !finite(scale) || scale < 0.0f || scale > 64.0f || !finite(origin_x) || !finite(origin_y) ||
        !finite(dx) || !finite(dy) || absf(origin_x) > DL_COORD_LIMIT || absf(origin_y) > DL_COORD_LIMIT ||
        absf(dx) > DL_COORD_LIMIT || absf(dy) > DL_COORD_LIMIT)
        return fail(dl, EINVAL);
    if (dl->transform_depth >= DL_STACK_DEPTH) {
        ++dl->stack_errors;
        errno = EOVERFLOW;
        return -1;
    }
    dl->transforms[dl->transform_depth++] = dl->transform;
    /* p -> origin + (p - origin) * scale + d, then the parent transform. */
    float local_dx = origin_x - origin_x * scale + dx, local_dy = origin_y - origin_y * scale + dy;
    Transform next = {dl->transform.scale * scale, dl->transform.dx + dl->transform.scale * local_dx,
                      dl->transform.dy + dl->transform.scale * local_dy};
    dl->transform = next;
    return 0;
}

void dl_pop_transform(DrawList *dl)
{
    if (!dl)
        return;
    if (dl->transform_depth)
        dl->transform = dl->transforms[--dl->transform_depth];
    else
        ++dl->stack_errors;
}

int dl_push_opacity(DrawList *dl, float opacity)
{
    if (!dl || !finite(opacity))
        return fail(dl, EINVAL);
    if (dl->opacity_depth >= DL_STACK_DEPTH) {
        ++dl->stack_errors;
        errno = EOVERFLOW;
        return -1;
    }
    dl->opacities[dl->opacity_depth++] = dl->opacity;
    dl->opacity *= clamp01(opacity);
    return 0;
}

void dl_pop_opacity(DrawList *dl)
{
    if (!dl)
        return;
    if (dl->opacity_depth)
        dl->opacity = dl->opacities[--dl->opacity_depth];
    else
        ++dl->stack_errors;
}

/* ---- damage ---- */

static int union_bounds(const DlInstance *in, const DlRun *run, DlRect *acc, int *have)
{
    DlRect b;
    if (dl_instance_bounds(in, CULL_PAD, &b))
        return -1;
    if (run->clipped)
        b = intersect(b, run->clip);
    if (b.w <= 0.0f || b.h <= 0.0f)
        return 0;
    if (!*have) {
        *acc = b;
        *have = 1;
        return 0;
    }
    float x0 = minf(acc->x, b.x), y0 = minf(acc->y, b.y);
    float x1 = maxf(acc->x + acc->w, b.x + b.w), y1 = maxf(acc->y + acc->h, b.y + b.h);
    *acc = dl_make_rect(x0, y0, x1 - x0, y1 - y0);
    return 0;
}

int dl_damage(const DrawList *previous, const DrawList *current, DlRect *out)
{
    DlRect canvas = {0.0f, 0.0f, DL_VIRTUAL_WIDTH, DL_VIRTUAL_HEIGHT};
    if (out)
        *out = canvas;
    if (!previous || !current || !out || previous->dropped || current->dropped || previous->count != current->count)
        return 2;
    DlRect acc = {0, 0, 0, 0};
    int have = 0;
    uint32_t ra = 0, rb = 0, ia = 0, ib = 0; /* run index and position inside it */
    for (uint32_t i = 0; i < current->count; ++i) {
        while (ra < previous->run_count && ia >= previous->runs[ra].count) {
            ++ra;
            ia = 0;
        }
        while (rb < current->run_count && ib >= current->runs[rb].count) {
            ++rb;
            ib = 0;
        }
        if (ra >= previous->run_count || rb >= current->run_count)
            return 2;
        const DlRun *pa = &previous->runs[ra], *pb = &current->runs[rb];
        const DlInstance *a = &previous->instances[i], *b = &current->instances[i];
        int image = (int)a->params[3] == DL_SHAPE_IMAGE;
        int same = !memcmp(a, b, sizeof(*a)) && pa->clipped == pb->clipped &&
                   (!pa->clipped || !memcmp(&pa->clip, &pb->clip, sizeof(pa->clip))) &&
                   (!image || pa->texture == pb->texture);
        if (!same && (union_bounds(a, pa, &acc, &have) || union_bounds(b, pb, &acc, &have)))
            return 2;
        ++ia;
        ++ib;
    }
    if (!have)
        return 0;
    acc = intersect(acc, canvas);
    if (acc.w <= 0.0f || acc.h <= 0.0f)
        return 0;
    float x0 = floor_small(acc.x), y0 = floor_small(acc.y);
    float x1 = ceil_small(acc.x + acc.w), y1 = ceil_small(acc.y + acc.h);
    *out = dl_make_rect(x0, y0, x1 - x0, y1 - y0);
    return 1;
}

#ifdef DRAW_LIST_TEST
/* Host tests only: append an unvalidated instance (fuzzing the backends) and
 * corrupt run bookkeeping. Never compiled into the application. */
int dl_test_append_raw(DrawList *dl, const DlInstance *in, uint32_t texture)
{
    if (!dl || !in || dl->count >= dl->capacity || dl->run_count >= dl->run_capacity)
        return -1;
    DlRun *run = &dl->runs[dl->run_count++];
    memset(run, 0, sizeof(*run));
    run->first = dl->count;
    run->count = 1;
    run->texture = texture;
    dl->instances[dl->count++] = *in;
    return 0;
}

int dl_test_set_run(DrawList *dl, uint32_t index, uint32_t first, uint32_t count, uint32_t clipped, DlRect clip)
{
    if (!dl || index >= dl->run_count)
        return -1;
    dl->runs[index].first = first;
    dl->runs[index].count = count;
    dl->runs[index].clipped = clipped;
    dl->runs[index].clip = clip;
    return 0;
}
#endif
