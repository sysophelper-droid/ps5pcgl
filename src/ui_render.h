/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_RENDER_H
#define PS5PCGL_UI_RENDER_H
#include <stdint.h>
#include "draw_cpu.h"
#include "draw_list.h"
#include "draw_vk.h"
#include "font_atlas.h"
/* UI 2.0 frame backend (docs/UI_2.md section 6).
 *
 * Owns the font atlas and two draw lists (current/previous frame) and puts a
 * recorded frame on screen through one of three backends:
 *   CPU          draw_cpu raster into the 1920x1080 linear buffer of
 *                video_ps5.c (only the dl_damage rectangle is redrawn), then
 *                VideoOut as before. Default build; also the fallback.
 *   VULKAN       draw_vk on RADV (native_app.py --gpu builds only).
 *   VULKAN_CPU   draw_cpu raster + draw_vk_frame_pixels: used once Vulkan
 *                owns VideoOut (point of no return) but a GPU frame failed.
 * Legacy renderer.c screens are CPU frames in the same linear buffer; on the
 * Vulkan backends they are shown with draw_vk_frame_pixels.
 *
 * Selection (GPU_RENDERER.md section 2): ui_render_create tries draw_vk_init
 * only when config.gpu is set and the build has Vulkan; any failure there
 * keeps the CPU backend (ui.renderer 0, error = stage) and the caller opens
 * VideoOut itself. ui_render_attach is the point of no return. Not
 * thread-safe: UI thread only. Memory: atlas 2 064 384 B + 2 lists
 * (default capacity) 1 639 568 B through memory_budget; Vulkan memory is
 * outside the budget (draw_vk_stats).
 *
 * Diagnostics (ui.renderer, result = code, error = value; no user data):
 *   0 CPU fallback after a Vulkan failure before the point of no return (error = DRAW_VK_STAGE_*)
 *   1 Vulkan active (error 0)
 *   2 CPU raster + Vulkan present after a GPU frame failure (error = stage)
 *   3 CPU backend selected (error 0 default build, 1 Vulkan requested but not built in,
 *     2 Vulkan build where the Renderer setting chose the CPU)
 *   4 UI 2.0 unavailable, legacy screens only (error = errno)
 *   10 frame list overflowed (error = dropped primitives), on change
 *   12 rejected instances (record + raster), on change
 *   13 missing textures in a frame, on change
 *   14 CPU raster mean microseconds over the last >= 5 s (error = us)
 *   15 glyphs missing from the font in a frame, on change
 *   16 frames drawn in the last >= 5 s
 *   17 Vulkan frame/present errors so far (error = count), on change
 *   18 presentation pace over the last >= 5 s (GPU_RENDERER_60_PLAN step 1), error = decimal
 *      PPPQQQMMM: P p50 and Q p95 of the interval between two shown UI 2.0 frames in 0.1 ms,
 *      M the longest in ms (each clamped to 999); only intervals of continuous drawing
 *      (the previous frame asked for the next one: animation, retry), never idle gaps;
 *      sent only when such intervals exist
 *   19 work per frame over the last >= 5 s, error = decimal RRIIIPPPT: R p95 of the
 *      draw-list recording time in 0.1 ms (<= 99), I most instances in one frame / 10
 *      (<= 999), P most runs (GPU passes/draw batches) in one frame (<= 999), T texture
 *      lookups without pixels in the window (CPU raster + draw_vk texture_misses, <= 9)
 *      (codes 20-23 belong to memory_budget.c)
 *   24 presentation rate over the last >= 5 s (item 60, docs/GPU_RENDERER.md "Pozycja 60"), error =
 *      decimal RRRRLLLWW: R frames per second x 100 of continuous drawing (intervals of code 18:
 *      count / their sum; 5994 = every 59.94 Hz vblank), L intervals longer than 25 ms plus the
 *      schedule slots skipped on purpose before them (at least one vblank without a new frame;
 *      a drain skip alone never counts, <= 999), W frames whose present waited for a free
 *      swapchain image (FIFO queue full, the pacing drained it; <= 99); sent with code 18
 *   25 GPU memory of draw_vk over the last >= 5 s (VULKAN backends only), error = decimal
 *      BBBTTTDDD: B texture budget in force, T bytes held by cached textures, D all device memory
 *      of draw_vk (MiB, each <= 999); sent when the value changed since the last report
 *   26 display of the VULKAN backend (ui_render_attach, once), error = decimal HHHHHII: H refresh rate of
 *      the chosen display mode in 0.01 Hz (5994 = 59.94 Hz; 0 unknown), I swapchain images (<= 99)
 *   27 model syncs since the last 5 s loop report; 28 UI thread CPU microseconds in the same interval (when available). */

enum { UI_BACKEND_CPU = 0, UI_BACKEND_VULKAN = 1, UI_BACKEND_VULKAN_CPU = 2 };
enum { UI_RENDER_FALLBACK = 0, UI_RENDER_GPU = 1, UI_RENDER_GPU_PIXELS = 2, UI_RENDER_CPU = 3, UI_RENDER_LEGACY = 4,
       UI_RENDER_DROPPED = 10, UI_RENDER_INVALID = 12, UI_RENDER_TEXTURES = 13, UI_RENDER_RASTER_US = 14,
       UI_RENDER_GLYPHS = 15, UI_RENDER_FRAMES = 16, UI_RENDER_VK_ERRORS = 17, UI_RENDER_PACE = 18,
       UI_RENDER_WORK = 19, UI_RENDER_RATE = 24, UI_RENDER_GPU_MEMORY = 25, UI_RENDER_DISPLAY = 26,
       UI_RENDER_MODEL_SYNCS = 27, UI_RENDER_THREAD_CPU = 28, UI_RENDER_SCRATCH = 29 };
#define UI_RENDER_REPORT_US 5000000u
#define UI_RENDER_VK_ERROR_LIMIT 8u /* consecutive present failures before the display counts as lost */
/* Frame pacing (GPU_RENDERER_60_PLAN step 2, item 60), decided by ui_render_frame_due for
 * video_ps5.c and the tests alike, on a microsecond clock:
 *   CPU_FRAME_MS   CPU raster (raster + swizzle p95 <= 33 ms, LARGE_LIBRARY_VERIFICATION),
 *                  legacy screens, VULKAN_CPU, and on VULKAN frames woken only by an
 *                  ambient animation (caret blink, spinner, indeterminate bar). Unchanged
 *                  by item 60 (the default CPU build keeps its rate).
 *   period         VULKAN frames for input/model changes and motion: one vblank of the
 *                  display mode draw_vk chose (ui_render_period_us of DrawVkStats.refresh_mhz,
 *                  read at ui_render_attach; VK_PERIOD_US = 59.94 Hz when unknown).
 *                  Continuous motion follows an absolute schedule (due_us += period; a
 *                  late frame never shifts it, a frame later than one period re-anchors it
 *                  at its start), so the loop produces the rate of the mode. While the
 *                  display really runs at that rate FIFO keeps at most one frame queued
 *                  ahead (latency 1-2 vblanks). The frame fence waits for the GPU, not
 *                  for the flip, so the queue is watched instead: vkAcquireNextImageKHR
 *                  that took QUEUE_WAIT_US or more waited for a vblank (all images but the
 *                  shown one queued: the display is slower than the schedule, clock drift);
 *                  that is only visible once (images - 1) frames are queued, so the
 *                  latency bound is (images - 1) vblanks (3 images: 2, 5 images: 4). The
 *                  schedule then skips one slot in each of the next ui_render_drain_slots
 *                  (images - 2) frames, which drains the queue back to one frame without an
 *                  empty vblank (code 24 W counts the waits; the skipped intervals are not
 *                  late in L). Texture uploads or a slow recording never count as a queue
 *                  wait (only the acquire is timed, draw_vk).
 *                  A single input after idle is drawn one period after the last frame.
 *   retry          VULKAN present skipped (EAGAIN = swapchain out of date): RETRY_MS
 *                  doubled per consecutive retry up to RETRY_MAX_MS; after
 *                  UI_RENDER_VK_ERROR_LIMIT the GPU path falls back (ui_render_present). */
#define UI_RENDER_CPU_FRAME_MS 32
#define UI_RENDER_VK_PERIOD_US 16683u  /* 1 / 59.94 Hz (draw_vk: 1920x1080@59.94 plane), refresh rate unknown */
#define UI_RENDER_QUEUE_WAIT_US 2000u
#define UI_RENDER_LATE_US 25000u       /* code 24: an interval with at least one vblank without a new frame
                                        * (+ one period per schedule slot skipped before it) */
#define UI_RENDER_RETRY_MS 4
#define UI_RENDER_RETRY_MAX_MS 64
#define UI_RENDER_POLL_US 4000u /* input poll interval of an idle loop iteration */
#define UI_RENDER_HIST_BINS 1000u /* 0.1 ms bins up to 100 ms (last bin: longer) */

typedef struct {
    int gpu;                     /* try Vulkan (ignored without PS5PCGL_GPU) */
    DrawVkGetInstanceProcAddr get_instance_proc_addr; /* NULL: the linked RADV; tests: fake/lavapipe */
    int offscreen;               /* tests: Vulkan without a display */
    int skip_selftest;           /* tests with the fake driver only */
} UiRenderConfig;

typedef struct {
    uint32_t frames, full_frames, partial_frames, skipped_frames, legacy_frames;
    uint32_t vk_frames, vk_pixel_frames, vk_errors;
    uint64_t raster_us_total, last_raster_us;
    uint32_t shown_frames, paced_intervals;   /* ui_render_frame_shown calls, intervals counted for code 18 */
    uint32_t queue_waits;                     /* presents that waited for a free swapchain image (code 24) */
    uint64_t last_interval_us, last_record_us;
    DlRect last_damage;          /* virtual pixels of the last CPU raster */
    int last_kind;               /* dl_damage result of the last CPU frame (0 none, 1 rect, 2 full) */
    DrawCpuStats last_cpu;
} UiRenderStats;

typedef struct UiRender UiRender;
/* NULL with errno when the atlas or the lists cannot be created (the app
 * then keeps the legacy renderer). Vulkan failures never fail creation. */
UiRender *ui_render_create(const UiRenderConfig *config);
void ui_render_destroy(UiRender *render);
int ui_render_backend(const UiRender *render);
/* Vulkan backend: claims the display (point of no return). 0 Vulkan owns
 * VideoOut now (also when it fell back to VULKAN_CPU); -1 the caller must
 * use VideoOut itself (CPU backend, nothing was claimed). */
int ui_render_attach(UiRender *render);
const FontAtlas *ui_render_atlas(const UiRender *render);
/* Starts a frame: swaps the lists and returns the empty current one. */
DrawList *ui_render_begin(UiRender *render);
uint32_t *ui_render_raster_scratch(UiRender *render);
/* CPU raster of the frame recorded since ui_render_begin into pixels
 * (UI 2.0 frame on the CPU or VULKAN_CPU backend). Only the region that
 * differs from the previous frame is redrawn unless the buffer was touched
 * by a legacy frame (ui_render_invalidate). 1 nothing changed (buffer
 * already shows the frame), 0 drawn, -1 errno. */
int ui_render_cpu(UiRender *render, uint32_t *pixels, uint32_t width, uint32_t height, const DrawCpuSources *sources);
/* Vulkan backends: shows the recorded frame (VULKAN) or pixels (legacy
 * frame, or VULKAN_CPU). 0 shown, 1 skipped (swapchain out of date, try
 * again), -1 display lost (errno). UI_RENDER_VK_ERROR_LIMIT consecutive
 * skipped GPU frames switch to VULKAN_CPU (code 2); as many skipped pixel
 * presents after that count as a lost display. */
int ui_render_present(UiRender *render, const uint32_t *pixels, const DrawCpuSources *sources);
/* The linear buffer was drawn by someone else (legacy screen): next CPU
 * frame is a full raster. */
void ui_render_invalidate(UiRender *render);
void ui_render_stats(const UiRender *render, UiRenderStats *out);
/* State of the frame loop between two frames (video_ps5.c, tests). */
typedef struct {
    int64_t last_draw_us;  /* monotonic us when the last frame was started */
    int64_t due_us;        /* VULKAN continuous motion: scheduled start of the next frame (0 none) */
    int animating;         /* UI_ANIMATING_* bits of the last frame (0: legacy screen) */
    unsigned retries;      /* consecutive skipped (retried) presents */
    int continuous;        /* the last frame asked for the next one (code 18) */
} UiRenderLoop;
/* Smallest number of microseconds since the last frame before the next one
 * (table above; continuous VULKAN motion follows due_us instead). render =
 * the UI 2.0 frame backend, NULL for legacy screens (CPU gap); dirty =
 * input, model or cover change since the last frame. */
uint32_t ui_render_frame_gap_us(const UiRender *render, const UiRenderLoop *loop, int dirty);
/* The frame loop's decision: draw now (1) or keep polling input (0). A frame
 * is drawn only when something asks for it (dirty, animation, retry). */
int ui_render_frame_due(const UiRender *render, const UiRenderLoop *loop, int dirty, int64_t now_us);
/* Microseconds the loop sleeps when no frame is due (<= UI_RENDER_POLL_US,
 * shorter when a frame becomes due sooner). */
uint32_t ui_render_frame_wait_us(const UiRender *render, const UiRenderLoop *loop, int dirty, int64_t now_us);
/* After a frame started at start_us: render non-NULL for a UI 2.0 frame
 * (measured by ui_render_frame_shown unless retry), animating =
 * UiFrameResult.animating (0 legacy), retry = the present was skipped,
 * shown_us = after the present/flip returned, record_us = draw-list
 * recording time. The acquire time of the frame comes from draw_vk. */
void ui_render_frame_done(UiRender *render, UiRenderLoop *loop, int64_t start_us, int animating, int retry,
                          uint64_t shown_us, uint64_t record_us);
/* Measurement of a UI 2.0 frame that reached the screen: shown_us monotonic
 * time after the present/flip, record_us time spent recording the draw list,
 * continuous = the previous frame asked for this one (animating or retry), so
 * the interval to the previous frame counts for code 18. */
void ui_render_frame_shown(UiRender *render, uint64_t shown_us, uint64_t record_us, int continuous);
/* Per-frame diagnostics (codes above); missing = glyphs missing in the
 * frame, now_us = monotonic microseconds. */
void ui_render_report(UiRender *render, int missing, uint64_t now_us);
/* Pure helpers shared with tests: decimal packing of codes 18 and 19 and the
 * percentile (per mille) of a UI_RENDER_HIST_BINS histogram in 0.1 ms. */
int ui_render_pack_pace(uint32_t p50_d, uint32_t p95_d, uint32_t max_ms);
int ui_render_pack_work(uint32_t record_p95_d, uint32_t instances, uint32_t runs, uint32_t misses);
/* Code 24 (intervals: count and sum of continuous intervals, late > UI_RENDER_LATE_US) and 25 (bytes). */
int ui_render_pack_rate(uint32_t intervals, uint64_t sum_us, uint32_t late, uint32_t waits);
int ui_render_pack_gpu_memory(uint64_t budget, uint64_t textures, uint64_t device);
/* Code 26: refresh rate in mHz (VkDisplayModeParametersKHR.refreshRate, 0 unknown), swapchain images. */
int ui_render_pack_display(uint32_t refresh_mhz, uint32_t images);
/* Schedule period of a display mode (mHz): 1e9 / refresh rounded; UI_RENDER_VK_PERIOD_US when
 * unknown or outside 30-240 Hz. */
uint32_t ui_render_period_us(uint32_t refresh_mhz);
/* Schedule slots skipped after a queue wait on a swapchain of `images` (FIFO depth images - 1 ->
 * one queued frame): max(images - 2, 1). */
uint32_t ui_render_drain_slots(uint32_t images);
uint32_t ui_render_hist_percentile(const uint32_t *bins, uint32_t count, uint32_t per_mille);
#if DRAW_VK_TEST
/* Tests with a virtual clock: the acquire time of the last GPU frame (set after ui_render_present). */
void ui_render_test_acquire_us(UiRender *render, uint64_t us);
/* Tests: the display the schedule assumes (swapchain images, mode refresh rate in mHz) after ui_render_attach. */
void ui_render_test_display(UiRender *render, uint32_t images, uint32_t refresh_mhz);
#endif
#endif
