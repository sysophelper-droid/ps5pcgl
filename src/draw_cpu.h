/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_DRAW_CPU_H
#define PS5PCGL_DRAW_CPU_H
#include "draw_list.h"
#include <stdint.h>
/* CPU backend of the draw list: rasterises signed-distance shapes, glyphs and
 * images into a linear 32-bit buffer in the format of renderer.c
 * (ABGR8888 little endian = bytes R,G,B,A). The distance functions are ported
 * from PS5_VKHomebrewUI src/gfx/vk/shaders/batch.frag (Copyright (C) 2026
 * BlackBearReloaded, Copyright (C) 2026 Mihawk, GPL-3.0-or-later,
 * https://github.com/mihawk-99/PS5_VKHomebrewUI rev 2188642afbcc8d84d36149124f3d9e39dc1b1a05)
 * so the Vulkan backend running that shader produces matching frames.
 *
 * Blending: straight alpha, out.rgb = src.rgb*a + dst.rgb*(1-a),
 * out.a = a + dst.a*(1-a), in UNORM space (Vulkan: B8G8R8A8_UNORM swapchain,
 * SRC_ALPHA/ONE_MINUS_SRC_ALPHA, ONE/ONE_MINUS_SRC_ALPHA); the CPU uses an
 * 8-bit weight round(a*256) with rounding, within one level of the GPU.
 * Pixels are shaded when their centre lies inside the instance quad (the GPU
 * rasterisation rule). Images and glyphs are sampled bilinearly with
 * clamp-to-edge. The renderer allocates nothing and is deterministic: the
 * same list gives the same bytes on the arm64 host and the x86-64 console. */
#define DRAW_CPU_SIZE_LIMIT 8192u    /* target width/height */
#define DRAW_CPU_TEXTURE_LIMIT 16384u /* texture width/height */

enum {
    DL_TEXTURE_RGBA8 = 0,  /* bytes R,G,B,A, straight alpha */
    DL_TEXTURE_XRGB32 = 1, /* uint32 0x00RRGGBB, opaque (CoverView.pixels) */
    DL_TEXTURE_R8 = 2      /* one coverage byte (alpha-only image) */
};
typedef struct {
    const void *pixels;
    uint32_t width, height;
    uint32_t stride; /* bytes per row */
    int format;
} DlTexture;
/* Resolves an image texture id; 0 on success. Called once per run. */
typedef int (*DrawCpuTextureLookup)(void *context, uint32_t texture, DlTexture *out);
typedef struct {
    const struct FontAtlas *atlas; /* glyph instances; NULL skips them */
    DrawCpuTextureLookup lookup;   /* image instances; NULL skips them */
    void *context;
} DrawCpuSources;
typedef struct {
    uint32_t *pixels;
    uint32_t width, height, stride; /* stride in pixels */
    float scale, offset_x, offset_y; /* surface = virtual * scale + offset */
} DrawCpuTarget;
typedef struct {
    uint32_t drawn;            /* instances that touched at least one pixel */
    uint32_t culled;           /* outside the target, clip or damage */
    uint32_t missing_textures; /* image/glyph instances without pixels */
    uint32_t invalid;          /* malformed instances (non-finite, bad shape) */
    uint64_t pixels;           /* pixels written or blended */
} DrawCpuStats;

/* Fits the 1920x1080 virtual canvas into width x height (letterboxed, centred).
 * stride 0 = width. -1 with errno EINVAL for NULL/zero/oversized. */
int draw_cpu_target(DrawCpuTarget *target, uint32_t *pixels, uint32_t width, uint32_t height, uint32_t stride);
/* Fills the whole target (damage NULL) or the damaged virtual rectangle with
 * an opaque 0xRRGGBB colour. */
int draw_cpu_clear(const DrawCpuTarget *target, uint32_t rgb, const DlRect *damage);
/* Draws the list in order over the existing pixels. damage (virtual pixels,
 * e.g. from dl_damage) limits writes to that rectangle; NULL = whole target.
 * 0 on success, -1 with errno EINVAL for invalid arguments. Malformed
 * instances and missing textures are skipped and counted, never fatal. */
int draw_cpu_render(const DrawList *dl, const DrawCpuTarget *target, const DrawCpuSources *sources,
                    const DlRect *damage, DrawCpuStats *stats);
/* Packs 0xRRGGBB + alpha byte into the target pixel format. */
static inline uint32_t draw_cpu_pixel(uint32_t rgb, uint32_t alpha)
{
    return ((alpha & 255u) << 24) | ((rgb & 255u) << 16) | (rgb & 0xff00u) | ((rgb >> 16) & 255u);
}
#endif
