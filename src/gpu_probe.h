/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GPU_PROBE_H
#define PS5PCGL_GPU_PROBE_H
#include "draw_list.h"
#include "draw_vk.h"
#include <stdint.h>
/* GPU renderer probe (task 59, docs/GPU_RENDERER.md): brings up draw_vk in
 * the order of GPU_RENDERER.md section 2, shows an animated test scene through
 * RADV on VideoOut, measures start-up, frame times and memory, exercises the
 * "CPU raster, Vulkan present" fallback, and reports every step with
 * gpu.stage / gpu.failed (codes below; result = code, error = value).
 *
 * In the probe flavour (native_app.py --gpu-probe, PS5PCGL_GPU_PROBE=1)
 * this module provides video_show_screen(): the probe runs first and, when it
 * fails before the point of no return, the regular CPU screen
 * (video_show_screen_cpu, video_ps5.c compiled with a rename) takes over.
 * Without PS5PCGL_GPU the probe returns -1/ENOSYS. */

/* gpu.stage / gpu.failed result codes 1..17 are DRAW_VK_STAGE_* (error =
 * milliseconds on success, VkResult or -errno on failure); probe codes: */
enum {
    GPU_PROBE_START = 30,          /* error 0 */
    GPU_PROBE_ATLAS = 31,          /* error = atlas KiB */
    GPU_PROBE_INIT = 32,           /* error = draw_vk_init ms */
    GPU_PROBE_SELFTEST_MAX = 33,   /* error = max channel diff vs draw_cpu */
    GPU_PROBE_SELFTEST_MEAN = 34,  /* error = mean diff x1000 */
    GPU_PROBE_DISPLAY = 35,        /* error = attach ms (point of no return passed) */
    GPU_PROBE_FIRST_PRESENT = 36,  /* error = ms from probe start */
    GPU_PROBE_FRAMES = 37,         /* error = frames presented */
    GPU_PROBE_FRAME_P95 = 38,      /* error = us */
    GPU_PROBE_FRAME_MAX = 39,      /* error = us */
    GPU_PROBE_DIRECT_BEFORE = 40,  /* error = available direct memory MiB */
    GPU_PROBE_DIRECT_AFTER = 41,   /* error = MiB */
    GPU_PROBE_DRIVER_HEAP = 42,    /* error = RADV driver heap MiB */
    GPU_PROBE_DEVICE_MEMORY = 43,  /* error = KiB allocated by draw_vk */
    GPU_PROBE_CPU_FRAMES = 44,     /* error = CPU-raster frames presented */
    GPU_PROBE_CPU_FRAME_P95 = 45,  /* error = us (raster + upload + present) */
    GPU_PROBE_FALLBACK = 46,       /* error = stage that failed; CPU path follows */
    GPU_PROBE_DONE = 47,           /* error = 0 ok, 1 display lost after claim */
    GPU_PROBE_SWAPCHAIN_IMAGES = 48, /* error = image count */
    GPU_PROBE_TEXTURES = 49,       /* error = texture uploads */
    GPU_PROBE_CPU_RASTER_P95 = 50, /* us, clear + render only */
    GPU_PROBE_SCRATCH_FRAMES = 51,
    GPU_PROBE_SCRATCH_RASTER_P95 = 52,
    GPU_PROBE_SCRATCH_FRAME_P95 = 53,
    GPU_PROBE_SCRATCH_FRAME_MAX = 54
};

typedef struct {
    unsigned seconds;     /* GPU scene duration (0 = draw max_frames only) */
    unsigned max_frames;  /* 0 = unlimited within seconds */
    unsigned cpu_frames;  /* frames per raster pass, owned memory first, Vulkan staging second */
    DrawVkGetInstanceProcAddr get_instance_proc_addr; /* NULL on the console */
    int offscreen;        /* tests: no display */
    int skip_selftest;    /* tests with the fake driver only */
    const char *build;
} GpuProbeConfig;

typedef struct {
    int failed_stage, vk_result, display_claimed;
    uint32_t frames, cpu_frames, frame_p95_us, frame_max_us, cpu_frame_p95_us;
    uint32_t cpu_raster_p95_us, scratch_frames, scratch_raster_p95_us, scratch_frame_p95_us, scratch_frame_max_us;
    uint32_t init_ms, display_ms, first_present_ms, selftest_max_diff, selftest_mean_x1000;
    uint32_t direct_before_mib, direct_after_mib, driver_heap_mib, device_kib, swapchain_images;
} GpuProbeReport;

/* Records frame `frame` of the animated probe scene (clear colour excluded:
 * UI_COLOR_BACKGROUND). atlas may be NULL (no text). 0 or -1/errno. */
int gpu_probe_scene(DrawList *dl, const struct FontAtlas *atlas, unsigned frame, const char *build);
/* Image ids used by the scene and their pixels (RGBA8, generated). */
int gpu_probe_lookup(void *context, uint32_t texture, DlTexture *out);
/* 0: GPU frames shown; -1: failed before the point of no return (errno,
 * report->failed_stage), the caller may use the CPU renderer; 1: failed after
 * VideoOut was claimed (the regular CPU renderer cannot open VideoOut any
 * more). A GPU frame failure after the claim still runs the cpu_frames phase
 * (CPU raster, Vulkan present) and reports it (report->cpu_frames, code 44;
 * ui.renderer 2 when no GPU frame was shown) before returning 1. */
int gpu_probe_run(const GpuProbeConfig *config, GpuProbeReport *report);
#endif
