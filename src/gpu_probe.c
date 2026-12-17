/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): GPU renderer probe: animated test scene through RADV with timings | Sonda renderera GPU: animowana scena testowa przez RADV z pomiarami czasu */
/* GPU renderer probe (task 59); see gpu_probe.h and docs/GPU_RENDERER.md. */
#include "gpu_probe.h"
#include "i18n.h"
#include "diagnostics.h"
#include "draw_cpu.h"
#include "font_atlas.h"
#include "memory_budget.h"
#include "ui_theme.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define PROBE_COVER_ID 0x50000001u
#define PROBE_BADGE_ID 0x50000002u
#define PROBE_COVER_W 120u
#define PROBE_COVER_H 180u
#define PROBE_BUCKET_US 100u
#define PROBE_BUCKETS 10000u /* 0..1 s including slow reads from staging memory */

/* ---- scene (every build: also rendered by draw_cpu in host tests) ---- */

static uint32_t cover_pixels[PROBE_COVER_W * PROBE_COVER_H];
static uint32_t badge_pixels[16 * 16];
static int textures_ready;

static void make_textures(void)
{
    if (textures_ready)
        return;
    for (uint32_t y = 0; y < PROBE_COVER_H; ++y)
        for (uint32_t x = 0; x < PROBE_COVER_W; ++x) {
            uint32_t r = 40u + (x * 180u) / PROBE_COVER_W, g = 60u + (y * 150u) / PROBE_COVER_H;
            uint32_t b = ((x / 12u + y / 12u) & 1u) ? 200u : 120u;
            cover_pixels[y * PROBE_COVER_W + x] = r | (g << 8) | (b << 16) | 0xff000000u;
        }
    for (uint32_t y = 0; y < 16u; ++y)
        for (uint32_t x = 0; x < 16u; ++x) {
            uint32_t inside = (x - 8u) * (x - 8u) + (y - 8u) * (y - 8u) < 49u;
            badge_pixels[y * 16u + x] = inside ? 0xff6fd29au : 0x00000000u;
        }
    textures_ready = 1;
}

int gpu_probe_lookup(void *context, uint32_t texture, DlTexture *out)
{
    (void)context;
    if (!out)
        return -1;
    make_textures();
    if (texture == PROBE_COVER_ID) {
        *out = (DlTexture){cover_pixels, PROBE_COVER_W, PROBE_COVER_H, PROBE_COVER_W * 4u, DL_TEXTURE_RGBA8};
        return 0;
    }
    if (texture == PROBE_BADGE_ID) {
        *out = (DlTexture){badge_pixels, 16, 16, 64, DL_TEXTURE_RGBA8};
        return 0;
    }
    return -1;
}

int gpu_probe_scene(DrawList *dl, const struct FontAtlas *atlas, unsigned frame, const char *build)
{
    if (!dl) {
        errno = EINVAL;
        return -1;
    }
    float t = (float)(frame % 3600u) / 60.0f, s, c;
    dl_sincos(t * 1.7f, &s, &c);
    DlColor text = dl_rgb(UI_COLOR_TEXT), muted = dl_rgb(UI_COLOR_MUTED), accent = dl_rgb(UI_COLOR_ACCENT);
    dl_gradient(dl, dl_make_rect(0, 0, DL_VIRTUAL_WIDTH, DL_VIRTUAL_HEIGHT), 0, dl_rgb(UI_COLOR_BACKGROUND_TOP),
                dl_rgb(UI_COLOR_BACKGROUND_BOTTOM));
    dl_rect(dl, dl_make_rect(UI_MARGIN_X, UI_MARGIN_TOP, 72, 8), accent);
    if (atlas) {
        float heading = (float)font_atlas_ascent(FONT_ROLE_HEADING), body = (float)font_atlas_ascent(FONT_ROLE_BODY);
        dl_text(dl, atlas, FONT_ROLE_HEADING, i18n_text(I18N_MOD_GPU_PROBE_TITLE), UI_MARGIN_X, UI_TITLE_Y + heading, text, NULL);
        dl_text(dl, atlas, FONT_ROLE_BODY, i18n_text(I18N_MOD_GPU_PROBE_SUBTITLE), UI_MARGIN_X + 4,
                UI_TITLE_Y + heading + 24 + body, muted, NULL);
        char line[96];
        I18N_FORMAT(line, sizeof(line), I18N_MOD_GPU_PROBE_FRAME, I18N_ARG_UINT("frame", frame), I18N_ARG_STR("build", build && *build ? build : "-"));
        dl_text_fit(dl, atlas, FONT_ROLE_SMALL, line, UI_MARGIN_X + 4, UI_HINT_BAR_Y + 30, 900, muted, NULL);
    }
    /* Three cards; the middle one zooms like a focused tile. */
    for (int i = 0; i < 3; ++i) {
        float x = 120.0f + (float)i * 330.0f, y = 430.0f;
        DlRect card = dl_make_rect(x, y, 300, 360);
        int focused = i == 1;
        if (focused)
            dl_push_transform(dl, 1.0f + 0.04f * (0.5f + 0.5f * s), x + 150.0f, y + 180.0f, 0, 0);
        dl_shadow(dl, dl_make_rect(x, y + UI_SHADOW_OFFSET_Y, 300, 360), UI_RADIUS_LARGE, UI_SHADOW_SOFTNESS,
                  dl_rgba(UI_COLOR_SHADOW, UI_ALPHA_SHADOW));
        dl_bordered_rect(dl, card, UI_RADIUS_LARGE, dl_rgb(focused ? UI_COLOR_SELECTED : UI_COLOR_PANEL),
                         focused ? UI_FOCUS_RING : 0, accent);
        if (focused)
            dl_image(dl, PROBE_COVER_ID, dl_make_rect(x + 60, y + 40, 180, 270), dl_make_rect(0, 0, 1, 1),
                     dl_rgb(0xffffffu), UI_RADIUS_COVER);
        else
            dl_gradient_h(dl, dl_make_rect(x + 30, y + 300, 240, 24), 12, dl_rgb(UI_COLOR_ACCENT),
                          dl_rgb(UI_COLOR_SUCCESS));
        if (focused)
            dl_pop_transform(dl);
    }
    /* Spinner, PS-style marks and a progress bar. */
    dl_ring(dl, 1300, 520, 70, 6, dl_rgba(UI_COLOR_DIVIDER, 1.0f));
    dl_arc(dl, 1300, 520, 70, 10, t * 4.0f, 1.8f, accent, 1);
    dl_circle(dl, 1500, 470, 34, dl_rgb(UI_COLOR_ICON_DISC));
    dl_capsule(dl, 1486, 456, 1514, 484, 6, dl_rgb(UI_PAD_CROSS));
    dl_capsule(dl, 1486, 484, 1514, 456, 6, dl_rgb(UI_PAD_CROSS));
    dl_circle(dl, 1600, 470, 34, dl_rgb(UI_COLOR_ICON_DISC));
    dl_ring(dl, 1600, 470, 18, 6, dl_rgb(UI_PAD_CIRCLE));
    dl_circle(dl, 1500, 570, 34, dl_rgb(UI_COLOR_ICON_DISC));
    dl_triangle(dl, dl_make_rect(1482, 552, 36, 32), dl_rgb(UI_PAD_TRIANGLE), 5, 0);
    dl_circle(dl, 1600, 570, 34, dl_rgb(UI_COLOR_ICON_DISC));
    dl_bordered_rect(dl, dl_make_rect(1584, 554, 32, 32), 3, dl_rgba(0, 0.0f), 5, dl_rgb(UI_PAD_SQUARE));
    dl_star(dl, 1720, 520, 40, dl_rgb(UI_COLOR_WARNING), 0);
    dl_rotated_rect(dl, dl_make_rect(1180, 680, 120, 40), 10, t, dl_rgba(UI_COLOR_DANGER, 0.85f));
    dl_chamfer_rect(dl, dl_make_rect(1340, 680, 160, 48), 12, dl_rgb(UI_COLOR_PANEL), 2, accent);
    dl_image(dl, PROBE_BADGE_ID, dl_make_rect(1540, 680, 48, 48), dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffffu), 0);
    float progress = 0.5f + 0.5f * c;
    dl_rounded_rect(dl, dl_make_rect(1180, 780, 600, 20), 10, dl_rgb(UI_COLOR_OVERLAY));
    dl_rounded_rect(dl, dl_make_rect(1180, 780, 20 + 580 * progress, 20), 10, accent);
    dl_push_clip(dl, dl_make_rect(1180, 830, 600, 60));
    dl_push_opacity(dl, 0.6f);
    dl_glow(dl, dl_make_rect(1180 + 500 * progress, 840, 100, 40), 20, UI_GLOW_SPREAD,
            dl_rgba(UI_COLOR_ACCENT, UI_ALPHA_GLOW));
    dl_pop_opacity(dl);
    dl_pop_clip(dl);
    DlStats stats;
    dl_stats(dl, &stats);
    if (stats.dropped || stats.invalid || stats.stack_errors || stats.depth) {
        errno = stats.dropped ? ENOSPC : EINVAL;
        return -1;
    }
    return 0;
}

#if defined(PS5PCGL_GPU) && PS5PCGL_GPU

#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#include <stddef.h>
int sceSystemServiceHideSplashScreen(void);
int64_t sceKernelGetDirectMemorySize(void);
int sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t alignment, int64_t *start_out,
                                       size_t *size_out);
/* PS5_Mesa radv_ps5_winsys_public.h; weak so a different archive still links. */
void radv_ps5_winsys_heap_usage(uint64_t *pool_bytes, uint64_t *available_bytes, uint64_t *driver_bytes)
    __attribute__((weak));

static uint32_t direct_mib(void)
{
    int64_t pool = sceKernelGetDirectMemorySize(), start = -1;
    size_t available = 0;
    if (pool <= 0 || sceKernelAvailableDirectMemorySize(0, pool, 0x10000, &start, &available))
        return 0;
    return (uint32_t)(available >> 20);
}

static uint32_t driver_mib(void)
{
    uint64_t pool = 0, available = 0, driver = 0;
    if (!radv_ps5_winsys_heap_usage)
        return 0;
    radv_ps5_winsys_heap_usage(&pool, &available, &driver);
    return (uint32_t)(driver >> 20);
}

static void hide_splash(void) { (void)sceSystemServiceHideSplashScreen(); }
#else
static uint32_t direct_mib(void) { return 0; }
static uint32_t driver_mib(void) { return 0; }
static void hide_splash(void) {}
#endif

static uint64_t probe_now_us(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static int clamp_int(uint64_t v) { return v > 1000000000u ? 1000000000 : (int)v; }

typedef struct {
    uint32_t buckets[PROBE_BUCKETS];
    uint32_t count, max;
} Histogram;

static void histogram_add(Histogram *h, uint64_t us)
{
    uint64_t bucket = us / PROBE_BUCKET_US;
    ++h->buckets[bucket >= PROBE_BUCKETS ? PROBE_BUCKETS - 1u : bucket];
    ++h->count;
    if (us > h->max)
        h->max = us > 0xffffffffu ? 0xffffffffu : (uint32_t)us;
}

static uint32_t histogram_p95(const Histogram *h)
{
    if (!h->count)
        return 0;
    uint64_t need = ((uint64_t)h->count * 95u + 99u) / 100u, seen = 0;
    for (uint32_t i = 0; i < PROBE_BUCKETS; ++i) {
        seen += h->buckets[i];
        if (seen >= need)
            return (i + 1u) * PROBE_BUCKET_US;
    }
    return h->max;
}

static void stage(int code, uint64_t value) { diag_emit(DIAG_GPU_STAGE, code, clamp_int(value)); }

static int probe_failed(GpuProbeReport *r, int fallback_stage)
{
    int stage_code = 0, result = 0;
    draw_vk_last_error(&stage_code, &result);
    r->failed_stage = stage_code ? stage_code : fallback_stage;
    r->vk_result = result;
    diag_emit(DIAG_GPU_FAILED, r->failed_stage, result ? result : -errno);
    return -1;
}

int gpu_probe_run(const GpuProbeConfig *config, GpuProbeReport *report)
{
    GpuProbeReport local;
    GpuProbeReport *r = report ? report : &local;
    memset(r, 0, sizeof(*r));
    if (!config || config->seconds > 600u) {
        errno = EINVAL;
        return -1;
    }
    uint64_t start = probe_now_us();
    stage(GPU_PROBE_START, 0);
    r->direct_before_mib = direct_mib();
    stage(GPU_PROBE_DIRECT_BEFORE, r->direct_before_mib);
    int rc = -1, error = 0;
    DrawVk *vk = NULL;
    uint32_t *cpu = NULL;
    Histogram *frames = memory_calloc(2, sizeof(Histogram));
    DrawList *dl = dl_create(0, 0);
    FontAtlas *atlas = font_atlas_create();
    if (!frames || !dl || !atlas) {
        error = errno ? errno : ENOMEM;
        r->failed_stage = GPU_PROBE_ATLAS;
        diag_emit(DIAG_GPU_FAILED, GPU_PROBE_ATLAS, -error);
        goto done;
    }
    stage(GPU_PROBE_ATLAS, font_atlas_bytes(atlas) / 1024u);
    DrawVkConfig vc = {.get_instance_proc_addr = config->get_instance_proc_addr,
                       .atlas = atlas,
                       .skip_selftest = config->skip_selftest,
                       .offscreen = config->offscreen};
    if (draw_vk_init(&vk, &vc)) {
        error = errno;
        probe_failed(r, DRAW_VK_STAGE_LOADER);
        goto done;
    }
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    r->init_ms = (uint32_t)(st.init_us / 1000u);
    r->selftest_max_diff = st.selftest_max_diff;
    r->selftest_mean_x1000 = st.selftest_mean_diff_x1000;
    stage(GPU_PROBE_INIT, r->init_ms);
    stage(GPU_PROBE_SELFTEST_MAX, r->selftest_max_diff);
    stage(GPU_PROBE_SELFTEST_MEAN, r->selftest_mean_x1000);
    if (!config->offscreen) {
        int attached = draw_vk_attach_display(vk);
        r->display_claimed = draw_vk_display_claimed();
        if (attached) {
            error = errno;
            probe_failed(r, DRAW_VK_STAGE_DISPLAY);
            goto done;
        }
        draw_vk_stats(vk, &st);
        r->display_ms = (uint32_t)(st.display_us / 1000u);
        r->swapchain_images = st.swapchain_images;
        stage(GPU_PROBE_DISPLAY, r->display_ms);
        stage(GPU_PROBE_SWAPCHAIN_IMAGES, r->swapchain_images);
    }
    DrawCpuSources sources = {atlas, gpu_probe_lookup, NULL};
    uint64_t scene_start = probe_now_us(), limit = (uint64_t)config->seconds * 1000000u;
    int gpu_failed = 0;
    for (unsigned n = 0;; ++n) {
        uint64_t t0 = probe_now_us();
        if (config->max_frames && n >= config->max_frames)
            break;
        if (config->seconds ? t0 - scene_start >= limit : !config->max_frames)
            break;
        dl_reset(dl);
        if (gpu_probe_scene(dl, atlas, n, config->build) || draw_vk_frame(vk, dl, &sources, UI_COLOR_BACKGROUND) ||
            draw_vk_present(vk)) {
            /* Keep going with the CPU-raster/Vulkan-present phase below: it
             * is the fallback the UI would use in exactly this situation. */
            error = errno;
            probe_failed(r, DRAW_VK_STAGE_FRAME);
            gpu_failed = 1;
            break;
        }
        uint64_t t1 = probe_now_us();
        if (!r->frames) {
            hide_splash();
            r->first_present_ms = (uint32_t)((t1 - start) / 1000u);
            stage(GPU_PROBE_FIRST_PRESENT, r->first_present_ms);
            diag_emit(DIAG_UI_RENDERER, 1, 0);
        }
        histogram_add(&frames[0], t1 - t0);
        ++r->frames;
    }
    r->frame_p95_us = histogram_p95(&frames[0]);
    r->frame_max_us = frames[0].max;
    stage(GPU_PROBE_FRAMES, r->frames);
    stage(GPU_PROBE_FRAME_P95, r->frame_p95_us);
    stage(GPU_PROBE_FRAME_MAX, r->frame_max_us);
    /* O15: replay the same scene twice. Only the probe borrows staging deliberately.
     * Include the slot wait in the whole frame, never in the CPU raster measurement. */
    for (unsigned scratch = 0; config->cpu_frames && scratch < 2; ++scratch) {
        memset(frames, 0, 2 * sizeof(*frames));
        if (!scratch) {
            cpu = memory_alloc((size_t)DRAW_VK_WIDTH * DRAW_VK_HEIGHT * sizeof(uint32_t));
            if (!cpu) {
                error = errno ? errno : ENOMEM;
                r->failed_stage = DRAW_VK_STAGE_CPU_FRAME;
                diag_emit(DIAG_GPU_FAILED, DRAW_VK_STAGE_CPU_FRAME, -error);
                goto done;
            }
        }
        for (unsigned n = 0; n < config->cpu_frames; ++n) {
            uint64_t t0 = probe_now_us();
            dl_reset(dl);
            DrawCpuTarget target;
            uint32_t *pixels = scratch ? draw_vk_raster_scratch(vk) : cpu;
            if (!pixels || draw_cpu_target(&target, pixels, DRAW_VK_WIDTH, DRAW_VK_HEIGHT, 0) ||
                gpu_probe_scene(dl, atlas, r->frames + n, config->build)) {
                error = errno;
                probe_failed(r, DRAW_VK_STAGE_CPU_FRAME);
                goto done;
            }
            uint64_t raster = probe_now_us();
            if (draw_cpu_clear(&target, UI_COLOR_BACKGROUND, NULL) || draw_cpu_render(dl, &target, &sources, NULL, NULL)) {
                error = errno;
                probe_failed(r, DRAW_VK_STAGE_CPU_FRAME);
                goto done;
            }
            histogram_add(&frames[0], probe_now_us() - raster);
            if (draw_vk_frame_pixels(vk, pixels, DRAW_VK_WIDTH, DRAW_VK_HEIGHT, 0) || draw_vk_present(vk)) {
                error = errno;
                probe_failed(r, DRAW_VK_STAGE_CPU_FRAME);
                goto done;
            }
            uint64_t t1 = probe_now_us();
            if (!r->frames && !r->cpu_frames) {
                hide_splash();
                r->first_present_ms = (uint32_t)((t1 - start) / 1000u);
                stage(GPU_PROBE_FIRST_PRESENT, r->first_present_ms);
                diag_emit(DIAG_UI_RENDERER, 2, r->failed_stage);
            }
            histogram_add(&frames[1], t1 - t0);
            if (scratch) ++r->scratch_frames;
            else ++r->cpu_frames;
        }
        if (!scratch) {
            memory_free(cpu);
            cpu = NULL;
            r->cpu_raster_p95_us = histogram_p95(&frames[0]);
            r->cpu_frame_p95_us = histogram_p95(&frames[1]);
            stage(GPU_PROBE_CPU_FRAMES, r->cpu_frames);
            stage(GPU_PROBE_CPU_FRAME_P95, r->cpu_frame_p95_us);
            stage(GPU_PROBE_CPU_RASTER_P95, r->cpu_raster_p95_us);
        } else {
            r->scratch_raster_p95_us = histogram_p95(&frames[0]);
            r->scratch_frame_p95_us = histogram_p95(&frames[1]);
            r->scratch_frame_max_us = frames[1].max;
            stage(GPU_PROBE_SCRATCH_FRAMES, r->scratch_frames);
            stage(GPU_PROBE_SCRATCH_RASTER_P95, r->scratch_raster_p95_us);
            stage(GPU_PROBE_SCRATCH_FRAME_P95, r->scratch_frame_p95_us);
            stage(GPU_PROBE_SCRATCH_FRAME_MAX, r->scratch_frame_max_us);
        }
    }
    draw_vk_stats(vk, &st);
    r->device_kib = (uint32_t)(st.device_bytes / 1024u);
    r->driver_heap_mib = driver_mib();
    stage(GPU_PROBE_DEVICE_MEMORY, r->device_kib);
    stage(GPU_PROBE_TEXTURES, st.texture_uploads);
    stage(GPU_PROBE_DRIVER_HEAP, r->driver_heap_mib);
    rc = gpu_failed ? -1 : 0;
done:
    if (vk && !r->display_claimed)
        r->display_claimed = draw_vk_display_claimed();
    draw_vk_shutdown(vk);
    r->direct_after_mib = direct_mib();
    stage(GPU_PROBE_DIRECT_AFTER, r->direct_after_mib);
    memory_free(cpu);
    memory_free(frames);
    dl_destroy(dl);
    font_atlas_destroy(atlas);
    if (rc && draw_vk_display_claimed()) {
        r->display_claimed = 1;
        rc = 1; /* nothing can be shown any more in this process */
    }
    stage(GPU_PROBE_DONE, rc == 0 ? 0u : 1u);
    if (rc < 0)
        errno = error ? error : EIO;
    return rc;
}

#else

int gpu_probe_run(const GpuProbeConfig *config, GpuProbeReport *report)
{
    (void)config;
    if (report)
        memset(report, 0, sizeof(*report));
    errno = ENOSYS;
    return -1;
}
#endif

#if defined(PS5PCGL_GPU_PROBE) && PS5PCGL_GPU_PROBE && defined(PS5PCGL_GPU) && PS5PCGL_GPU
#include "video_ps5.h"
/* video_ps5.c is compiled with -Dvideo_show_screen=video_show_screen_cpu in
 * the probe flavour (scripts/native_app.py --gpu-probe). */
int video_show_screen_cpu(unsigned seconds, const char *build, int interactive);

int video_show_screen(unsigned seconds, const char *build, int interactive)
{
    GpuProbeConfig config = {.seconds = seconds >= 5u && seconds <= 60u ? seconds : 20u,
                             .cpu_frames = 120,
                             .build = build};
    GpuProbeReport report;
    int rc = gpu_probe_run(&config, &report);
    if (rc < 0) {
        diag_emit(DIAG_GPU_STAGE, GPU_PROBE_FALLBACK, report.failed_stage);
        diag_emit(DIAG_UI_RENDERER, 0, report.failed_stage);
        return video_show_screen_cpu(seconds, build, interactive);
    }
    return rc == 0 ? 0 : 1;
}
#endif
