/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_DRAW_LIST_H
#define PS5PCGL_DRAW_LIST_H
#include <stddef.h>
#include <stdint.h>
/* Backend-neutral 2D draw list (UI 2.0, docs/UI_RENDERER.md).
 *
 * Screens record one frame of shapes, glyphs and images in a 1920x1080
 * virtual canvas; a backend (draw_cpu.c, the Vulkan draw_vk.c) rasterises the
 * same instances. One DlInstance (96 B) per primitive with the layout and the
 * shape semantics of PS5_VKHomebrewUI hui::gfx::Instance / batch.vert /
 * batch.frag (GPL-3.0-or-later, https://github.com/mihawk-99/PS5_VKHomebrewUI
 * rev 2188642afbcc8d84d36149124f3d9e39dc1b1a05), so the GPU shaders can be
 * reused unchanged except for the glyph rule below.
 *
 * Instances are grouped into runs that share an image texture and a clip
 * rectangle. Transform (scale + offset) and opacity are applied while
 * recording. Storage is a fixed arena allocated once by dl_create (memory
 * budget); recording never allocates. When the arena is full further
 * primitives are dropped and counted (dl_stats), the frame stays consistent.
 *
 * Content outside the virtual canvas is never visible on any backend (the
 * canvas is the implicit root clip; Vulkan sets the scissor to the viewport).
 * Not thread-safe: one list per producer thread. */

#define DL_VIRTUAL_WIDTH 1920.0f
#define DL_VIRTUAL_HEIGHT 1080.0f
#define DL_INSTANCE_LIMIT 65536u /* upper bound accepted by dl_create */
#define DL_RUN_LIMIT 16384u
#define DL_DEFAULT_INSTANCES 8192u /* 768 KiB */
#define DL_DEFAULT_RUNS 1024u
#define DL_STACK_DEPTH 16u /* clip, transform and opacity stacks */
#define DL_COORD_LIMIT 100000.0f /* |coordinate| of an argument; the transformed instance must also lie
                                  * within +-2 limits with extent <= 4 limits (else EINVAL) */
#define DL_ANGLE_LIMIT 1000.0f   /* |angle| in radians */
#define DL_TEXTURE_NONE 0u
/* Font atlas handle: base 0xf0000000 + slot (VKHomebrewUI convention). Glyph
 * instances keep run texture 0; params[2] carries the slot. */
#define DL_FONT_HANDLE_BASE 0xf0000000u
#define DL_FONT_SLOT 1u
#define DL_FONT_TEXTURE (DL_FONT_HANDLE_BASE + DL_FONT_SLOT)

/* Shape codes stored in params[3] (same numbers as batch.frag). */
enum {
    DL_SHAPE_ROUNDED_RECT = 0, /* params {radius, border, 0, 0}; extra {angle, horizontal, 0, 0} */
    DL_SHAPE_GLYPH = 1,        /* params {range, 0, slot, 1}; extra {u0, v0, u1, v1}; range 0 = coverage */
    DL_SHAPE_SHADOW = 2,       /* params {radius, 0, softness, 2}; extra {angle, 0, 0, 0} */
    DL_SHAPE_IMAGE = 3,        /* params {radius, 0, 0, 3}; extra {u0, v0, u1, v1}; colours = tint */
    DL_SHAPE_CAPSULE = 4,      /* params {0, thickness, 0, 4}; extra {x1, y1, x2, y2} (virtual) */
    DL_SHAPE_TRIANGLE = 5,     /* params {0, outline, 0, 5}; extra {angle, 0, 0, 0} */
    DL_SHAPE_STAR = 6,         /* params {0, outline, 0, 6} */
    DL_SHAPE_ARC = 7,          /* params {start, thickness, 0, 7}; extra {sweep, cut_caps, 0, 0} */
    DL_SHAPE_CHAMFER = 8,      /* params {cut, border, 0, 8} */
    DL_SHAPE_COUNT = 9
};

typedef struct {float r, g, b, a;} DlColor; /* straight alpha, 0..1 */
typedef struct {float x, y, w, h;} DlRect;
/* One instanced quad; field order matches the vertex attributes. */
typedef struct {
    float rect[4];         /* x, y, w, h in virtual pixels (transform applied) */
    float color_top[4];    /* rgba straight alpha (opacity applied) */
    float color_bottom[4];
    float border_color[4];
    float params[4];
    float extra[4];
} DlInstance;
_Static_assert(sizeof(DlInstance) == 96, "DlInstance must match the GPU vertex layout");
/* Consecutive instances sharing an image texture and a clip rectangle. */
typedef struct {
    uint32_t first, count;
    uint32_t texture; /* image texture id, DL_TEXTURE_NONE for none */
    uint32_t clipped; /* 1: clip (virtual pixels, transform applied) is active */
    DlRect clip;
} DlRun;
typedef struct {
    uint32_t instances, runs, capacity, run_capacity;
    uint32_t dropped;      /* primitives rejected because the arena was full */
    uint32_t invalid;      /* primitives rejected for non-finite/out-of-range input */
    uint32_t stack_errors; /* push overflow / pop on empty stack */
    uint32_t depth;        /* current clip+transform+opacity depth (0 at frame end) */
} DlStats;

typedef struct DrawList DrawList;
struct FontAtlas;

/* Capacity 1..DL_INSTANCE_LIMIT instances, 1..DL_RUN_LIMIT runs (0 = defaults).
 * NULL with errno ENOMEM/EINVAL. */
DrawList *dl_create(uint32_t max_instances, uint32_t max_runs);
void dl_destroy(DrawList *dl);
/* Starts a new frame: empties instances, runs and every stack, clears counters. */
void dl_reset(DrawList *dl);
const DlInstance *dl_instances(const DrawList *dl, uint32_t *count);
const DlRun *dl_runs(const DrawList *dl, uint32_t *count);
void dl_stats(const DrawList *dl, DlStats *out);
/* Bytes charged to the memory budget by dl_create. */
size_t dl_bytes(uint32_t max_instances, uint32_t max_runs);

/* ---- Colours ---- */
DlColor dl_rgb(uint32_t rgb);                /* 0xRRGGBB, opaque */
DlColor dl_rgba(uint32_t rgb, float alpha);  /* alpha clamped to 0..1 */
DlColor dl_with_alpha(DlColor c, float alpha); /* multiplies alpha */
DlColor dl_mix(DlColor a, DlColor b, float t);
static inline DlRect dl_make_rect(float x, float y, float w, float h)
{
    DlRect r = {x, y, w, h};
    return r;
}

/* ---- Shapes ----
 * Return 0 when recorded or culled (zero size, fully clipped/outside the
 * canvas, fully transparent), -1 with errno ENOSPC (arena full) or EINVAL
 * (NULL list, negative size, non-finite or out-of-range values). Angles are
 * radians clockwise from 12 o'clock (arc) or clockwise rotation about the
 * rectangle centre (rotated rect, triangle). */
int dl_rect(DrawList *dl, DlRect r, DlColor fill);
int dl_rounded_rect(DrawList *dl, DlRect r, float radius, DlColor fill);
int dl_bordered_rect(DrawList *dl, DlRect r, float radius, DlColor fill, float border, DlColor border_color);
int dl_gradient(DrawList *dl, DlRect r, float radius, DlColor top, DlColor bottom);   /* vertical */
int dl_gradient_h(DrawList *dl, DlRect r, float radius, DlColor left, DlColor right); /* horizontal */
int dl_rotated_rect(DrawList *dl, DlRect r, float radius, float angle, DlColor fill);
int dl_chamfer_rect(DrawList *dl, DlRect r, float cut, DlColor fill, float border, DlColor border_color);
/* Soft rounded-rect falloff over +-softness around the edge (drop shadow). */
int dl_shadow(DrawList *dl, DlRect r, float radius, float softness, DlColor color);
/* Light spilling `spread` pixels out of a rounded rectangle. */
int dl_glow(DrawList *dl, DlRect r, float radius, float spread, DlColor color);
int dl_circle(DrawList *dl, float cx, float cy, float radius, DlColor fill);
int dl_ring(DrawList *dl, float cx, float cy, float radius, float thickness, DlColor color);
/* Ring sector; radius is the outer edge; round_caps 0 cuts the ends straight. */
int dl_arc(DrawList *dl, float cx, float cy, float radius, float thickness, float start, float sweep,
           DlColor color, int round_caps);
/* Segment with round caps (also: lines, pills drawn as one stroke). */
int dl_capsule(DrawList *dl, float x1, float y1, float x2, float y2, float thickness, DlColor color);
/* Isosceles triangle filling r pointing up; outline > 0 draws a stroke only;
 * angle turns it about the centre (pi/2 points right). */
int dl_triangle(DrawList *dl, DlRect r, DlColor fill, float outline, float angle);
int dl_star(DrawList *dl, float cx, float cy, float radius, DlColor fill, float outline);
/* uv is the texture rectangle in 0..1 (dl_make_rect(0,0,1,1) = whole image). */
int dl_image(DrawList *dl, uint32_t texture, DlRect r, DlRect uv, DlColor tint, float radius);
int dl_image_gradient(DrawList *dl, uint32_t texture, DlRect r, DlRect uv, DlColor top, DlColor bottom, float radius);

/* ---- Text (font_atlas.h) ----
 * Glyph quads land on whole pixels: the pen start and baseline are rounded.
 * Returns the number of glyphs missing from the face (drawn as '?'), -1 with
 * errno EINVAL/ENOSPC. *advance (optional) receives the pen advance in
 * untransformed pixels even when some glyphs were dropped. */
int dl_text(DrawList *dl, const struct FontAtlas *atlas, int role, const char *text, float x, float baseline,
            DlColor color, float *advance);
/* For untrusted text (game names): unsupported code points become '?', text
 * wider than max_width is cut and ends with an ellipsis. 0 or -1. */
int dl_text_fit(DrawList *dl, const struct FontAtlas *atlas, int role, const char *text, float x, float baseline,
                float max_width, DlColor color, float *advance);

/* Tests (docs/I18N.md, capture of texts): every text handed to dl_text / dl_text_fit, before it is cut, with cut = 1
 * when dl_text_fit shortened it. NULL turns it off (production never sets it). hold > 0 silences the nested draws of
 * a text already reported (ui_text_wrap reports the whole text once). UI thread only. */
typedef void (*DlTextCapture)(void *context, const char *text, int cut);
void dl_text_capture(DlTextCapture fn, void *context);
void dl_text_capture_hold(int delta);
void dl_text_capture_emit(const char *text, int cut);

/* ---- State ---- */
int dl_push_clip(DrawList *dl, DlRect r); /* intersected with the current clip */
void dl_pop_clip(DrawList *dl);
/* Scales about (origin_x, origin_y), then translates; composes with the
 * current transform (card zoom, slides). */
int dl_push_transform(DrawList *dl, float scale, float origin_x, float origin_y, float dx, float dy);
void dl_pop_transform(DrawList *dl);
int dl_push_opacity(DrawList *dl, float opacity); /* multiplies every alpha */
void dl_pop_opacity(DrawList *dl);

/* ---- Geometry helpers shared by the backends ---- */
/* Virtual-space bounds of everything an instance can touch (anti-aliasing,
 * softness and rotation included). -1 for a malformed instance. */
int dl_instance_bounds(const DlInstance *instance, float pixel, DlRect *out);
/* Region that differs between two recorded frames (same viewport):
 * 0 = identical (nothing to redraw), 1 = *out is the union of changed
 * instances in virtual pixels (whole-pixel aligned), 2 = redraw everything
 * (instance count/structure changed or a list overflowed). Changing image
 * pixels behind an unchanged texture id is not visible here: give a texture
 * a new id (or force a full redraw) when its content changes. */
int dl_damage(const DrawList *previous, const DrawList *current, DlRect *out);
/* Deterministic sin/cos (no libm: the native libc shim exports no math). */
void dl_sincos(float angle, float *sine, float *cosine);
#endif
