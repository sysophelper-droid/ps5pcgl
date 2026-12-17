/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Render loop of the draw list on the CPU or GPU backend with timings | Pętla renderowania listy rysowania na backendzie CPU lub GPU z pomiarami */
#include "ui_render.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "ui_theme.h"
#include "ui_widgets.h"
#include <errno.h>
#include <string.h>
#include <time.h>

struct UiRender {
    FontAtlas *atlas;
    DrawList *lists[2];
    unsigned current;
    int backend;
    int recorded;          /* current list holds a frame */
    int previous_valid;    /* previous list matches the pixels in the CPU buffer */
    int borrowed_raster, scratch_reported;
    DrawVk *vk;
    int vk_failures;       /* consecutive */
    UiRenderStats stats;
    /* diagnostics */
    uint32_t reported_dropped, reported_invalid, reported_textures, reported_vk_errors;
    int reported_missing;
    uint64_t report_at, window_raster_us;
    uint32_t window_frames, window_rasters;
    /* codes 18/19 (GPU_RENDERER_60_PLAN step 1): 0.1 ms histograms, 8 000 B */
    uint32_t pace_bins[UI_RENDER_HIST_BINS], record_bins[UI_RENDER_HIST_BINS];
    uint32_t pace_count, record_count, window_instances, window_runs, window_misses, vk_misses_seen;
    uint64_t pace_max_us, last_shown_us;
    /* codes 24/25 (item 60): continuous intervals sum, late ones, queue waits; last GPU memory report */
    uint64_t pace_sum_us;
    uint32_t pace_late, window_queue_waits;
    int reported_gpu_memory;
    uint64_t acquire_us;   /* vkAcquireNextImageKHR time of the last GPU frame (draw_vk) */
    int texture_upload_pending;
    /* display the schedule assumes (ui_render_attach): vblank period, swapchain images; queue drain */
    uint32_t period_us, images, drain, skipped;   /* drain: slots still to skip; skipped: slots skipped before the next interval */
};

static uint64_t clock_us(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

UiRender *ui_render_create(const UiRenderConfig *config)
{
    UiRender *r = memory_calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->atlas = font_atlas_create();
    if (!r->atlas) {
        int error = errno;
        memory_free(r);
        errno = error ? error : ENOMEM;
        return NULL;
    }
    r->lists[0] = dl_create(0, 0);
    r->lists[1] = dl_create(0, 0);
    if (!r->lists[0] || !r->lists[1]) {
        int error = errno;
        dl_destroy(r->lists[0]);
        dl_destroy(r->lists[1]);
        font_atlas_destroy(r->atlas);
        memory_free(r);
        errno = error ? error : ENOMEM;
        return NULL;
    }
    r->backend = UI_BACKEND_CPU;
    int gpu = config && config->gpu;
    if (gpu && draw_vk_available()) {
        DrawVkConfig vc = {0};
        vc.get_instance_proc_addr = config->get_instance_proc_addr;
        vc.atlas = r->atlas;
        vc.offscreen = config->offscreen;
        vc.skip_selftest = config->skip_selftest;
        if (draw_vk_init(&r->vk, &vc)) {
            int stage = 0, result = 0;
            draw_vk_last_error(&stage, &result);
            r->vk = NULL;
            diag_emit(DIAG_UI_RENDERER, UI_RENDER_FALLBACK, stage);
        } else r->backend = UI_BACKEND_VULKAN;
    }
    /* Vulkan active is reported by ui_render_attach, a failed init above. */
    /* error 2: a Vulkan build where the "Renderer" setting chose the CPU (WP-J2) */
    if (!gpu) diag_emit(DIAG_UI_RENDERER, UI_RENDER_CPU, draw_vk_available() ? 2 : 0);
    else if (!draw_vk_available()) diag_emit(DIAG_UI_RENDERER, UI_RENDER_CPU, 1);
    return r;
}

void ui_render_destroy(UiRender *r)
{
    if (!r) return;
    if (r->vk) draw_vk_shutdown(r->vk);
    dl_destroy(r->lists[0]);
    dl_destroy(r->lists[1]);
    font_atlas_destroy(r->atlas);
    memset(r, 0, sizeof(*r));
    memory_free(r);
}

int ui_render_backend(const UiRender *r) { return r ? r->backend : UI_BACKEND_CPU; }
const FontAtlas *ui_render_atlas(const UiRender *r) { return r ? r->atlas : NULL; }

int ui_render_attach(UiRender *r)
{
    if (!r || !r->vk || r->backend != UI_BACKEND_VULKAN) return -1;
    if (!draw_vk_attach_display(r->vk)) {
        DrawVkStats vs;
        draw_vk_stats(r->vk, &vs);
        r->period_us = ui_render_period_us(vs.refresh_mhz); r->images = vs.swapchain_images;
        diag_emit(DIAG_UI_RENDERER, UI_RENDER_GPU, 0);
        diag_emit(DIAG_UI_RENDERER, UI_RENDER_DISPLAY, ui_render_pack_display(vs.refresh_mhz, vs.swapchain_images));
        return 0;
    }
    int stage = 0, result = 0, error = errno;
    draw_vk_last_error(&stage, &result);
    if (draw_vk_display_claimed()) {
        /* VideoOut belongs to RADV now; the swapchain is gone, nothing can be
         * shown any more in this process. Report and let the caller stop. */
        diag_emit(DIAG_GPU_FAILED, stage ? stage : DRAW_VK_STAGE_DISPLAY, result ? result : -error);
        r->backend = UI_BACKEND_VULKAN_CPU;
        errno = error ? error : EIO;
        return 0;
    }
    draw_vk_shutdown(r->vk);
    r->vk = NULL;
    r->backend = UI_BACKEND_CPU;
    diag_emit(DIAG_UI_RENDERER, UI_RENDER_FALLBACK, stage ? stage : DRAW_VK_STAGE_DISPLAY);
    return -1;
}

DrawList *ui_render_begin(UiRender *r)
{
    if (!r) return NULL;
    if (r->recorded) {
        r->current ^= 1u;
        r->recorded = 0;
    }
    DrawList *dl = r->lists[r->current];
    dl_reset(dl);
    r->recorded = 1;
    return dl;
}

void ui_render_invalidate(UiRender *r)
{
    if (!r) return;
    r->previous_valid = 0;
    ++r->stats.legacy_frames;
}

static void account_cpu(UiRender *r, const DrawCpuStats *st)
{
    r->stats.last_cpu = *st;
}

uint32_t *ui_render_raster_scratch(UiRender *r)
{
    if (!r || !r->vk) { errno = ENOMEM; return NULL; }
    uint32_t *pixels = draw_vk_raster_scratch(r->vk);
    if (pixels && !r->scratch_reported) {
        diag_emit(DIAG_UI_RENDERER, UI_RENDER_SCRATCH, 0);
        r->scratch_reported = 1;
    }
    r->borrowed_raster = pixels != NULL;
    return pixels;
}

int ui_render_cpu(UiRender *r, uint32_t *pixels, uint32_t width, uint32_t height, const DrawCpuSources *sources)
{
    if (!r || !pixels || !r->recorded) { errno = EINVAL; return -1; }
    DrawList *cur = r->lists[r->current], *prev = r->lists[r->current ^ 1u];
    DrawCpuTarget target;
    if (draw_cpu_target(&target, pixels, width, height, 0)) return -1;
    DlRect damage = {0, 0, DL_VIRTUAL_WIDTH, DL_VIRTUAL_HEIGHT};
    /* The emergency pixels rotate with the slots. Also redraw in full on recovery. */
    if (r->borrowed_raster) r->previous_valid = 0;
    int kind = r->previous_valid ? dl_damage(prev, cur, &damage) : 2;
    uint64_t t0 = clock_us();
    DrawCpuStats st;
    memset(&st, 0, sizeof(st));
    r->stats.last_kind = kind;
    ++r->stats.frames;
    if (kind == 0) {
        ++r->stats.skipped_frames;
        r->previous_valid = 1;
        return 1;
    }
    const DlRect *limit = kind == 1 ? &damage : NULL;
    if (draw_cpu_clear(&target, UI_COLOR_BACKGROUND, limit) || draw_cpu_render(cur, &target, sources, limit, &st)) {
        r->previous_valid = 0;
        return -1;
    }
    uint64_t spent = clock_us() - t0;
    r->stats.raster_us_total += spent;
    r->stats.last_raster_us = spent;
    r->window_raster_us += spent;
    ++r->window_rasters;
    if (kind == 1) { ++r->stats.partial_frames; r->stats.last_damage = damage; }
    else { ++r->stats.full_frames; r->stats.last_damage = (DlRect){0, 0, DL_VIRTUAL_WIDTH, DL_VIRTUAL_HEIGHT}; }
    account_cpu(r, &st);
    r->window_misses += st.missing_textures;
    r->previous_valid = !r->borrowed_raster;
    return 0;
}

int ui_render_present(UiRender *r, const uint32_t *pixels, const DrawCpuSources *sources)
{
    if (!r || !r->vk || r->backend == UI_BACKEND_CPU) { errno = EINVAL; return -1; }
    int rc;
    r->texture_upload_pending = 0;
    if (!pixels && r->backend == UI_BACKEND_VULKAN && r->recorded) {
        DrawVkStats vs;
        rc = draw_vk_frame(r->vk, r->lists[r->current], sources, UI_COLOR_BACKGROUND);
        if (!rc) { draw_vk_stats(r->vk, &vs); r->acquire_us = vs.last_acquire_us; }
        if (!rc) rc = draw_vk_present(r->vk);
        if (!rc) { ++r->stats.vk_frames; r->vk_failures = 0; r->texture_upload_pending = vs.texture_upload_pending; return 0; }
        /* EAGAIN = swapchain out of date: draw_vk never recreates it, so a
         * run of them counts like a failed GPU frame (no endless retries). */
        if (errno == EAGAIN && ++r->vk_failures < (int)UI_RENDER_VK_ERROR_LIMIT) return 1;
        /* GPU frame failed after the point of no return: keep the display
         * with CPU raster + Vulkan present from now on (own failure count). */
        r->vk_failures = 0;
        int stage = 0, result = 0;
        draw_vk_last_error(&stage, &result);
        ++r->stats.vk_errors;
        r->backend = UI_BACKEND_VULKAN_CPU;
        r->previous_valid = 0;
        diag_emit(DIAG_UI_RENDERER, UI_RENDER_GPU_PIXELS, stage ? stage : DRAW_VK_STAGE_FRAME);
        errno = EAGAIN;
        return 1; /* the caller rasterises on the CPU and presents pixels */
    }
    if (!pixels) { errno = EINVAL; return -1; }
    r->borrowed_raster = 0;
    rc = draw_vk_frame_pixels(r->vk, pixels, DRAW_VK_WIDTH, DRAW_VK_HEIGHT, 0);
    if (!rc) rc = draw_vk_present(r->vk);
    if (!rc) { ++r->stats.vk_pixel_frames; r->vk_failures = 0; return 0; }
    if (errno == EAGAIN && r->vk_failures < (int)UI_RENDER_VK_ERROR_LIMIT) { ++r->vk_failures; return 1; }
    ++r->stats.vk_errors;
    if (++r->vk_failures >= (int)UI_RENDER_VK_ERROR_LIMIT) { errno = EIO; return -1; }
    return 1;
}

void ui_render_stats(const UiRender *r, UiRenderStats *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (r) *out = r->stats;
}

static int paced_backend(const UiRender *r) { return r && r->backend == UI_BACKEND_VULKAN; }
static uint32_t period_of(const UiRender *r) { return r && r->period_us ? r->period_us : UI_RENDER_VK_PERIOD_US; }
uint32_t ui_render_period_us(uint32_t mhz) { return mhz < 30000u || mhz > 240000u ? UI_RENDER_VK_PERIOD_US : (uint32_t)((1000000000ull + mhz / 2u) / mhz); }
uint32_t ui_render_drain_slots(uint32_t images) { return images > 3u ? images - 2u : 1u; }
uint32_t ui_render_frame_gap_us(const UiRender *r, const UiRenderLoop *l, int dirty)
{
    if (!paced_backend(r)) return UI_RENDER_CPU_FRAME_MS * 1000u;
    if (l && l->retries) {
        uint32_t ms = UI_RENDER_RETRY_MS;
        for (unsigned i = 1; i < l->retries && ms < UI_RENDER_RETRY_MAX_MS; ++i) ms *= 2u;
        return (ms < UI_RENDER_RETRY_MAX_MS ? ms : UI_RENDER_RETRY_MAX_MS) * 1000u;
    }
    return dirty || (l && (l->animating & UI_ANIMATING_MOTION)) ? period_of(r) : UI_RENDER_CPU_FRAME_MS * 1000u;
}
static int frame_wanted(const UiRenderLoop *l, int dirty) { return dirty || (l && (l->animating || l->retries)); }
/* Start time of the next frame: the motion schedule (VULKAN, continuous) or the gap after the last frame. */
static int64_t frame_due_at(const UiRender *r, const UiRenderLoop *l, int dirty)
{
    if (paced_backend(r) && !l->retries && l->due_us && (dirty || (l->animating & UI_ANIMATING_MOTION))) return l->due_us;
    return l->last_draw_us + (int64_t)ui_render_frame_gap_us(r, l, dirty);
}
int ui_render_frame_due(const UiRender *r, const UiRenderLoop *l, int dirty, int64_t now_us)
{
    dirty |= paced_backend(r) && r->texture_upload_pending;
    if (!frame_wanted(l, dirty)) return 0;
    return !l || now_us >= frame_due_at(r, l, dirty);
}
uint32_t ui_render_frame_wait_us(const UiRender *r, const UiRenderLoop *l, int dirty, int64_t now_us)
{
    dirty |= paced_backend(r) && r->texture_upload_pending;
    if (!frame_wanted(l, dirty) || !l) return UI_RENDER_POLL_US;
    int64_t left = frame_due_at(r, l, dirty) - now_us;
    if (left <= 0) return 0;
    return left < (int64_t)UI_RENDER_POLL_US ? (uint32_t)left : UI_RENDER_POLL_US;
}
void ui_render_frame_done(UiRender *r, UiRenderLoop *l, int64_t start_us, int animating, int retry, uint64_t shown_us,
                          uint64_t record_us)
{
    if (!l) return;
    /* code 18/19: a skipped (retried) present showed nothing new */
    if (r && !retry) ui_render_frame_shown(r, shown_us, record_us, l->continuous);
    (void)shown_us; (void)record_us;
    if (paced_backend(r) && !retry && (animating & UI_ANIMATING_MOTION)) {
        /* motion schedule: on time -> the next vblank slot; late by a period or first frame -> re-anchor */
        int64_t period = (int64_t)period_of(r);
        int64_t slot = l->due_us && start_us - l->due_us < period ? l->due_us : start_us;
        int64_t next = slot + period;
        /* acquire waited for a vblank: images - 1 frames queued, the display is behind the schedule;
         * skip one slot in this and the next drain_slots - 1 frames: the queue drains to one frame */
        if (l->due_us && r->acquire_us >= UI_RENDER_QUEUE_WAIT_US) {
            r->drain = ui_render_drain_slots(r->images);
            ++r->stats.queue_waits; ++r->window_queue_waits;
        }
        r->skipped = 0;
        if (r->drain) { --r->drain; next += period; r->skipped = 1; }
        l->due_us = next;
    } else { l->due_us = 0; if (r) r->drain = r->skipped = 0; }
    l->continuous = animating || retry;
    l->animating = animating;
    l->retries = retry ? l->retries + 1u : 0u;
    l->last_draw_us = start_us;
}

static uint32_t clamp_u32(uint64_t v, uint32_t limit) { return v > limit ? limit : (uint32_t)v; }
static void hist_add(uint32_t *bins, uint64_t us) { uint32_t *b = &bins[clamp_u32(us / 100u, UI_RENDER_HIST_BINS - 1u)]; if (*b != UINT32_MAX) ++*b; }
uint32_t ui_render_hist_percentile(const uint32_t *bins, uint32_t count, uint32_t per_mille)
{
    if (!bins || !count) return 0;
    if (per_mille > 1000u) per_mille = 1000u;
    uint64_t target = ((uint64_t)count * per_mille + 999u) / 1000u, total = 0;
    if (!target) target = 1;
    /* upper edge of the bin: never better than measured */
    for (uint32_t i = 0; i < UI_RENDER_HIST_BINS; ++i) { total += bins[i]; if (total >= target) return i + 1u; }
    return UI_RENDER_HIST_BINS;
}
int ui_render_pack_pace(uint32_t p50_d, uint32_t p95_d, uint32_t max_ms)
{
    return (int)(clamp_u32(p50_d, 999) * 1000000u + clamp_u32(p95_d, 999) * 1000u + clamp_u32(max_ms, 999));
}
int ui_render_pack_rate(uint32_t intervals, uint64_t sum_us, uint32_t late, uint32_t waits)
{
    uint64_t rate = sum_us ? ((uint64_t)intervals * 100000000u + sum_us / 2u) / sum_us : 0; /* frames/s x 100 */
    return (int)(clamp_u32(rate, 9999) * 100000u + clamp_u32(late, 999) * 100u + clamp_u32(waits, 99));
}
static uint32_t mib_u32(uint64_t bytes) { return bytes > (999ull << 20) ? 999u : (uint32_t)((bytes + (1u << 20) - 1u) >> 20); } /* rounded up */
int ui_render_pack_gpu_memory(uint64_t budget, uint64_t textures, uint64_t device)
{
    return (int)(mib_u32(budget) * 1000000u + mib_u32(textures) * 1000u + mib_u32(device));
}
int ui_render_pack_display(uint32_t refresh_mhz, uint32_t images)
{
    return (int)(clamp_u32(((uint64_t)refresh_mhz + 5u) / 10u, 99999) * 100u + clamp_u32(images, 99));
}
int ui_render_pack_work(uint32_t record_p95_d, uint32_t instances, uint32_t runs, uint32_t misses)
{
    return (int)(clamp_u32(record_p95_d, 99) * 10000000u + clamp_u32(((uint64_t)instances + 9u) / 10u, 999) * 10000u +
                 clamp_u32(runs, 999) * 10u + clamp_u32(misses, 9));
}

#if DRAW_VK_TEST
void ui_render_test_acquire_us(UiRender *r, uint64_t us) { if (r) r->acquire_us = us; }
void ui_render_test_display(UiRender *r, uint32_t images, uint32_t refresh_mhz) { if (r) { r->images = images; r->period_us = ui_render_period_us(refresh_mhz); } }
#endif
void ui_render_frame_shown(UiRender *r, uint64_t shown_us, uint64_t record_us, int continuous)
{
    if (!r) return;
    ++r->stats.shown_frames;
    r->stats.last_record_us = record_us;
    hist_add(r->record_bins, record_us); ++r->record_count;
    if (continuous && r->last_shown_us && shown_us >= r->last_shown_us) {
        uint64_t gap = shown_us - r->last_shown_us;
        hist_add(r->pace_bins, gap); ++r->pace_count; ++r->stats.paced_intervals;
        /* a slot skipped on purpose (queue drain) is not a vblank without a new frame */
        r->pace_sum_us += gap; if (gap > UI_RENDER_LATE_US + (uint64_t)r->skipped * period_of(r)) ++r->pace_late;
        if (gap > r->pace_max_us) r->pace_max_us = gap;
        r->stats.last_interval_us = gap;
    }
    r->last_shown_us = shown_us;
}

static void report_window(UiRender *r)
{
    if (r->vk) {
        DrawVkStats vs;
        draw_vk_stats(r->vk, &vs);
        r->window_misses += vs.texture_misses - r->vk_misses_seen;
        r->vk_misses_seen = vs.texture_misses;
        int memory = ui_render_pack_gpu_memory(vs.texture_budget, vs.texture_bytes, vs.device_bytes);
        if (memory != r->reported_gpu_memory) { r->reported_gpu_memory = memory; diag_emit(DIAG_UI_RENDERER, UI_RENDER_GPU_MEMORY, memory); }
    }
    if (r->pace_count) {
        diag_emit(DIAG_UI_RENDERER, UI_RENDER_PACE, ui_render_pack_pace(ui_render_hist_percentile(r->pace_bins, r->pace_count, 500),
                  ui_render_hist_percentile(r->pace_bins, r->pace_count, 950), (uint32_t)((r->pace_max_us + 999u) / 1000u)));
        diag_emit(DIAG_UI_RENDERER, UI_RENDER_RATE, ui_render_pack_rate(r->pace_count, r->pace_sum_us, r->pace_late, r->window_queue_waits));
    }
    diag_emit(DIAG_UI_RENDERER, UI_RENDER_WORK, ui_render_pack_work(ui_render_hist_percentile(r->record_bins, r->record_count, 950),
              r->window_instances, r->window_runs, r->window_misses));
    memset(r->pace_bins, 0, sizeof(r->pace_bins)); memset(r->record_bins, 0, sizeof(r->record_bins));
    r->pace_count = r->record_count = r->window_instances = r->window_runs = r->window_misses = 0; r->pace_max_us = 0;
    r->pace_sum_us = 0; r->pace_late = r->window_queue_waits = 0;
}

void ui_render_report(UiRender *r, int missing, uint64_t now_us)
{
    if (!r) return;
    DlStats ds;
    dl_stats(r->lists[r->current], &ds);
    uint32_t invalid = ds.invalid + r->stats.last_cpu.invalid;
    ++r->window_frames;
    if (ds.instances > r->window_instances) r->window_instances = ds.instances;
    if (ds.runs > r->window_runs) r->window_runs = ds.runs;
    if (ds.dropped != r->reported_dropped) { r->reported_dropped = ds.dropped; if (ds.dropped) diag_emit(DIAG_UI_RENDERER, UI_RENDER_DROPPED, (int)ds.dropped); }
    if (invalid != r->reported_invalid) { r->reported_invalid = invalid; if (invalid) diag_emit(DIAG_UI_RENDERER, UI_RENDER_INVALID, (int)invalid); }
    if (r->stats.last_cpu.missing_textures != r->reported_textures) {
        r->reported_textures = r->stats.last_cpu.missing_textures;
        if (r->reported_textures) diag_emit(DIAG_UI_RENDERER, UI_RENDER_TEXTURES, (int)r->reported_textures);
    }
    if (missing != r->reported_missing) { r->reported_missing = missing; if (missing > 0) diag_emit(DIAG_UI_RENDERER, UI_RENDER_GLYPHS, missing); }
    if (r->stats.vk_errors != r->reported_vk_errors) { r->reported_vk_errors = r->stats.vk_errors; diag_emit(DIAG_UI_RENDERER, UI_RENDER_VK_ERRORS, (int)r->stats.vk_errors); }
    if (!r->report_at) r->report_at = now_us;
    if (now_us - r->report_at >= UI_RENDER_REPORT_US) {
        if (r->window_rasters) diag_emit(DIAG_UI_RENDERER, UI_RENDER_RASTER_US, (int)(r->window_raster_us / r->window_rasters));
        diag_emit(DIAG_UI_RENDERER, UI_RENDER_FRAMES, (int)r->window_frames);
        report_window(r);
        r->window_raster_us = 0; r->window_rasters = r->window_frames = 0; r->report_at = now_us;
    }
}
