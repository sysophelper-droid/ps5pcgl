/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_DRAW_VK_H
#define PS5PCGL_DRAW_VK_H
#include "draw_cpu.h"
#include "draw_list.h"
#include <stddef.h>
#include <stdint.h>
/* Vulkan (RADV) backend of the draw list (docs/GPU_RENDERER.md).
 *
 * Draws the same DlInstance/DlRun stream as draw_cpu.c with the batch shader
 * of src/shaders (one instanced quad per primitive, straight alpha,
 * B8G8R8A8_UNORM target), uploads the font atlas once and caches image
 * textures by id (LRU, byte budget) using the same DrawCpuSources lookup as
 * the CPU backend.
 *
 * Life cycle and the point of no return (GPU_RENDERER.md section 2):
 *   draw_vk_init      instance, device, pipeline, atlas upload, offscreen
 *                     self-test compared with draw_cpu. Never touches the
 *                     display: on failure the caller keeps the CPU path and
 *                     may open VideoOut itself.
 *   draw_vk_attach_display  POINT OF NO RETURN. vkGetDisplayModePropertiesKHR
 *                     opens VideoOut inside RADV for the rest of the process
 *                     (draw_vk_display_claimed() becomes 1 even if a later
 *                     step fails); then 1920x1080@59.94 plane surface and a
 *                     FIFO B8G8R8A8_UNORM swapchain.
 *   draw_vk_frame     draws a list (into the acquired swapchain image or the
 *                     offscreen target), draw_vk_present shows it.
 *   draw_vk_frame_pixels  "CPU raster, Vulkan present": a frame rendered by
 *                     draw_cpu (renderer.c format) shown through the swapchain;
 *                     the fallback once the display belongs to RADV.
 *   draw_vk_shutdown  waits for the GPU and frees everything except the
 *                     VideoOut registration RADV keeps for the process.
 *
 * Only built with PS5PCGL_GPU=1 (native_app.py --gpu, host tests); every
 * other flavour gets stubs returning -1/ENOSYS and draws nothing. Not
 * thread-safe: one owner thread (the UI thread). Host-side bookkeeping uses
 * memory_budget; Vulkan/driver memory is outside that budget and reported by
 * draw_vk_stats. Return codes: 0 ok, -1 with errno (EINVAL bad argument,
 * ENOSYS backend not built, ENODEV no usable device/display, EIO Vulkan
 * error (last VkResult in stats), ENOMEM, EPERM display already claimed or
 * not attached, EAGAIN swapchain out of date). */

#define DRAW_VK_WIDTH 1920u
#define DRAW_VK_HEIGHT 1080u
#define DRAW_VK_FRAMES 2u                 /* frames in flight */
#define DRAW_VK_TEXTURE_LIMIT 1024u       /* cached image textures */
#define DRAW_VK_TEXTURE_BUDGET (64u << 20) /* GPU texture bytes when free direct memory is unknown */
/* Texture budget rule (item 60 step 5, draw_vk_texture_budget): 1/32 of the free direct memory
 * (RADV allocates from it), clamped to MIN..MAX and rounded down to 1 MiB. */
#define DRAW_VK_TEXTURE_BUDGET_MIN (32u << 20)
#define DRAW_VK_TEXTURE_BUDGET_MAX (96u << 20)
#define DRAW_VK_TEXTURE_BUDGET_SHARE 32u
/* Out of memory in the driver for a texture: the budget drops to half of the bytes the cached
 * textures hold (not below FLOOR, never above the old budget) and LRU textures not used by frames in
 * flight are freed down to it; the texture is retried once when something was freed, else skipped
 * (miss) and no new texture is created for OOM_BACKOFF frames (or until draw_vk_texture_forget frees
 * memory). Reported as ui.renderer 13 with error = -(new budget in MiB) (negative: ui_render's own
 * code 13 counts missing textures), only when that value differs from the last report. After
 * OOM_REGROW frames without an OOM the budget doubles, up to the budget at init. */
#define DRAW_VK_TEXTURE_BUDGET_FLOOR (8u << 20)
#define DRAW_VK_OOM_BACKOFF_FRAMES 30u  /* ~0.5 s at 60 fps */
#define DRAW_VK_OOM_REGROW_FRAMES 600u  /* ~10 s at 60 fps */
#define DRAW_VK_DIAG_TEXTURES 13 /* ui.renderer code (ui_render.h UI_RENDER_TEXTURES) */
#define DRAW_VK_UPLOAD_LIMIT (8u << 20)   /* staging bytes per frame (textures) */
#define DRAW_VK_SELFTEST_SIZE 128u        /* offscreen self-test target (pixels) */
#define DRAW_VK_SELFTEST_MAX_DIFF 16u     /* per channel vs draw_cpu */
#define DRAW_VK_SELFTEST_MEAN_DIFF_X1000 1000u /* mean |diff| * 1000 */

typedef void (*DrawVkVoidFunction)(void);
/* vkGetInstanceProcAddr-compatible entry (PFN_vkGetInstanceProcAddr). */
typedef DrawVkVoidFunction (*DrawVkGetInstanceProcAddr)(void *instance, const char *name);

typedef struct {
    /* NULL = the statically linked RADV (vk_icdGetInstanceProcAddr) on the
     * console; required elsewhere (tests: lavapipe loader or a fake). */
    DrawVkGetInstanceProcAddr get_instance_proc_addr;
    uint32_t max_instances;  /* per frame, 0 = DL_DEFAULT_INSTANCES, <= DL_INSTANCE_LIMIT */
    uint32_t width, height;  /* surface; 0 = 1920x1080 (the only display mode used) */
    uint64_t texture_budget; /* bytes; 0 = draw_vk_texture_budget(direct_free) */
    uint64_t direct_free;    /* free direct memory for the budget rule; 0 = query it (console GPU
                                build: sceKernelAvailableDirectMemorySize), elsewhere unknown.
                                Tests inject it here. */
    const struct FontAtlas *atlas; /* uploaded at init; NULL = glyphs skipped */
    int skip_selftest;       /* 1 only in tests that count calls */
    int offscreen;           /* 1: draw_vk_frame renders into an offscreen
                                target readable with draw_vk_readback */
} DrawVkConfig;

typedef struct {
    int display_claimed;        /* VideoOut opened by RADV in this process */
    int display_attached;       /* swapchain ready */
    int last_result;            /* last failing VkResult (0 none) */
    int failed_stage;           /* DRAW_VK_STAGE_* of the last failure */
    uint32_t frames, presents, cpu_frames, swapchain_images;
    uint32_t textures, texture_uploads, texture_evictions, texture_misses;
    int texture_upload_pending; /* a valid image was deferred by the last frame's staging cap */
    uint32_t dropped_instances; /* above max_instances */
    uint32_t selftest_max_diff, selftest_mean_diff_x1000;
    uint64_t texture_bytes, device_bytes; /* GPU memory allocated by draw_vk */
    uint64_t texture_budget;    /* in force (lowered by out-of-memory reactions) */
    uint64_t direct_free;       /* free direct memory seen at init (0 unknown) */
    uint32_t texture_oom;       /* driver out-of-memory reactions for textures */
    uint64_t last_acquire_us;   /* time vkAcquireNextImageKHR took in the last display frame (FIFO queue full: up to a vblank) */
    uint32_t refresh_mhz;       /* refresh rate of the chosen display mode (mHz, nearest to 59 940 within 1 Hz; 0 none) */
    uint64_t init_us, display_us, first_present_us;
} DrawVkStats;

/* Stage codes (diagnostics gpu.stage / gpu.failed `result`, docs/GPU_RENDERER.md). */
enum {
    DRAW_VK_STAGE_LOADER = 1,
    DRAW_VK_STAGE_INSTANCE = 2,
    DRAW_VK_STAGE_PHYSICAL = 3,
    DRAW_VK_STAGE_DEVICE = 4,
    DRAW_VK_STAGE_PIPELINE = 5,
    DRAW_VK_STAGE_RESOURCES = 6,
    DRAW_VK_STAGE_ATLAS = 7,
    DRAW_VK_STAGE_SELFTEST = 8,
    DRAW_VK_STAGE_DISPLAY = 9,   /* point of no return */
    DRAW_VK_STAGE_MODE = 10,
    DRAW_VK_STAGE_SURFACE = 11,
    DRAW_VK_STAGE_SWAPCHAIN = 12,
    DRAW_VK_STAGE_FRAME = 13,
    DRAW_VK_STAGE_PRESENT = 14,
    DRAW_VK_STAGE_TEXTURE = 15,
    DRAW_VK_STAGE_READBACK = 16,
    DRAW_VK_STAGE_CPU_FRAME = 17
};

typedef struct DrawVk DrawVk;

int draw_vk_init(DrawVk **out, const DrawVkConfig *config);
int draw_vk_attach_display(DrawVk *vk);
/* Draws dl over a clear colour (0xRRGGBB). sources resolves image ids (may be
 * NULL: images skipped). In display mode an image is acquired here and must
 * be shown with draw_vk_present before the next frame. */
int draw_vk_frame(DrawVk *vk, const DrawList *dl, const DrawCpuSources *sources, uint32_t clear_rgb);
int draw_vk_present(DrawVk *vk);
/* Borrow the current slot's idle texture staging for one 1080p CPU frame.
 * Call draw_vk_frame_pixels next. Neither retain nor free this pointer. */
uint32_t *draw_vk_raster_scratch(DrawVk *vk);
/* pixels: width x height uint32 in the draw_cpu/renderer.c format (bytes
 * R,G,B,A), stride in pixels; shown 1:1 (nearest) over the whole surface. */
int draw_vk_frame_pixels(DrawVk *vk, const uint32_t *pixels, uint32_t width, uint32_t height, uint32_t stride);
/* Offscreen mode: copies the last frame into pixels (draw_cpu format,
 * stride = width). */
int draw_vk_readback(DrawVk *vk, uint32_t *pixels, uint32_t width, uint32_t height);
/* Drops cached textures (all when texture == DL_TEXTURE_NONE). */
void draw_vk_texture_forget(DrawVk *vk, uint32_t texture);
void draw_vk_stats(const DrawVk *vk, DrawVkStats *out);
void draw_vk_shutdown(DrawVk *vk);
/* 1 once any DrawVk in this process passed the point of no return. */
int draw_vk_display_claimed(void);
/* Stage (DRAW_VK_STAGE_*) and VkResult of the most recent failure of any
 * call, also after draw_vk_init returned -1 (0 when none). */
void draw_vk_last_error(int *stage, int *vk_result);
/* 1 when this build contains the Vulkan backend. */
int draw_vk_available(void);

/* ---- helpers shared with tests (pure, no Vulkan) ---- */
/* Scissor of a run clip in target pixels with the draw_cpu pixel-centre rule,
 * intersected with the canvas and the target. 0 = empty. */
int draw_vk_scissor(const DlRect *clip, float scale, float offset_x, float offset_y, uint32_t width,
                    uint32_t height, int32_t *x, int32_t *y, uint32_t *w, uint32_t *h);
/* Texture budget for free direct memory (bytes, 0 = unknown -> DRAW_VK_TEXTURE_BUDGET). */
uint64_t draw_vk_texture_budget(uint64_t direct_free);
/* Max and mean (x1000) absolute channel difference of two draw_cpu buffers. */
void draw_vk_compare(const uint32_t *a, const uint32_t *b, size_t count, uint32_t *max_diff,
                     uint32_t *mean_x1000);
#endif
