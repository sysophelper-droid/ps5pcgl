/* SPDX-License-Identifier: GPL-3.0-or-later
 * ui_render backend selection against the fake Vulkan driver
 * (tests/draw_vk_fake.c), built with -DPS5PCGL_GPU=1 (tests/test_ui_render.py).
 *   ui_render_harness <scenario>   exit 0 = pass; JSON with the ui.renderer events */
#include "draw_vk_fake.h"
#include "memory_budget.h"
#include "renderer.h"
#include "ui_render.h"
#include "ui_theme.h"
#include "ui_widgets.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "check failed line %d: %s (errno %d)\n", __LINE__, #cond, errno); exit(1); } } while (0)
void draw_vk_test_reset(void);

#define EVENT_MAX 8192
static int events[EVENT_MAX][2], event_count;
void diag_emit(int event, int result, int error)
{
    (void)event;
    if (event_count < EVENT_MAX) { events[event_count][0] = result; events[event_count][1] = error; }
    ++event_count;
}
static int has_event(int result) { for (int i = 0; i < event_count && i < EVENT_MAX; ++i) if (events[i][0] == result) return 1; return 0; }
static int event_error(int result) { for (int i = 0; i < event_count && i < EVENT_MAX; ++i) if (events[i][0] == result) return events[i][1]; return -999; }
static int event_last(int result) { for (int i = (event_count < EVENT_MAX ? event_count : EVENT_MAX) - 1; i >= 0; --i) if (events[i][0] == result) return events[i][1]; return -999; }
static int event_times(int result) { int n = 0; for (int i = 0; i < event_count && i < EVENT_MAX; ++i) n += events[i][0] == result; return n; }
static uint32_t pixels[1920 * 1080];
static DrawVkGetInstanceProcAddr gipa(void) { return (DrawVkGetInstanceProcAddr)fake_get_instance_proc_addr; }
static void record(UiRender *r, uint32_t color)
{
    DrawList *dl = ui_render_begin(r);
    CHECK(dl);
    CHECK(!dl_rect(dl, dl_make_rect(0, 0, 1920, 1080), dl_rgb(UI_COLOR_BACKGROUND)));
    CHECK(!dl_rounded_rect(dl, dl_make_rect(100, 100, 400, 300), 20, dl_rgb(color)));
}

static void scenario_cpu(void)
{
    UiRender *r = ui_render_create(&(UiRenderConfig){0});
    CHECK(r && ui_render_backend(r) == UI_BACKEND_CPU && has_event(UI_RENDER_CPU) &&
          event_error(UI_RENDER_CPU) == (draw_vk_available() ? 2 : 0)); /* 2: Vulkan built in, CPU chosen */
    CHECK(ui_render_attach(r) == -1);
    record(r, 0x7eccef);
    CHECK(ui_render_cpu(r, pixels, 1920, 1080, NULL) == 0);
    record(r, 0x7eccef);
    CHECK(ui_render_cpu(r, pixels, 1920, 1080, NULL) == 1); /* identical frame */
    record(r, 0xef7a7a);
    CHECK(ui_render_cpu(r, pixels, 1920, 1080, NULL) == 0);
    UiRenderStats st;
    ui_render_stats(r, &st);
    CHECK(st.full_frames == 1 && st.partial_frames == 1 && st.skipped_frames == 1 && st.last_kind == 1);
    CHECK(st.last_damage.x <= 100 && st.last_damage.w >= 400 && st.last_damage.w < 1920);
    ui_render_invalidate(r);
    record(r, 0xef7a7a);
    CHECK(ui_render_cpu(r, pixels, 1920, 1080, NULL) == 0);
    ui_render_stats(r, &st);
    CHECK(st.full_frames == 2 && st.legacy_frames == 1);
    CHECK(ui_render_present(r, pixels, NULL) == -1 && errno == EINVAL);
    for (int i = 0; i < 3; ++i) ui_render_report(r, 2, 1000000u + (uint64_t)i * 3000000u);
    CHECK(has_event(UI_RENDER_GLYPHS) && has_event(UI_RENDER_FRAMES));
    ui_render_destroy(r);
}
static void scenario_gpu_unavailable(void)
{
    fake_reset();
    fake.no_device = 1;
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_backend(r) == UI_BACKEND_CPU && has_event(UI_RENDER_FALLBACK) &&
          event_error(UI_RENDER_FALLBACK) == DRAW_VK_STAGE_PHYSICAL && !fake.videoout_opened);
    CHECK(fake_live_total() == 0);
    ui_render_destroy(r);
}
static void scenario_gpu_display(void)
{
    fake_reset();
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_backend(r) == UI_BACKEND_VULKAN && !fake.videoout_opened);
    CHECK(ui_render_attach(r) == 0 && fake.videoout_opened && has_event(UI_RENDER_GPU));
    for (int i = 0; i < 5; ++i) {
        record(r, 0x7eccef);
        CHECK(ui_render_present(r, NULL, NULL) == 0);
    }
    CHECK(fake.presents == 5);
    /* legacy frame through the same swapchain */
    memset(pixels, 0x40, sizeof(pixels));
    CHECK(ui_render_present(r, pixels, NULL) == 0 && fake.presents == 6);
    /* GPU frame failure after the point of no return: CPU raster + Vulkan present */
    record(r, 0xef7a7a);
    fake.fail_at = fake.calls + 1;
    int rc = ui_render_present(r, NULL, NULL);
    CHECK(rc == 1 && ui_render_backend(r) == UI_BACKEND_VULKAN_CPU && has_event(UI_RENDER_GPU_PIXELS));
    fake.fail_at = 0;
    CHECK(ui_render_cpu(r, pixels, 1920, 1080, NULL) == 0);
    CHECK(ui_render_present(r, pixels, NULL) == 0);
    UiRenderStats st;
    ui_render_stats(r, &st);
    CHECK(st.vk_frames == 5 && st.vk_pixel_frames == 2 && st.vk_errors == 1);
    ui_render_report(r, 0, 1);
    CHECK(has_event(UI_RENDER_VK_ERRORS));
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);
    /* code 26: the display mode and swapchain the schedule assumes (59.94 Hz, 3 images of the fake driver) */
    CHECK(event_times(UI_RENDER_DISPLAY) == 1 && event_error(UI_RENDER_DISPLAY) == 599400 + (int)FAKE_SWAPCHAIN_IMAGES);
    UiRenderLoop p = {.last_draw_us = 100000};
    /* a 60.000 Hz mode (within the 1 Hz draw_vk accepts): the schedule period follows it */
    draw_vk_test_reset();
    fake_reset();
    fake.mode_1080_hz = 60000u;
    r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_attach(r) == 0 && ui_render_backend(r) == UI_BACKEND_VULKAN && fake.chosen_mode == 3);
    CHECK(event_last(UI_RENDER_DISPLAY) == 600000 + (int)FAKE_SWAPCHAIN_IMAGES && ui_render_frame_gap_us(r, &p, 1) == 16667u &&
          !ui_render_frame_due(r, &p, 1, 116666) && ui_render_frame_due(r, &p, 1, 116667));
    ui_render_destroy(r);
    /* a mode outside 59.94 +- 1 Hz is refused as before (the 119.88 Hz mode is not taken either) */
    draw_vk_test_reset();
    fake_reset();
    fake.mode_1080_hz = 61000u;
    r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_attach(r) == 0 && ui_render_backend(r) == UI_BACKEND_VULKAN_CPU && event_times(UI_RENDER_DISPLAY) == 2);
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);
    draw_vk_test_reset();
    fake_reset();
}
static void scenario_attach_refused(void)
{
    fake_reset();
    fake.no_display = 1;
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    if (r && ui_render_backend(r) == UI_BACKEND_VULKAN) {
        CHECK(ui_render_attach(r) == -1 && ui_render_backend(r) == UI_BACKEND_CPU && has_event(UI_RENDER_FALLBACK));
        CHECK(!draw_vk_display_claimed());
    } else CHECK(r && ui_render_backend(r) == UI_BACKEND_CPU && has_event(UI_RENDER_FALLBACK));
    record(r, 0x7eccef);
    CHECK(ui_render_cpu(r, pixels, 1920, 1080, NULL) == 0);
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);
}
static void scenario_display_lost(void)
{
    fake_reset();
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && !ui_render_attach(r));
    /* Every following present fails: after UI_RENDER_VK_ERROR_LIMIT tries the display counts as lost. */
    int rc = 1;
    unsigned tries = 0;
    memset(pixels, 0, sizeof(pixels));
    while (rc == 1 && tries < 20) { fake.fail_at = fake.calls + 1; rc = ui_render_present(r, pixels, NULL); ++tries; }
    CHECK(rc == -1 && tries <= UI_RENDER_VK_ERROR_LIMIT + 1);
    fake.fail_at = 0;
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);
}
static void scenario_claim_lost(void)
{
    /* No 1080p mode: VideoOut is claimed by RADV, but no swapchain exists. The
     * app cannot open VideoOut any more: presents fail and the loop stops. */
    fake_reset();
    fake.no_1080 = 1;
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_backend(r) == UI_BACKEND_VULKAN);
    CHECK(ui_render_attach(r) == 0 && draw_vk_display_claimed() && ui_render_backend(r) == UI_BACKEND_VULKAN_CPU);
    int rc = 1;
    unsigned tries = 0;
    while (rc == 1 && tries < 20) { rc = ui_render_present(r, pixels, NULL); ++tries; }
    CHECK(rc == -1);
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);
}
static void scenario_oom(void)
{
    MemoryStats base;
    memory_stats(&base);
    unsigned failures = 0, successes = 0;
    for (size_t left = 0; left <= 4u * 1024u * 1024u; left += 128u * 1024u) {
        void *pressure = memory_alloc(APP_MEMORY_LIMIT - (size_t)base.current - left - 4096u);
        CHECK(pressure);
        errno = 0;
        UiRender *r = ui_render_create(&(UiRenderConfig){0});
        if (!r) { CHECK(errno == ENOMEM); ++failures; }
        else { ++successes; record(r, 0x7eccef); ui_render_destroy(r); }
        memory_free(pressure);
        MemoryStats now;
        memory_stats(&now);
        CHECK(now.current == base.current);
    }
    CHECK(failures && successes);
}

static int full_size_cover(void *context, uint32_t id, DlTexture *out)
{
    (void)context; (void)id;
    *out = (DlTexture){pixels, UI_WIDTH, UI_HEIGHT, UI_WIDTH * 4u, DL_TEXTURE_RGBA8};
    return 0;
}

static void scenario_raster_buffer(void)
{
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && !ui_render_attach(r));
    uint32_t *linear = NULL;
    MemoryStats before, gpu, cpu, reused;
    memory_stats(&before);
    for (unsigned i = 0; i < 2; ++i) {
        DrawList *dl = ui_render_begin(r);
        DlRect dst = dl_make_rect(10, 10, 100, 100), uv = dl_make_rect(0, 0, 1, 1);
        CHECK(dl && !dl_image(dl, 1, dst, uv, dl_rgb(0xffffff), 0) && !dl_image(dl, 2, dst, uv, dl_rgb(0xffffff), 0));
        CHECK(!ui_render_present(r, NULL, &(DrawCpuSources){NULL, full_size_cover, NULL}));
        UiRenderLoop pace = {.last_draw_us = 100000};
        CHECK(ui_render_frame_due(r, &pace, 0, 200000) == !i);
        CHECK(ui_render_frame_wait_us(r, &pace, 0, 200000) == (i ? UI_RENDER_POLL_US : 0));
    }
    memory_stats(&gpu);
    CHECK(!linear && gpu.current == before.current);

    record(r, 0xef7a7a);
    fake.fail_at = fake.calls + 1;
    CHECK(ui_render_present(r, NULL, NULL) == 1 && ui_render_backend(r) == UI_BACKEND_VULKAN_CPU);
    memory_set_flexible_limit(memory_flexible_current());
    CHECK(ui_raster_buffer_ensure(&linear) == -1 && errno == ENOMEM && !linear);
    for (unsigned i = 0; i < 5; ++i) {
        if (i) record(r, 0xef7a7a);
        uint32_t *scratch = ui_render_raster_scratch(r);
        CHECK(scratch && !ui_render_cpu(r, scratch, UI_WIDTH, UI_HEIGHT, NULL));
        CHECK(!ui_render_present(r, scratch, NULL));
    }
    record(r, 0xef7a7a);
    memory_stats(&cpu);
    CHECK(cpu.current == gpu.current);
    memory_set_flexible_limit(0);
    CHECK(!ui_raster_buffer_ensure(&linear));
    memory_stats(&cpu);
    uint32_t *first = linear;
    CHECK(!ui_raster_buffer_ensure(&linear) && linear == first);
    memory_stats(&reused);
    CHECK(reused.current == cpu.current && cpu.allocations == gpu.allocations + 1u);
    CHECK(!ui_render_cpu(r, linear, UI_WIDTH, UI_HEIGHT, NULL) && !ui_render_present(r, linear, NULL));
    printf("{\"gpu_raster_bytes\":%llu,\"fallback_raster_bytes\":%llu}\n",
           (unsigned long long)(gpu.current - before.current), (unsigned long long)(cpu.current - gpu.current));
    ui_render_destroy(r);
    memory_free(linear);
    CHECK(fake_live_total() == 0);
}

/* Frame loop of video_ps5.c (GPU_RENDERER_60_PLAN step 2, item 60) on a virtual microsecond
 * clock. The decisions are the ones video_ps5.c calls (ui_render_frame_due / _wait_us / _done);
 * only the polling around them is copied. VULKAN: a FIFO display model with `images` swapchain
 * images (default 3; draw_vk: max(minImageCount, 3), up to 5 allowed by the fake driver, the PS5
 * count is recorded by ui.renderer 26 / gpu_probe 48): the list is recorded, then acquire blocks while all
 * images but the shown one are queued (until the next vblank), the present queues the frame,
 * every vblank (period `vblank`, default 59.94 Hz) shows the oldest queued one. The fence waits
 * for the GPU only (not the flip), so nothing else limits the frames queued ahead: queue depth,
 * latency (vblank that shows a frame - start of the frame) and vblanks without a new frame are
 * what this model checks. jitter: extra 0..jitter us of recording per frame (deterministic LCG).
 * It is a model of the decision, not evidence of the PS5 rate (codes 18/24 on PS5).
 * CPU / VULKAN_CPU: raster + flip cost 20 ms. bypass = draw whenever a frame is wanted (gap 0,
 * the variant reviewed 2026-10-29): negative control of the model. */
#define VBLANK_US 16683u
#define SWAP_IMAGES 3u
#define SWAP_IMAGES_MAX 8u
typedef struct {
    uint64_t now, last_shown, min_interval, max_interval, max_poll_gap, last_poll, next_vblank, queue[SWAP_IMAGES_MAX];
    uint64_t latency_max, latency_sum, vblank; unsigned presents, polls, queued, max_queued, displayed, bypass, starved, jitter, seed;
    unsigned images;   /* swapchain images (0: SWAP_IMAGES) */
    int counting;   /* a frame was displayed before: an empty vblank in motion counts as starved */
    UiRenderLoop pace;
} Loop;
static void display_advance(Loop *l)
{
    uint64_t period = l->vblank ? l->vblank : VBLANK_US;
    if (!l->next_vblank) l->next_vblank = (l->now / period + 1u) * period;
    while (l->next_vblank <= l->now) {
        if (l->queued) {
            uint64_t lat = l->next_vblank - l->queue[0];
            if (lat > l->latency_max) l->latency_max = lat;
            l->latency_sum += lat; ++l->displayed; l->counting = 1;
            memmove(l->queue, l->queue + 1, (l->queued - 1u) * sizeof(l->queue[0])); --l->queued;
        } else if (l->counting && (l->pace.animating & UI_ANIMATING_MOTION)) ++l->starved;
        l->next_vblank += period;
    }
}
/* animate: UI_ANIMATING_* bits of frames drawn before animate_until */
static void loop_run(UiRender *r, Loop *l, uint64_t until, uint64_t animate_until, int gpu, int animate)
{
    while (l->now < until) {
        if (gpu) display_advance(l);
        if (l->last_poll && l->now - l->last_poll > l->max_poll_gap) l->max_poll_gap = l->now - l->last_poll;
        l->last_poll = l->now; ++l->polls;
        int animating = l->now < animate_until ? animate : 0;   /* res.animating of a frame drawn now */
        int64_t now_us = (int64_t)l->now;
        /* dirty: the input that starts an animation; afterwards only the animation of the
         * previous frame asks for the next one (pace.animating) */
        int dirty = animating && !l->pace.animating;
        int due = l->bypass ? dirty || l->pace.animating || l->pace.retries : ui_render_frame_due(r, &l->pace, dirty, now_us);
        if (!due) { uint32_t w = ui_render_frame_wait_us(r, &l->pace, dirty, now_us); CHECK(w <= UI_RENDER_POLL_US); l->now += w ? w : 1u; continue; }
        uint64_t start = l->now, record_us = 300u;
        if (l->jitter) { l->seed = l->seed * 1103515245u + 12345u; record_us += (l->seed >> 8) % l->jitter; }
        if (gpu && ui_render_backend(r) == UI_BACKEND_VULKAN) {
            record(r, 0x7eccef + (uint32_t)(l->now & 0xff));
            l->now += record_us;
            display_advance(l);
            uint64_t acquire = l->now;
            unsigned images = l->images ? l->images : SWAP_IMAGES;
            CHECK(images >= 2u && images <= SWAP_IMAGES_MAX);
            if (l->queued >= images - 1u) { l->now = l->next_vblank; display_advance(l); } /* acquire blocks */
            CHECK(ui_render_present(r, NULL, NULL) == 0);
            ui_render_test_acquire_us(r, l->now - acquire);   /* draw_vk times the acquire on the real clock */
            CHECK(l->queued < images - 1u);
            l->queue[l->queued++] = start;
            if (l->queued > l->max_queued) l->max_queued = l->queued;
            l->now += 500u; /* submit + present */
        } else {
            record(r, 0x7eccef + (uint32_t)(l->now & 0xff));
            l->now += record_us;
            CHECK(ui_render_cpu(r, pixels, 1920, 1080, NULL) >= 0);
            if (ui_render_backend(r) == UI_BACKEND_VULKAN_CPU) CHECK(ui_render_present(r, pixels, NULL) == 0);
            l->now += 20000u;
        }
        ui_render_frame_done(r, &l->pace, (int64_t)start, animating, 0, l->now, record_us);
        ui_render_report(r, 0, l->now);
        if (l->last_shown) {
            uint64_t gap = l->now - l->last_shown;
            if (!l->min_interval || gap < l->min_interval) l->min_interval = gap;
            if (animating && gap > l->max_interval) l->max_interval = gap;
        }
        l->last_shown = l->now; ++l->presents;
    }
}
static void loop_print(const char *name, const Loop *l)
{
    fprintf(stderr, "%s: %u presents, intervals %llu..%llu us, poll gap <= %llu us, queue <= %u, latency max %llu mean %llu us, "
            "%u vblanks without a new frame\n", name, l->presents, (unsigned long long)l->min_interval, (unsigned long long)l->max_interval,
            (unsigned long long)l->max_poll_gap, l->max_queued, (unsigned long long)l->latency_max,
            (unsigned long long)(l->displayed ? l->latency_sum / l->displayed : 0), l->starved);
}
/* VULKAN motion for `seconds` on a display of period vblank with `images` swapchain images, the
 * schedule told the mode refresh rate refresh_mhz (0: the 59.94 Hz mode of the fake driver);
 * fresh renderer; *rate = the last code 24 of the run (-999 none). */
static Loop vk_display(uint64_t vblank, unsigned images, uint32_t refresh_mhz, unsigned jitter, unsigned seconds, UiRenderStats *st,
                       int *rate)
{
    draw_vk_test_reset();
    fake_reset();
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_attach(r) == 0 && ui_render_backend(r) == UI_BACKEND_VULKAN);
    ui_render_test_display(r, images, refresh_mhz ? refresh_mhz : 59940u);
    Loop l = {.now = 1000000u, .vblank = vblank, .jitter = jitter, .seed = 7u, .images = images};
    l.pace.last_draw_us = 0;
    int before = event_count;
    loop_run(r, &l, 1000000u + seconds * 1000000ull, 1000000u + seconds * 1000000ull, 1, UI_ANIMATING_MOTION);
    if (rate) { *rate = -999; for (int i = before; i < event_count && i < EVENT_MAX; ++i) if (events[i][0] == UI_RENDER_RATE) *rate = events[i][1]; }
    ui_render_stats(r, st);
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);
    return l;
}
static Loop vk_motion(uint64_t vblank, unsigned jitter, unsigned seconds, UiRenderStats *st)
{
    return vk_display(vblank, SWAP_IMAGES, 0, jitter, seconds, st, NULL);
}
static void scenario_pacing(void)
{
    /* pure helpers */
    CHECK(ui_render_pack_pace(167, 168, 33) == 167168033 && ui_render_pack_pace(5000, 5000, 5000) == 999999999);
    CHECK(ui_render_pack_work(12, 2345, 120, 0) == 122351200 && ui_render_pack_work(500, 900000, 5000, 77) == 999999999);
    CHECK(ui_render_pack_rate(299, 299u * 16683u, 0, 0) == 599400000 && ui_render_pack_rate(0, 0, 0, 0) == 0 &&
          ui_render_pack_rate(10, 1000, 5000, 500) == 999999999 && ui_render_pack_rate(150, 150u * 32000u, 150, 3) == 312515003);
    CHECK(ui_render_pack_gpu_memory(64u << 20, (3u << 20) + 1u, 45u << 20) == 64004045 &&
          ui_render_pack_gpu_memory(UINT64_MAX, 0, 0) == 999000000);
    /* code 26 and the display helpers: period of the mode (59.94 -> 16 683 us, 60.000 -> 16 667 us, unknown -> 59.94),
     * slots drained after a queue wait (images - 1 queued -> 1) */
    CHECK(ui_render_pack_display(59940, 3) == 599403 && ui_render_pack_display(60000, 5) == 600005 &&
          ui_render_pack_display(0, 0) == 0 && ui_render_pack_display(UINT32_MAX, 1000) == 9999999);
    CHECK(ui_render_period_us(59940) == 16683u && ui_render_period_us(60000) == 16667u && ui_render_period_us(59000) == 16949u &&
          ui_render_period_us(0) == UI_RENDER_VK_PERIOD_US && ui_render_period_us(29999) == UI_RENDER_VK_PERIOD_US &&
          ui_render_period_us(240001) == UI_RENDER_VK_PERIOD_US && ui_render_period_us(120000) == 8333u);
    CHECK(ui_render_drain_slots(0) == 1u && ui_render_drain_slots(2) == 1u && ui_render_drain_slots(3) == 1u &&
          ui_render_drain_slots(4) == 2u && ui_render_drain_slots(5) == 3u);
    static uint32_t bins[UI_RENDER_HIST_BINS];
    CHECK(ui_render_hist_percentile(bins, 0, 950) == 0);
    bins[166] = 95; bins[250] = 5;
    CHECK(ui_render_hist_percentile(bins, 100, 500) == 167 && ui_render_hist_percentile(bins, 100, 950) == 167 &&
          ui_render_hist_percentile(bins, 100, 960) == 251 && ui_render_hist_percentile(bins, 100, 1000) == 251);
    /* CPU / legacy: the 32 ms gap as before item 60 */
    UiRenderLoop p = {.last_draw_us = 100000};
    CHECK(ui_render_frame_gap_us(NULL, &p, 1) == UI_RENDER_CPU_FRAME_MS * 1000u && !ui_render_frame_due(NULL, &p, 1, 131999) &&
          ui_render_frame_due(NULL, &p, 1, 132000) && !ui_render_frame_due(NULL, &p, 0, 1000000));
    CHECK(ui_render_frame_wait_us(NULL, &p, 0, 120000) == UI_RENDER_POLL_US && ui_render_frame_wait_us(NULL, &p, 1, 130000) == 2000u &&
          ui_render_frame_wait_us(NULL, &p, 1, 140000) == 0);
    p.animating = UI_ANIMATING_AMBIENT;
    CHECK(ui_render_frame_due(NULL, &p, 0, 132000) && !ui_render_frame_due(NULL, &p, 0, 131999));
    p.animating = UI_ANIMATING_MOTION; p.due_us = 110000;   /* no schedule without the Vulkan backend */
    CHECK(!ui_render_frame_due(NULL, &p, 0, 131999) && ui_render_frame_due(NULL, &p, 0, 132000));

    /* VULKAN: gaps per wake reason */
    fake_reset();
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_attach(r) == 0 && ui_render_backend(r) == UI_BACKEND_VULKAN);
    p = (UiRenderLoop){.last_draw_us = 100000};
    CHECK(ui_render_frame_gap_us(r, &p, 1) == UI_RENDER_VK_PERIOD_US && UI_RENDER_VK_PERIOD_US == VBLANK_US);
    CHECK(!ui_render_frame_due(r, &p, 0, 1000000) && !ui_render_frame_due(r, &p, 1, 116682) && ui_render_frame_due(r, &p, 1, 116683));
    p.animating = UI_ANIMATING_MOTION;
    CHECK(ui_render_frame_gap_us(r, &p, 0) == UI_RENDER_VK_PERIOD_US && ui_render_frame_due(r, &p, 0, 116683));
    p.due_us = 120000;   /* continuous motion: the schedule, also for input */
    CHECK(!ui_render_frame_due(r, &p, 0, 119999) && ui_render_frame_due(r, &p, 0, 120000) && !ui_render_frame_due(r, &p, 1, 119999) &&
          ui_render_frame_wait_us(r, &p, 0, 118000) == 2000u && ui_render_frame_wait_us(r, &p, 0, 100000) == UI_RENDER_POLL_US);
    p.due_us = 0;
    p.animating = UI_ANIMATING_AMBIENT;   /* caret blink, spinner: no 60 Hz drawing */
    CHECK(ui_render_frame_gap_us(r, &p, 0) == UI_RENDER_CPU_FRAME_MS * 1000u && !ui_render_frame_due(r, &p, 0, 131999) &&
          ui_render_frame_due(r, &p, 0, 132000) && ui_render_frame_gap_us(r, &p, 1) == UI_RENDER_VK_PERIOD_US);
    p.animating = UI_ANIMATING_AMBIENT | UI_ANIMATING_MOTION;
    CHECK(ui_render_frame_gap_us(r, &p, 0) == UI_RENDER_VK_PERIOD_US);
    /* retry back-off 4, 8, 16, 32, 64, 64 ms (also over a running schedule) */
    p.animating = 0; p.due_us = 105000;
    static const uint32_t backoff[] = {4, 8, 16, 32, 64, 64, 64};
    for (unsigned i = 0; i < 7; ++i) {
        p.retries = i + 1u;
        CHECK(ui_render_frame_gap_us(r, &p, 1) == backoff[i] * 1000u && ui_render_frame_due(r, &p, 0, 100000 + backoff[i] * 1000) &&
              !ui_render_frame_due(r, &p, 0, 99999 + backoff[i] * 1000));
    }
    p.retries = 1000000u; CHECK(ui_render_frame_gap_us(r, &p, 0) == UI_RENDER_RETRY_MAX_MS * 1000u);
    /* frame_done: retry not measured, continuous/animating/retries carried, the schedule */
    UiRenderStats st;
    ui_render_stats(r, &st);
    unsigned shown = st.shown_frames;
    p = (UiRenderLoop){0};
    ui_render_frame_done(r, &p, 200000, UI_ANIMATING_MOTION, 1, 200000u, 300u);
    ui_render_stats(r, &st);
    CHECK(st.shown_frames == shown && p.retries == 1u && p.continuous && p.last_draw_us == 200000 && p.animating == UI_ANIMATING_MOTION &&
          !p.due_us);
    ui_render_frame_done(r, &p, 204000, 0, 0, 204000u, 300u);
    ui_render_stats(r, &st);
    CHECK(st.shown_frames == shown + 1u && !p.retries && !p.continuous && !p.animating && !p.due_us);
    ui_render_frame_done(NULL, &p, 240000, 0, 0, 240000u, 300u);  /* legacy frame: not measured */
    ui_render_stats(r, &st);
    CHECK(st.shown_frames == shown + 1u && p.last_draw_us == 240000);
    p = (UiRenderLoop){0};
    ui_render_frame_done(r, &p, 1000000, UI_ANIMATING_MOTION, 0, 1000800u, 300u);   /* first motion frame anchors */
    CHECK(p.due_us == 1000000 + (int64_t)VBLANK_US);
    ui_render_frame_done(r, &p, p.due_us + 900, UI_ANIMATING_MOTION, 0, (uint64_t)p.due_us + 1700u, 300u);   /* late: keeps the grid */
    CHECK(p.due_us == 1000000 + 2 * (int64_t)VBLANK_US);
    int64_t late = p.due_us + (int64_t)VBLANK_US + 5;   /* later than a period: re-anchored */
    ui_render_frame_done(r, &p, late, UI_ANIMATING_MOTION, 0, (uint64_t)late + 800u, 300u);
    CHECK(p.due_us == late + (int64_t)VBLANK_US);
    ui_render_stats(r, &st);
    unsigned waits = st.queue_waits;
    int64_t slot = p.due_us;   /* a slow frame (uploads) is no queue wait; acquire waited ~10 ms: one slot skipped */
    ui_render_frame_done(r, &p, slot, UI_ANIMATING_MOTION, 0, (uint64_t)slot + 300u + 12000u, 300u);
    CHECK(p.due_us == slot + (int64_t)VBLANK_US);
    slot = p.due_us;
    ui_render_test_acquire_us(r, 10000u);
    ui_render_frame_done(r, &p, slot, UI_ANIMATING_MOTION, 0, (uint64_t)slot + 300u + 10000u, 300u);
    ui_render_test_acquire_us(r, 0);
    ui_render_stats(r, &st);
    CHECK(p.due_us == slot + 2 * (int64_t)VBLANK_US && st.queue_waits == waits + 1u);
    ui_render_frame_done(r, &p, p.due_us, UI_ANIMATING_AMBIENT, 0, (uint64_t)p.due_us + 800u, 300u);   /* motion ended */
    CHECK(!p.due_us && p.continuous);
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);

    /* VULKAN motion 1 s at 59.94 Hz: every vblank gets a new frame, the queue stays at <= 1 */
    draw_vk_test_reset();
    fake_reset();
    r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_attach(r) == 0 && ui_render_backend(r) == UI_BACKEND_VULKAN);
    Loop l = {.now = 1000000u};
    loop_run(r, &l, 2000000u, 2000000u, 1, UI_ANIMATING_MOTION);
    unsigned animated = l.presents;
    loop_print("vulkan 59.94 Hz", &l);
    CHECK(animated >= 59 && animated <= 60 && fake.presents == animated && !l.starved);
    CHECK(l.min_interval >= 16000u && l.max_queued <= 1u && l.latency_max <= VBLANK_US + 1000u);
    l.presents = 0;
    loop_run(r, &l, 2100000u, 0, 1, 0);  /* the frame that ends the animation (res.animating 0) */
    CHECK(l.presents == 1 && !l.pace.continuous && !l.pace.due_us);
    animated += l.presents;
    CHECK(l.max_interval <= VBLANK_US + 1000u && l.max_poll_gap <= UI_RENDER_POLL_US + 600u);
    l.presents = 0;
    loop_run(r, &l, 3100000u, 0, 1, 0);
    fprintf(stderr, "idle: %u presents, poll gap <= %llu us\n", l.presents, (unsigned long long)l.max_poll_gap);
    CHECK(l.presents == 0 && fake.presents == animated && l.max_poll_gap <= UI_RENDER_POLL_US + 600u);
    /* the 5 s window: code 18 (one vblank: p50 = p95 = 16.7 ms) and code 24 (59.94 frames/s, none late, no queue wait) */
    l.max_interval = 0;
    loop_run(r, &l, 7000000u, 7000000u, 1, UI_ANIMATING_MOTION);
    int pace = event_last(UI_RENDER_PACE), rate = event_last(UI_RENDER_RATE);
    fprintf(stderr, "vulkan code 18 = %d, code 24 = %d\n", pace, rate);
    CHECK(has_event(UI_RENDER_PACE) && pace / 1000000 == 167 && pace / 1000 % 1000 == 167 && pace % 1000 == 17);
    CHECK(has_event(UI_RENDER_RATE) && rate / 100000 >= 5990 && rate / 100000 <= 5996 && rate % 100000 == 0);
    CHECK(has_event(UI_RENDER_WORK) && event_last(UI_RENDER_WORK) / 10000000 == 4 && event_last(UI_RENDER_WORK) % 10 == 0);
    CHECK(has_event(UI_RENDER_GPU_MEMORY) && event_times(UI_RENDER_GPU_MEMORY) == 1);   /* only when it changes */
    ui_render_stats(r, &st);
    CHECK(st.shown_frames == st.vk_frames && st.paced_intervals + 2u >= st.shown_frames && !st.queue_waits);
    /* idle 13 s: nothing drawn, nothing reported */
    int works = event_times(UI_RENDER_WORK);
    loop_run(r, &l, 20000000u, 0, 1, 0);
    CHECK(event_times(UI_RENDER_WORK) == works);
    /* a frame after the idle gap is not continuous; it closes the window of 6-7 s */
    record(r, 0x123456); CHECK(ui_render_present(r, NULL, NULL) == 0);
    ui_render_frame_shown(r, l.now, 300u, 0); ui_render_report(r, 0, l.now);
    int paces = event_times(UI_RENDER_PACE), rates = event_times(UI_RENDER_RATE);
    CHECK(event_times(UI_RENDER_WORK) == works + 1);
    ui_render_stats(r, &st);
    unsigned intervals = st.paced_intervals;
    l.now += 6000000u;
    record(r, 0x123456); CHECK(ui_render_present(r, NULL, NULL) == 0);
    ui_render_frame_shown(r, l.now, 300u, 0); ui_render_report(r, 0, l.now);
    ui_render_stats(r, &st);
    CHECK(event_times(UI_RENDER_PACE) == paces && event_times(UI_RENDER_RATE) == rates && event_times(UI_RENDER_WORK) == works + 2 &&
          st.paced_intervals == intervals);
    /* ambient animation (caret, spinner) 1 s: the 32 ms gap */
    Loop a = {.now = 30000000u};
    loop_run(r, &a, 31000000u, 31000000u, 1, UI_ANIMATING_AMBIENT);
    fprintf(stderr, "vulkan ambient: %u presents in 1 s\n", a.presents);
    CHECK(a.presents >= 30 && a.presents <= 32 && a.min_interval >= 32000u);
    /* negative control: drawing whenever a frame is wanted (gap 0) fills the FIFO queue */
    Loop b = {.now = 40000000u, .bypass = 1};
    loop_run(r, &b, 41000000u, 41000000u, 1, UI_ANIMATING_MOTION);
    fprintf(stderr, "vulkan gap 0: %u presents, queue <= %u, latency mean %llu us\n", b.presents, b.max_queued,
            (unsigned long long)(b.displayed ? b.latency_sum / b.displayed : 0));
    CHECK(b.max_queued == SWAP_IMAGES - 1u && b.latency_sum > (uint64_t)b.displayed * (VBLANK_US + VBLANK_US / 2u));
    Loop b5 = {.now = 42000000u, .bypass = 1, .images = 5};   /* 5 images: the queue grows to images - 1 */
    loop_run(r, &b5, 43000000u, 43000000u, 1, UI_ANIMATING_MOTION);
    fprintf(stderr, "vulkan gap 0, 5 images: queue <= %u, latency mean %llu us\n", b5.max_queued,
            (unsigned long long)(b5.displayed ? b5.latency_sum / b5.displayed : 0));
    CHECK(b5.max_queued == 4u && b5.latency_sum > (uint64_t)b5.displayed * 3u * VBLANK_US);
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);

    /* display slower than the schedule (59.0 Hz): the queue fills, the present waits in acquire, the
     * schedule drains it - bounded latency, every vblank still gets a frame */
    int slow_rate = 0;
    l = vk_display(1000000u / 59u, SWAP_IMAGES, 0, 0, 6, &st, &slow_rate);   /* 6 s: one full code 24 window */
    loop_print("vulkan 59.0 Hz", &l);
    fprintf(stderr, "  queue waits %u, code 24 = %d\n", st.queue_waits, slow_rate);
    CHECK(l.presents >= 348 && l.presents <= 360 && l.max_queued <= 2u && st.queue_waits >= 1u && l.starved <= 1u &&
          l.latency_max <= 3u * (1000000u / 59u) && l.latency_sum <= (uint64_t)l.displayed * 2u * (1000000u / 59u));
    /* code 24: the drain skips (~33 ms intervals) are no vblanks without a frame (L 0), the waits are W */
    CHECK(slow_rate > 0 && slow_rate / 100 % 1000 == 0 && slow_rate % 100 >= 1);
    /* display faster (60.5 Hz): the schedule is the display rate, a vblank now and then repeats a frame, nothing queues */
    l = vk_motion(16529u, 0, 5, &st);   /* 60.5 Hz */
    loop_print("vulkan 60.5 Hz", &l);
    CHECK(l.presents >= 297 && l.presents <= 301 && l.max_queued <= 1u && !st.queue_waits && l.latency_max <= 2u * VBLANK_US);
    /* recording time jitter of 0-6 ms at 59.94 Hz: still one frame per vblank after the first, the queue <= 2 */
    l = vk_motion(VBLANK_US, 6000u, 5, &st);
    loop_print("vulkan 59.94 Hz, jitter 6 ms", &l);
    CHECK(l.presents >= 298 && l.presents <= 300 && l.max_queued <= 2u && l.starved <= 2u && l.latency_max <= 3u * VBLANK_US);
    /* the same rule on 5 images (draw_vk takes max(minImageCount, 3); the PS5 count is ui.renderer 26): a full
     * queue is only visible at 4 frames queued, so the bound is (images - 1) vblanks; the drain then skips 3 slots
     * (one per frame) down to one queued frame, no vblank goes without a frame and no skip counts as late */
    rate = 0;
    l = vk_display(16949u, 5, 0, 0, 10, &st, &rate);   /* 59.0 Hz */
    loop_print("vulkan 59.0 Hz, 5 images", &l);
    fprintf(stderr, "  queue waits %u, code 24 = %d\n", st.queue_waits, rate);
    CHECK(l.presents >= 585 && l.presents <= 595 && l.max_queued == 4u && st.queue_waits >= 2u && l.starved <= 1u &&
          l.latency_max <= 5u * 16949u && l.latency_sum <= (uint64_t)l.displayed * 3u * 16949u);
    CHECK(rate > 0 && rate / 100 % 1000 == 0 && rate % 100 >= 1);
    l = vk_display(VBLANK_US, 5, 0, 0, 6, &st, &rate);   /* matching display: 5 images change nothing */
    loop_print("vulkan 59.94 Hz, 5 images", &l);
    CHECK(l.presents >= 359 && l.presents <= 360 && l.max_queued <= 1u && !st.queue_waits && !l.starved && l.latency_max <= VBLANK_US &&
          rate / 100000 >= 5990 && rate % 100000 == 0);
    /* display mode 60.000 Hz (draw_vk accepts 59.94 +- 1 Hz): the schedule follows the mode's refresh rate, no repeats;
     * the fixed 59.94 Hz period would repeat a frame every ~17 s (the mechanism of review finding 3) */
    l = vk_display(16667u, 3, 60000u, 0, 10, &st, &rate);
    loop_print("vulkan 60.000 Hz mode", &l);
    CHECK(l.presents >= 599 && l.presents <= 600 && l.min_interval == 16667u && l.max_interval == 16667u && !l.starved &&
          l.max_queued <= 1u && !st.queue_waits && rate / 100000 == 6000);
    l = vk_display(16667u, 3, 59940u, 0, 30, &st, &rate);
    loop_print("vulkan 60.000 Hz display, 59.94 Hz schedule", &l);
    CHECK(l.starved >= 1u && l.max_queued <= 1u);

    /* CPU: same loop, the 32 ms gap stays (<= 31.25 frames/s) */
    r = ui_render_create(&(UiRenderConfig){0});
    CHECK(r && ui_render_backend(r) == UI_BACKEND_CPU && ui_render_frame_gap_us(r, NULL, 1) == UI_RENDER_CPU_FRAME_MS * 1000u);
    Loop c = {.now = 1000000u};
    loop_run(r, &c, 2000000u, 2000000u, 0, UI_ANIMATING_MOTION);
    fprintf(stderr, "cpu: %u frames in 1 s, intervals >= %llu us\n", c.presents, (unsigned long long)c.min_interval);
    CHECK(c.presents >= 30 && c.presents <= 32 && c.min_interval >= 32000u);
    c.presents = 0;
    loop_run(r, &c, 2100000u, 0, 0, 0);
    CHECK(c.presents == 1);
    c.presents = 0;
    loop_run(r, &c, 3100000u, 0, 0, 0);
    CHECK(c.presents == 0 && c.max_poll_gap <= 20000u + 4000u + 600u);
    ui_render_destroy(r);

    /* VULKAN_CPU (GPU frame failed after the point of no return): CPU gap */
    draw_vk_test_reset();
    fake_reset();
    r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_attach(r) == 0);
    record(r, 0xef7a7a);
    fake.fail_at = fake.calls + 1;
    CHECK(ui_render_present(r, NULL, NULL) == 1 && ui_render_backend(r) == UI_BACKEND_VULKAN_CPU);
    fake.fail_at = 0;
    CHECK(ui_render_frame_gap_us(r, NULL, 1) == UI_RENDER_CPU_FRAME_MS * 1000u);
    Loop v = {.now = 1000000u};
    loop_run(r, &v, 2000000u, 2000000u, 1, UI_ANIMATING_MOTION);
    CHECK(v.presents <= 32 && v.min_interval >= 32000u);
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);
}
/* Item 60, GPU memory: code 25 reports the texture budget in force, the bytes of cached textures and all device
 * memory of draw_vk (MiB) once per window when it changed; an out-of-memory driver lowers the budget (draw_vk) and the
 * next report shows it; the textures stay within the budget; everything is released at the end (driver and budget). */
static uint32_t gm_pixels[64 * 64];
static int gm_lookup(void *context, uint32_t texture, DlTexture *out)
{
    (void)context;
    if (texture < 100u) return -1;
    for (unsigned i = 0; i < 64u * 64u; ++i) gm_pixels[i] = 0xff000000u | texture | (i << 8);
    *out = (DlTexture){gm_pixels, 64, 64, 256, DL_TEXTURE_RGBA8};
    return 0;
}
static void scenario_gpu_memory(void)
{
    const uint64_t tex = 65536u; /* fake image allocations are 64 KiB aligned */
    fake_reset();
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_attach(r) == 0 && ui_render_backend(r) == UI_BACKEND_VULKAN);
    DrawCpuSources sources = {NULL, gm_lookup, NULL};
    uint64_t now = 1000000u;
    uint32_t next = 100u;
    int first = 0, low = 0, reports = 0;
    for (unsigned frame = 0; frame < 1200u; ++frame, now += 16683u) {
        if (frame == 400u) fake.memory_limit = fake.memory_bytes + 40u * tex;   /* the device runs short */
        DrawList *dl = ui_render_begin(r);
        CHECK(dl && !dl_rect(dl, dl_make_rect(0, 0, 1920, 1080), dl_rgb(UI_COLOR_BACKGROUND)));
        for (unsigned k = 0; k < 2u; ++k)   /* scrolling: two new covers per frame */
            CHECK(!dl_image(dl, next++, dl_make_rect(100.0f + 80.0f * (float)k, 100, 64, 64), dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffff), 0));
        CHECK(ui_render_present(r, NULL, &sources) == 0);
        ui_render_frame_shown(r, now, 300u, 1);
        ui_render_report(r, 0, now);
        if (event_times(UI_RENDER_GPU_MEMORY) != reports) {
            reports = event_times(UI_RENDER_GPU_MEMORY);
            int v = event_last(UI_RENDER_GPU_MEMORY);
            if (!first) first = v; else low = v;
        }
    }
    UiRenderStats st;
    CHECK(ui_render_backend(r) == UI_BACKEND_VULKAN);
    ui_render_stats(r, &st);
    fprintf(stderr, "gpu memory: first report %d, after OOM %d, %d reports, %u frames\n", first, low, reports, st.vk_frames);
    /* host: free direct memory unknown -> 64 MiB budget; textures of 64 KiB well inside it */
    CHECK(first / 1000000 == 64 && first / 1000 % 1000 <= 64 && first % 1000 >= first / 1000 % 1000);
    /* after the OOM: the budget fell (to half of the cached bytes, floor 8 MiB) and was reported */
    CHECK(low && low / 1000000 < 64 && low / 1000000 >= (int)(DRAW_VK_TEXTURE_BUDGET_FLOOR >> 20) && has_event(DRAW_VK_DIAG_TEXTURES));
    CHECK(reports >= 2 && reports <= 4);   /* only on change: ~4 windows of 5 s, not every frame */
    CHECK(st.vk_frames == 1200u && fake.oom_failures >= 1u);
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);
}
/* Swapchain out of date for good (VK_ERROR_OUT_OF_DATE_KHR -> EAGAIN, draw_vk does not
 * recreate it): the loop retries with a growing back-off, after UI_RENDER_VK_ERROR_LIMIT
 * GPU frames it falls back to VULKAN_CPU, after as many pixel presents the display is lost. */
static void scenario_out_of_date(void)
{
    fake_reset();
    UiRender *r = ui_render_create(&(UiRenderConfig){.gpu = 1, .get_instance_proc_addr = gipa(), .skip_selftest = 1});
    CHECK(r && ui_render_attach(r) == 0 && ui_render_backend(r) == UI_BACKEND_VULKAN);
    fake.fail_result = VK_ERROR_OUT_OF_DATE_KHR;
    UiRenderLoop p = {.last_draw_us = 0};
    int64_t now = 1000, first = 0, switched = 0;   /* ms */
    unsigned gpu_tries = 0, pixel_tries = 0, iterations = 0;
    int rc = 0;
    for (; iterations < 100000u; ++iterations, now += 1) {
        if (!ui_render_frame_due(r, &p, 0, now * 1000) && gpu_tries + pixel_tries) continue;
        int backend = ui_render_backend(r);
        fake.fail_at = fake.calls + 1;
        if (backend == UI_BACKEND_VULKAN) { record(r, 0x7eccef); rc = ui_render_present(r, NULL, NULL); ++gpu_tries; if (!first) first = now; }
        else { rc = ui_render_present(r, pixels, NULL); ++pixel_tries; if (!switched) switched = now; }
        if (rc < 0) break;
        CHECK(rc == 1);
        ui_render_frame_done(backend == UI_BACKEND_VULKAN ? r : NULL, &p, now * 1000, 0, 1, (uint64_t)now * 1000u, 300u);
    }
    fake.fail_at = 0;
    fprintf(stderr, "out of date: %u GPU tries, %u pixel tries, VULKAN_CPU after %lld ms, lost after %lld ms\n", gpu_tries, pixel_tries,
            (long long)(switched - first), (long long)(now - first));
    CHECK(rc == -1 && errno == EIO && gpu_tries == UI_RENDER_VK_ERROR_LIMIT && pixel_tries == UI_RENDER_VK_ERROR_LIMIT + 1u);
    CHECK(has_event(UI_RENDER_GPU_PIXELS) && ui_render_backend(r) == UI_BACKEND_VULKAN_CPU);
    /* back-off 4+8+16+32+64+64+64 ms between the 8 GPU tries, never a 4 ms spin */
    CHECK(switched - first >= 4 + 8 + 16 + 32 + 64 * 4 - 64 && now - first < 2000);
    UiRenderStats st;
    ui_render_stats(r, &st);
    CHECK(st.shown_frames == 0 && st.vk_frames == 0);
    ui_render_destroy(r);
    CHECK(fake_live_total() == 0);
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    draw_vk_test_reset();
    if (!strcmp(argv[1], "cpu")) scenario_cpu();
    else if (!strcmp(argv[1], "gpu_unavailable")) scenario_gpu_unavailable();
    else if (!strcmp(argv[1], "gpu_display")) scenario_gpu_display();
    else if (!strcmp(argv[1], "raster_buffer")) scenario_raster_buffer();
    else if (!strcmp(argv[1], "attach_refused")) scenario_attach_refused();
    else if (!strcmp(argv[1], "display_lost")) scenario_display_lost();
    else if (!strcmp(argv[1], "oom")) scenario_oom();
    else if (!strcmp(argv[1], "claim_lost")) scenario_claim_lost();
    else if (!strcmp(argv[1], "pacing")) scenario_pacing();
    else if (!strcmp(argv[1], "gpu_memory")) scenario_gpu_memory();
    else if (!strcmp(argv[1], "out_of_date")) scenario_out_of_date();
    else return 2;
    MemoryStats ms;
    memory_stats(&ms);
    printf("{\"scenario\":\"%s\",\"events\":%d,\"managed_end\":%llu}\n", argv[1], event_count, (unsigned long long)ms.current);
    return ms.current ? 9 : 0;
}
