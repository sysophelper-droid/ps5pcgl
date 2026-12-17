/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for draw_vk.c and gpu_probe.c against the fake Vulkan driver
 * (tests/draw_vk_fake.c). One scenario per run: ./harness <scenario>.
 * Prints one JSON object; exit 0 when every check passed. */
#include "draw_vk_fake.h"
#include "../src/diagnostics.h"
#include "../src/draw_cpu.h"
#include "../src/draw_list.h"
#include "../src/draw_vk.h"
#include "../src/font_atlas.h"
#include "../src/gpu_probe.h"
#include "../src/memory_budget.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void draw_vk_test_reset(void);

static int events[64][3];
static unsigned event_count;

void diag_emit(diag_event event, int result, int error_number)
{
    if (event_count < 64) {
        events[event_count][0] = (int)event;
        events[event_count][1] = result;
        events[event_count][2] = error_number;
        ++event_count;
    }
}

#define CHECK(cond)                                                                                                \
    do {                                                                                                           \
        if (!(cond)) {                                                                                             \
            printf("{\"ok\":false,\"line\":%d,\"check\":\"%s\",\"errno\":%d}\n", __LINE__, #cond, errno);        \
            exit(1);                                                                                               \
        }                                                                                                          \
    } while (0)

static DrawVkGetInstanceProcAddr gipa(void) { return (DrawVkGetInstanceProcAddr)(void (*)(void))fake_get_instance_proc_addr; }

static uint64_t managed(void)
{
    MemoryStats s;
    memory_stats(&s);
    return s.current;
}

static void clean(void)
{
    CHECK(fake_live_total() == 0);
    CHECK(fake.memory_bytes == 0);
    CHECK(managed() == 0);
}

static int count_cmd(int type)
{
    int n = 0;
    for (unsigned i = 0; i < fake.recorded; ++i)
        n += fake.log[i].type == type;
    return n;
}

static DrawVkConfig config(int offscreen)
{
    DrawVkConfig c = {.get_instance_proc_addr = gipa(), .skip_selftest = 1, .offscreen = offscreen};
    return c;
}

/* A list with 3 runs: plain shapes, a clipped run, an image run. */
static void scene(DrawList *dl, uint32_t image)
{
    dl_reset(dl);
    dl_rect(dl, dl_make_rect(0, 0, 1920, 1080), dl_rgb(0x172638));
    dl_rounded_rect(dl, dl_make_rect(100, 100, 300, 200), 20, dl_rgb(0x23374c));
    dl_push_clip(dl, dl_make_rect(10.4f, 20.5f, 100.0f, 50.0f));
    dl_circle(dl, 50, 40, 30, dl_rgb(0xffffff));
    dl_pop_clip(dl);
    dl_image(dl, image, dl_make_rect(500, 100, 180, 270), dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffff), 12);
}

static uint32_t texture_pixels[64 * 64];
static unsigned lookups;

static int lookup(void *context, uint32_t texture, DlTexture *out)
{
    (void)context;
    ++lookups;
    if (texture < 100u || texture > 100000u)
        return -1;
    for (unsigned i = 0; i < 64 * 64; ++i)
        texture_pixels[i] = 0xff000000u | texture | (i << 8);
    *out = (DlTexture){texture_pixels, 64, 64, 256, DL_TEXTURE_RGBA8};
    return 0;
}

static void scenario_pure(void)
{
    int32_t x, y;
    uint32_t w, h;
    CHECK(draw_vk_scissor(NULL, 1.0f, 0, 0, 1920, 1080, &x, &y, &w, &h) && x == 0 && y == 0 && w == 1920 && h == 1080);
    DlRect clip = {10.4f, 20.5f, 100.0f, 50.0f};
    /* draw_cpu rule: [floor(edge + 0.5), floor(edge + 0.5)) */
    CHECK(draw_vk_scissor(&clip, 1.0f, 0, 0, 1920, 1080, &x, &y, &w, &h) && x == 10 && y == 21 && w == 100 && h == 50);
    CHECK(draw_vk_scissor(&clip, 0.5f, 0, 0, 960, 540, &x, &y, &w, &h) && x == 5 && y == 10 && w == 50 && h == 25);
    DlRect outside = {2000, 0, 50, 50};
    CHECK(!draw_vk_scissor(&outside, 1.0f, 0, 0, 1920, 1080, &x, &y, &w, &h) && w == 0);
    DlRect negative = {-50, -50, 100, 100};
    CHECK(draw_vk_scissor(&negative, 1.0f, 0, 0, 1920, 1080, &x, &y, &w, &h) && x == 0 && y == 0 && w == 50 && h == 50);
    DlRect nan = {0.0f / 0.0f, 0, 10, 10};
    CHECK(!draw_vk_scissor(&nan, 1.0f, 0, 0, 1920, 1080, &x, &y, &w, &h));
    DlRect empty = {10, 10, 0, 10};
    CHECK(!draw_vk_scissor(&empty, 1.0f, 0, 0, 1920, 1080, &x, &y, &w, &h));
    CHECK(!draw_vk_scissor(NULL, 0.0f, 0, 0, 1920, 1080, &x, &y, &w, &h));
    CHECK(!draw_vk_scissor(NULL, 1.0f, 0, 0, 0, 1080, &x, &y, &w, &h));
    /* letterboxed 4:3 target: canvas 1600x900 at offset (0,150) */
    CHECK(draw_vk_scissor(NULL, 1600.0f / 1920.0f, 0, 150, 1600, 1200, &x, &y, &w, &h) && y == 150 && h == 900 && w == 1600);
    uint32_t a[3] = {0x01020304u, 0xffffffffu, 0}, b[3] = {0x01020304u, 0xfffffff0u, 0x00000010u};
    uint32_t max_diff, mean;
    draw_vk_compare(a, b, 3, &max_diff, &mean);
    CHECK(max_diff == 16 && mean == (31u * 1000u) / 12u);
    draw_vk_compare(NULL, b, 3, &max_diff, &mean);
    CHECK(max_diff == 0 && mean == 0);
    CHECK(draw_vk_available() == 1);
    printf("{\"ok\":true}\n");
}

static void scenario_offscreen(void)
{
    DrawVk *vk = NULL;
    DrawVkConfig c = config(1);
    c.width = 480;
    c.height = 270;
    CHECK(draw_vk_init(&vk, &c) == 0 && vk);
    CHECK(fake.instance_extensions == 0 && fake.device_extensions == 0 && !fake.videoout_opened);
    DrawList *dl = dl_create(64, 16);
    CHECK(dl);
    scene(dl, 123);
    uint32_t runs = 0;
    dl_runs(dl, &runs);
    DrawCpuSources sources = {NULL, lookup, NULL};
    unsigned images = fake.images_created, recorded_images = fake.images_created_while_recording;
    unsigned waits = fake.fence_waits, submits = fake.submits, idle = fake.wait_idle;
    CHECK(draw_vk_frame(vk, dl, &sources, 0x172638) == 0);
    images = fake.images_created - images;
    recorded_images = fake.images_created_while_recording - recorded_images;
    waits = fake.fence_waits - waits;
    submits = fake.submits - submits;
    idle = fake.wait_idle - idle;
    CHECK(draw_vk_present(vk) == 0);
    CHECK(count_cmd(FAKE_DRAW) == (int)runs && runs == 3);
    CHECK(count_cmd(FAKE_UPLOAD) == 1 && fake.last_upload_bytes == 64u * 64u * 4u);
    CHECK(!memcmp(fake.last_upload, texture_pixels, 64u * 64u * 4u));
    CHECK(count_cmd(FAKE_READBACK) == 1);
    /* clear colour arrives as UNORM floats */
    CHECK(fake.clear[0] == (float)0x17 / 255.0f && fake.clear[2] == (float)0x38 / 255.0f);
    /* push constants: scale 0.25, no offset, surface 480x270, flip 1 */
    CHECK(fake.push[0] == 0.25f && fake.push[1] == 0.0f && fake.push[4] == 480.0f && fake.push[5] == 270.0f &&
          fake.push[6] == 1.0f);
    /* the clipped run gets the scaled scissor, the others the whole canvas */
    int scissors = 0;
    for (unsigned i = 0; i < fake.recorded; ++i)
        if (fake.log[i].type == FAKE_SCISSOR) {
            ++scissors;
            if (scissors == 2)
                CHECK(fake.log[i].a[0] == 3 && fake.log[i].a[1] == 5 && fake.log[i].a[2] == 25 && fake.log[i].a[3] == 13);
            else
                CHECK(fake.log[i].a[0] == 0 && fake.log[i].a[2] == 480 && fake.log[i].a[3] == 270);
        }
    CHECK(scissors == 3);
    /* the readback converts B,G,R,A to the draw_cpu format */
    uint32_t *pixels = memory_calloc(480u * 270u, 4);
    CHECK(pixels);
    CHECK(draw_vk_readback(vk, pixels, 480, 270) == 0);
    CHECK(pixels[0] == 0xff000040u && pixels[258] == 0xff020140u);
    CHECK(draw_vk_readback(vk, pixels, 100, 100) == -1 && errno == EINVAL);
    /* second frame: cached texture, no new upload, no new lookup */
    unsigned before = lookups;
    CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0 && count_cmd(FAKE_UPLOAD) == 0 && lookups == before);
    /* a missing texture is skipped (dummy set), never fatal */
    scene(dl, 7);
    CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    CHECK(st.frames == 3 && st.texture_uploads == 1 && st.texture_misses == 1 && st.textures == 1 && !st.display_claimed);
    CHECK(st.device_bytes == fake.memory_bytes);
    /* frames with more instances than the buffer holds are truncated */
    DrawList *big = dl_create(DL_DEFAULT_INSTANCES + 100u, 16);
    CHECK(big);
    for (unsigned i = 0; i < DL_DEFAULT_INSTANCES + 50u; ++i)
        dl_rect(big, dl_make_rect((float)(i % 1900u), (float)(i % 1000u), 4, 4), dl_rgb(0xffffff));
    CHECK(draw_vk_frame(vk, big, NULL, 0) == 0);
    draw_vk_stats(vk, &st);
    CHECK(st.dropped_instances == 50);
    dl_destroy(big);
    draw_vk_texture_forget(vk, DL_TEXTURE_NONE);
    draw_vk_stats(vk, &st);
    CHECK(st.textures == 0 && st.texture_bytes == 0);
    memory_free(pixels);
    dl_destroy(dl);
    draw_vk_shutdown(vk);
    clean();
    printf("{\"ok\":true,\"runs\":%u,\"cold_images\":%u,\"created_during_recording\":%u,"
           "\"cold_fence_waits\":%u,\"cold_submits\":%u,\"cold_idle_waits\":%u}\n",
           runs, images, recorded_images, waits, submits, idle);
}

static void scenario_selftest(void)
{
    /* The fake does not rasterise: its readback differs from draw_cpu, so the
     * self-test must reject the device and release everything. */
    FontAtlas *atlas = font_atlas_create();
    CHECK(atlas);
    uint64_t atlas_bytes = managed();
    DrawVk *vk = (DrawVk *)1;
    DrawVkConfig c = {.get_instance_proc_addr = gipa(), .atlas = atlas, .offscreen = 0};
    CHECK(draw_vk_init(&vk, &c) == -1 && errno == EIO && vk == NULL);
    int stage = 0, result = 1;
    draw_vk_last_error(&stage, &result);
    CHECK(stage == DRAW_VK_STAGE_SELFTEST && result == 0);
    CHECK(!fake.videoout_opened && !draw_vk_display_claimed());
    CHECK(fake_live_total() == 0 && fake.memory_bytes == 0 && managed() == atlas_bytes);
    font_atlas_destroy(atlas);
    clean();
    /* the atlas upload: R8, size of the atlas */
    printf("{\"ok\":true}\n");
}

static void scenario_display(void)
{
    DrawVk *vk = NULL;
    DrawVkConfig c = config(0);
    CHECK(draw_vk_init(&vk, &c) == 0);
    CHECK(fake.instance_extensions == 2 && fake.device_extensions == 1 && !fake.videoout_opened);
    DrawList *dl = dl_create(0, 0);
    CHECK(dl);
    scene(dl, 0);
    /* frames before the display is attached are refused */
    CHECK(draw_vk_frame(vk, dl, NULL, 0) == -1 && errno == EPERM);
    CHECK(draw_vk_present(vk) == -1 && errno == EPERM);
    CHECK(draw_vk_attach_display(vk) == 0);
    CHECK(fake.videoout_opened && draw_vk_display_claimed() && fake.chosen_mode == 3);
    CHECK(fake.swapchain_min_images == 3);
    CHECK(draw_vk_attach_display(vk) == -1 && errno == EPERM);
    for (int i = 0; i < 7; ++i) {
        CHECK(draw_vk_frame(vk, dl, NULL, 0x101010) == 0);
        CHECK(draw_vk_frame(vk, dl, NULL, 0) == -1 && errno == EPERM); /* must present first */
        CHECK(draw_vk_present(vk) == 0);
    }
    CHECK(fake.presents == 7 && fake.acquires == 7);
    uint32_t px[16];
    CHECK(draw_vk_readback(vk, px, 4, 4) == -1 && errno == EPERM);
    /* a second display owner is refused for the rest of the process */
    DrawVk *other = NULL;
    CHECK(draw_vk_init(&other, &c) == -1 && errno == EPERM && !other);
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    CHECK(st.presents == 7 && st.swapchain_images == FAKE_SWAPCHAIN_IMAGES && st.display_attached);
    dl_destroy(dl);
    draw_vk_shutdown(vk);
    CHECK(draw_vk_display_claimed()); /* VideoOut stays with RADV */
    clean();
    printf("{\"ok\":true}\n");
}

static void scenario_claim_failure(void)
{
    /* Failure after the point of no return: claimed stays 1. */
    static const struct { int no_1080; unsigned skip_calls; } cases[] = {{1, 0}};
    (void)cases;
    DrawVk *vk = NULL;
    DrawVkConfig c = config(0);
    fake.no_1080 = 1;
    CHECK(draw_vk_init(&vk, &c) == 0);
    CHECK(draw_vk_attach_display(vk) == -1 && errno == ENODEV);
    CHECK(draw_vk_display_claimed() && fake.videoout_opened);
    int stage = 0, result = 0;
    draw_vk_last_error(&stage, &result);
    CHECK(stage == DRAW_VK_STAGE_MODE);
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    CHECK(st.display_claimed && !st.display_attached);
    draw_vk_shutdown(vk);
    clean();
    printf("{\"ok\":true}\n");
}

static void scenario_cpu_frame(void)
{
    DrawVk *vk = NULL;
    DrawVkConfig c = config(1);
    c.width = 64;
    c.height = 36;
    CHECK(draw_vk_init(&vk, &c) == 0);
    uint32_t *pixels = memory_calloc(64u * 36u, 4);
    CHECK(pixels);
    for (unsigned i = 0; i < 64u * 36u; ++i)
        pixels[i] = 0xff000000u | i;
    CHECK(draw_vk_frame_pixels(vk, pixels, 64, 36, 0) == 0);
    CHECK(count_cmd(FAKE_UPLOAD) == 1 && fake.last_upload_bytes == 64u * 36u * 4u &&
          !memcmp(fake.last_upload, pixels, 64u * 36u * 4u));
    CHECK(count_cmd(FAKE_DRAW) == 1 && count_cmd(FAKE_READBACK) == 1);
    /* stride: rows are packed tightly into the staging buffer */
    uint32_t *wide = memory_calloc(80u * 36u, 4);
    CHECK(wide);
    for (unsigned y = 0; y < 36; ++y)
        memcpy(wide + y * 80u, pixels + y * 64u, 64u * 4u);
    CHECK(draw_vk_frame_pixels(vk, wide, 64, 36, 80) == 0 && !memcmp(fake.last_upload, pixels, 64u * 36u * 4u));
    CHECK(draw_vk_frame_pixels(vk, wide, 64, 36, 10) == -1 && errno == EINVAL);
    CHECK(draw_vk_frame_pixels(vk, NULL, 64, 36, 0) == -1 && errno == EINVAL);
    /* a different size recreates the frame texture */
    CHECK(draw_vk_frame_pixels(vk, wide, 80, 36, 0) == 0);
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    CHECK(st.cpu_frames == 3);
    memory_free(wide);
    memory_free(pixels);
    draw_vk_shutdown(vk);
    clean();
    printf("{\"ok\":true}\n");
}

static void scenario_lru(void)
{
    DrawVk *vk = NULL;
    DrawVkConfig c = config(1);
    c.width = 192;
    c.height = 108;
    c.texture_budget = 4u * 65536u; /* fake image allocations are 64 KiB aligned: 4 textures */
    CHECK(draw_vk_init(&vk, &c) == 0);
    DrawList *dl = dl_create(0, 0);
    CHECK(dl);
    DrawCpuSources sources = {NULL, lookup, NULL};
    for (uint32_t frame = 0; frame < 20; ++frame) {
        dl_reset(dl);
        for (uint32_t k = 0; k < 2; ++k)
            dl_image(dl, 100u + frame * 2u + k, dl_make_rect(10.0f + 100.0f * (float)k, 10, 64, 64),
                     dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffff), 0);
        CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
        DrawVkStats st;
        draw_vk_stats(vk, &st);
        CHECK(st.texture_bytes <= c.texture_budget && st.textures <= 4);
    }
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    CHECK(st.texture_uploads == 40 && st.texture_evictions == 36 && st.texture_misses == 0);
    /* a frame needing more than the budget: textures of the frames in flight
     * are never evicted, the rest is skipped and retried later */
    dl_reset(dl);
    for (uint32_t k = 0; k < 6; ++k)
        dl_image(dl, 1000u + k, dl_make_rect(10.0f * (float)k, 10, 64, 64), dl_make_rect(0, 0, 1, 1),
                 dl_rgb(0xffffff), 0);
    CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
    draw_vk_stats(vk, &st);
    CHECK(st.texture_misses >= 2 && st.texture_bytes <= c.texture_budget);
    dl_destroy(dl);
    draw_vk_shutdown(vk);
    clean();
    printf("{\"ok\":true,\"evictions\":%u}\n", st.texture_evictions);
}

static int find_event(int event, int result, int *error);

/* Item 60 step 5: the texture budget follows the free direct memory (injected), 32..96 MiB, and the
 * LRU keeps the cache inside a budget chosen that way. */
static void scenario_budget(void)
{
    const uint64_t mib = 1u << 20;
    CHECK(draw_vk_texture_budget(0) == DRAW_VK_TEXTURE_BUDGET);
    CHECK(draw_vk_texture_budget(1) == DRAW_VK_TEXTURE_BUDGET_MIN);
    CHECK(draw_vk_texture_budget(512u * mib) == 32u * mib);       /* 16 MiB -> MIN */
    CHECK(draw_vk_texture_budget(2048u * mib) == 64u * mib);
    CHECK(draw_vk_texture_budget(3000u * mib) == 93u * mib);      /* 93.75 rounded down to MiB */
    CHECK(draw_vk_texture_budget(12288u * mib) == 96u * mib);     /* MAX */
    CHECK(draw_vk_texture_budget(UINT64_MAX) == DRAW_VK_TEXTURE_BUDGET_MAX);
    DrawVk *vk = NULL;
    DrawVkConfig c = config(1);
    c.width = 192;
    c.height = 108;
    DrawVkStats st;
    CHECK(draw_vk_init(&vk, &c) == 0); /* host: no direct memory query -> the old 64 MiB */
    draw_vk_stats(vk, &st);
    CHECK(st.texture_budget == DRAW_VK_TEXTURE_BUDGET && st.direct_free == 0 && st.texture_oom == 0);
    draw_vk_shutdown(vk);
    c.direct_free = 3000u * mib;
    c.texture_budget = 5u * mib;      /* an explicit budget wins over the rule */
    CHECK(draw_vk_init(&vk, &c) == 0);
    draw_vk_stats(vk, &st);
    CHECK(st.texture_budget == 5u * mib && st.direct_free == 3000u * mib);
    draw_vk_shutdown(vk);
    c.texture_budget = 0;
    c.direct_free = 600u * mib;       /* little free direct memory: the minimum, 512 fake textures */
    CHECK(draw_vk_init(&vk, &c) == 0);
    draw_vk_stats(vk, &st);
    CHECK(st.texture_budget == DRAW_VK_TEXTURE_BUDGET_MIN);
    DrawList *dl = dl_create(0, 0);
    CHECK(dl);
    DrawCpuSources sources = {NULL, lookup, NULL};
    for (uint32_t frame = 0; frame < 300; ++frame) {
        dl_reset(dl);
        for (uint32_t k = 0; k < 2; ++k)
            dl_image(dl, 100u + frame * 2u + k, dl_make_rect(10.0f + 100.0f * (float)k, 10, 64, 64),
                     dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffff), 0);
        CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
        draw_vk_stats(vk, &st);
        CHECK(st.texture_bytes <= DRAW_VK_TEXTURE_BUDGET_MIN && st.textures <= 512);
    }
    CHECK(st.texture_uploads == 600 && st.texture_evictions == 600 - 512 && st.texture_misses == 0);
    CHECK(st.texture_bytes == DRAW_VK_TEXTURE_BUDGET_MIN);
    dl_destroy(dl);
    draw_vk_shutdown(vk);
    clean();
    printf("{\"ok\":true,\"evictions\":%u}\n", st.texture_evictions);
}

/* Item 60 step 5: the fake driver runs out of device memory for textures. The budget drops to half of
 * the cache, LRU textures (not those of frames in flight) are freed, the texture is retried in the same
 * frame (also when the frames in flight still exceed the new budget), ui.renderer 13 reports the budget
 * only when it changes; with nothing to free the texture is a miss, no new texture is tried for
 * DRAW_VK_OOM_BACKOFF_FRAMES frames and the frame still succeeds. The budget regrows after
 * DRAW_VK_OOM_REGROW_FRAMES quiet frames. Nothing leaks. */
static void scenario_oom(void)
{
    const uint64_t tex = 65536u; /* fake image allocations are 64 KiB aligned */
    DrawVk *vk = NULL;
    DrawVkConfig c = config(1);
    c.width = 192;
    c.height = 108;
    c.direct_free = 2048u << 20; /* rule: 64 MiB = 1024 textures, more than the device holds */
    CHECK(draw_vk_init(&vk, &c) == 0);
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    CHECK(st.texture_budget == 64u << 20);
    fake.memory_limit = fake.memory_bytes + 300u * tex; /* the device fits 300 textures */
    event_count = 0;
    DrawList *dl = dl_create(0, 0);
    CHECK(dl);
    DrawCpuSources sources = {NULL, lookup, NULL};
    uint32_t frame;
    for (frame = 0; frame < 400; ++frame) {
        dl_reset(dl);
        for (uint32_t k = 0; k < 2; ++k)
            dl_image(dl, 100u + frame * 2u + k, dl_make_rect(10.0f + 100.0f * (float)k, 10, 64, 64),
                     dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffff), 0);
        CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
        draw_vk_stats(vk, &st);
        CHECK(st.texture_bytes <= st.texture_budget);
    }
    /* first OOM at 300 cached textures (18.75 MiB): budget 9.375 MiB = 150 textures, no OOM after */
    CHECK(fake.oom_failures == 1 && st.texture_oom == 1 && st.texture_misses == 0);
    CHECK(st.texture_budget == 300u * tex / 2u && st.texture_uploads == 800);
    CHECK(st.textures <= 150 && st.textures >= 148);
    int error = 0;
    CHECK(find_event(DIAG_UI_RENDERER, DRAW_VK_DIAG_TEXTURES, &error) && error == -9 && event_count == 1);
    /* nothing left to free: only textures of this frame and the frames in flight, budget at the floor */
    draw_vk_texture_forget(vk, DL_TEXTURE_NONE);
    fake.memory_limit = fake.memory_bytes + 2u * tex; /* two textures fit, the third does not */
    event_count = 0;
    dl_reset(dl);
    for (uint32_t k = 0; k < 4; ++k)
        dl_image(dl, 5000u + k, dl_make_rect(10.0f * (float)k, 10, 64, 64), dl_make_rect(0, 0, 1, 1),
                 dl_rgb(0xffffff), 0);
    unsigned refused = fake.oom_failures;
    CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0); /* never fatal */
    draw_vk_stats(vk, &st);
    /* the third texture hits OOM, the fourth is not even tried (back-off) */
    CHECK(st.texture_misses == 2 && st.texture_oom == 2 && st.textures == 2 && fake.oom_failures == refused + 1);
    CHECK(st.texture_budget == DRAW_VK_TEXTURE_BUDGET_FLOOR);
    CHECK(find_event(DIAG_UI_RENDERER, DRAW_VK_DIAG_TEXTURES, &error) && error == -8 && event_count == 1);
    /* memory stays short for 2 back-off periods: one driver attempt per period, the same budget is
     * not reported again (was: one event and two refused allocations per frame) */
    for (uint32_t i = 0; i < 2u * DRAW_VK_OOM_BACKOFF_FRAMES; ++i)
        CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
    draw_vk_stats(vk, &st);
    CHECK(event_count == 1 && st.texture_oom == 4 && fake.oom_failures == refused + 3 && st.textures == 2);
    CHECK(st.texture_misses == 2u + 2u * 2u * DRAW_VK_OOM_BACKOFF_FRAMES);
    /* memory back: the next frame after the back-off retries the missing textures */
    fake.memory_limit = 0;
    uint32_t misses = st.texture_misses;
    for (uint32_t i = 0; i <= DRAW_VK_OOM_BACKOFF_FRAMES && st.textures < 4; ++i) {
        CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
        draw_vk_stats(vk, &st);
    }
    CHECK(st.textures == 4 && st.texture_misses <= misses + 2u * DRAW_VK_OOM_BACKOFF_FRAMES);
    /* draw_vk_texture_forget ends the back-off at once */
    draw_vk_texture_forget(vk, DL_TEXTURE_NONE);
    fake.memory_limit = fake.memory_bytes + 2u * tex;
    CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
    draw_vk_stats(vk, &st);
    CHECK(st.textures == 2 && st.texture_oom == 5);
    draw_vk_texture_forget(vk, DL_TEXTURE_NONE);
    fake.memory_limit = 0;
    CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
    draw_vk_stats(vk, &st);
    CHECK(st.textures == 4 && event_count == 1);
    /* no OOM for DRAW_VK_OOM_REGROW_FRAMES: the budget doubles back towards the one at init */
    for (uint32_t i = 0; i < DRAW_VK_OOM_REGROW_FRAMES; ++i)
        CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
    draw_vk_stats(vk, &st);
    CHECK(st.texture_budget == 2u * DRAW_VK_TEXTURE_BUDGET_FLOOR);
    for (uint32_t i = 0; i < 3u * DRAW_VK_OOM_REGROW_FRAMES; ++i)
        CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
    draw_vk_stats(vk, &st);
    CHECK(st.texture_budget == 64u << 20);
    uint32_t oom = st.texture_oom;
    dl_destroy(dl);
    draw_vk_shutdown(vk);
    clean();

    /* OOM while the frames in flight hold more than the new budget: make_room cannot reach it, but the
     * LRU textures it did free make room in the driver, so the texture is retried and uploaded */
    c.direct_free = 0;
    c.texture_budget = 0;
    CHECK(draw_vk_init(&vk, &c) == 0);
    dl = dl_create(0, 0);
    CHECK(dl);
    /* frames 0-2: 150 old textures; frame 3: 100 (in flight at frame 4); frame 4: 100 more + 1 new.
     * The new one hits OOM: 351 cached -> budget 175, freeing the 150 old leaves 200 in flight */
    for (uint32_t phase = 0; phase < 5; ++phase) {
        dl_reset(dl);
        uint32_t base = phase < 3 ? 7000u + phase * 50u : 8000u + phase * 1000u, count = phase < 3 ? 50u : 100u;
        for (uint32_t k = 0; k < count; ++k)
            dl_image(dl, base + k, dl_make_rect((float)(k % 20u) * 9.0f, (float)(k / 20u) * 9.0f, 8, 8),
                     dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffff), 0);
        if (phase == 4) {
            dl_image(dl, 20000u, dl_make_rect(180, 100, 8, 8), dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffff), 0);
            fake.memory_limit = fake.memory_bytes + 100u * tex; /* the new texture only fits once old ones go */
        }
        CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
    }
    fake.memory_limit = 0;
    draw_vk_stats(vk, &st);
    CHECK(st.texture_oom == 1 && st.texture_misses == 0 && st.textures == 201 && st.texture_evictions == 150);
    CHECK(st.texture_budget == 350u * tex / 2u);
    dl_destroy(dl);
    draw_vk_shutdown(vk);
    clean();
    printf("{\"ok\":true,\"oom\":%u,\"budget_mib\":%llu}\n", oom,
           (unsigned long long)(st.texture_budget >> 20));
}

static void scenario_invalid(void)
{
    DrawVk *vk = (DrawVk *)1;
    DrawVkConfig c = config(1);
    CHECK(draw_vk_init(NULL, &c) == -1 && errno == EINVAL);
    CHECK(draw_vk_init(&vk, NULL) == -1 && errno == EINVAL);
    c.max_instances = DL_INSTANCE_LIMIT + 1u;
    CHECK(draw_vk_init(&vk, &c) == -1 && errno == EINVAL);
    c = config(1);
    c.width = 8;
    c.height = 8;
    CHECK(draw_vk_init(&vk, &c) == -1 && errno == EINVAL);
    c = config(1);
    c.get_instance_proc_addr = NULL; /* no RADV linked on the host */
    CHECK(draw_vk_init(&vk, &c) == -1 && errno == EINVAL && vk == NULL);
    fake.missing = "vkCmdDraw";
    c = config(1);
    CHECK(draw_vk_init(&vk, &c) == -1 && errno == ENODEV);
    fake.missing = NULL;
    fake.no_device = 1;
    CHECK(draw_vk_init(&vk, &c) == -1 && errno == ENODEV);
    fake.no_device = 0;
    fake.old_api = 1;
    CHECK(draw_vk_init(&vk, &c) == -1 && errno == ENODEV);
    fake.old_api = 0;
    fake.no_display = 1;
    c = config(0);
    CHECK(draw_vk_init(&vk, &c) == -1 && errno == ENODEV);
    int stage;
    draw_vk_last_error(&stage, NULL);
    CHECK(stage == DRAW_VK_STAGE_INSTANCE);
    fake.no_display = 0;
    CHECK(draw_vk_frame(NULL, NULL, NULL, 0) == -1 && errno == EINVAL);
    CHECK(draw_vk_present(NULL) == -1 && errno == EINVAL);
    CHECK(draw_vk_attach_display(NULL) == -1 && errno == EINVAL);
    CHECK(draw_vk_readback(NULL, NULL, 0, 0) == -1 && errno == EINVAL);
    draw_vk_shutdown(NULL);
    c = config(1);
    CHECK(draw_vk_init(&vk, &c) == 0);
    CHECK(draw_vk_attach_display(vk) == -1 && errno == EPERM); /* offscreen instance */
    CHECK(draw_vk_frame(vk, NULL, NULL, 0) == -1 && errno == EINVAL);
    uint32_t px[4];
    CHECK(draw_vk_readback(vk, px, 1920, 1080) == -1 && errno == EPERM); /* nothing drawn yet */
    draw_vk_shutdown(vk);
    clean();
    printf("{\"ok\":true}\n");
}

/* Every fallible call fails once in turn: init, display, frames and the CPU
 * frame path must fail cleanly (no live object, no budget bytes), and the
 * display claim must follow the point of no return. */
static void scenario_sweep(void)
{
    FontAtlas *atlas = font_atlas_create();
    CHECK(atlas);
    uint64_t base = managed();
    uint32_t *pixels = memory_calloc(1920u * 1080u, 4);
    CHECK(pixels);
    base = managed();
    DrawList *dl = dl_create(0, 0);
    CHECK(dl);
    base = managed();
    unsigned completed = 0, failures = 0, claimed_failures = 0, tolerated = 0, n;
    for (n = 1; n < 2000u && !completed; ++n) {
        fake_reset();
        draw_vk_test_reset();
        fake.fail_at = n;
        DrawVk *vk = NULL;
        DrawVkConfig c = {.get_instance_proc_addr = gipa(), .atlas = atlas, .skip_selftest = 1};
        int rc = draw_vk_init(&vk, &c);
        if (!rc)
            rc = draw_vk_attach_display(vk);
        DrawCpuSources sources = {atlas, lookup, NULL};
        for (int f = 0; !rc && f < 3; ++f) {
            scene(dl, 200u + (uint32_t)f);
            rc = draw_vk_frame(vk, dl, &sources, 0);
            if (!rc)
                rc = draw_vk_present(vk);
        }
        if (!rc)
            rc = draw_vk_frame_pixels(vk, pixels, 1920, 1080, 0);
        if (!rc)
            rc = draw_vk_present(vk);
        int injected = fake.calls >= n;
        DrawVkStats st;
        draw_vk_stats(vk, &st);
        if (!rc && injected) {
            /* only a texture upload may fail without failing the frame */
            CHECK(st.texture_misses > 0);
            ++tolerated;
        } else if (rc) {
            CHECK(injected);
            CHECK(errno != 0);
            ++failures;
            if (draw_vk_display_claimed())
                ++claimed_failures;
            /* the claim is set exactly when VideoOut was opened */
            CHECK(draw_vk_display_claimed() == fake.videoout_opened);
        } else {
            CHECK(!injected);
            completed = 1;
        }
        draw_vk_shutdown(vk);
        CHECK(fake_live_total() == 0 && fake.memory_bytes == 0 && managed() == base);
    }
    CHECK(completed && failures + tolerated == n - 2u && claimed_failures > 0 && tolerated > 0);
    dl_destroy(dl);
    memory_free(pixels);
    font_atlas_destroy(atlas);
    clean();
    printf("{\"ok\":true,\"failed_runs\":%u,\"tolerated\":%u,\"claimed_failures\":%u}\n", failures, tolerated,
           claimed_failures);
}

static int find_event(int event, int result, int *error)
{
    for (unsigned i = 0; i < event_count; ++i)
        if (events[i][0] == event && events[i][1] == result) {
            if (error)
                *error = events[i][2];
            return 1;
        }
    return 0;
}

static void scenario_probe(void)
{
    GpuProbeConfig c = {.max_frames = 5, .cpu_frames = 2, .get_instance_proc_addr = gipa(), .build = "test"};
    GpuProbeReport r;
    /* The fake cannot pass the self-test: the probe must stop before the
     * point of no return and report it. */
    CHECK(gpu_probe_run(&c, &r) == -1 && errno == EIO);
    CHECK(r.failed_stage == DRAW_VK_STAGE_SELFTEST && !r.display_claimed && !draw_vk_display_claimed());
    int error = 0;
    CHECK(find_event(DIAG_GPU_FAILED, DRAW_VK_STAGE_SELFTEST, &error) && error == -EIO);
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_START, NULL) && find_event(DIAG_GPU_STAGE, GPU_PROBE_DONE, &error) &&
          error == 1);
    clean();
    printf("{\"ok\":true,\"events\":%u}\n", event_count);
}

static void scenario_probe_device(void)
{
    /* Device creation fails: probe returns -1, nothing claimed. */
    fake.fail_at = 4; /* EnumerateInstanceExtensionProperties x2, CreateInstance, EnumeratePhysicalDevices */
    GpuProbeConfig c = {.max_frames = 2, .get_instance_proc_addr = gipa()};
    GpuProbeReport r;
    CHECK(gpu_probe_run(&c, &r) == -1);
    CHECK(r.failed_stage == DRAW_VK_STAGE_PHYSICAL && r.vk_result == VK_ERROR_OUT_OF_DEVICE_MEMORY);
    CHECK(!draw_vk_display_claimed());
    clean();
    printf("{\"ok\":true}\n");
}

static void scenario_probe_ok(void)
{
    GpuProbeConfig c = {.max_frames = 5, .cpu_frames = 2, .get_instance_proc_addr = gipa(), .skip_selftest = 1,
                        .build = "abc"};
    GpuProbeReport r;
    CHECK(gpu_probe_run(&c, &r) == 0);
    CHECK(r.frames == 5 && r.cpu_frames == 2 && r.display_claimed && r.swapchain_images == FAKE_SWAPCHAIN_IMAGES);
    CHECK(fake.presents == 9 && fake.uploads >= 4 && r.scratch_frames == 2);
    CHECK(r.cpu_raster_p95_us > 0 && r.cpu_raster_p95_us <= r.cpu_frame_p95_us);
    CHECK(r.scratch_raster_p95_us > 0 && r.scratch_raster_p95_us <= r.scratch_frame_p95_us);
    int error = -1;
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_FRAMES, &error) && error == 5);
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_CPU_FRAMES, &error) && error == 2);
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_TEXTURES, &error) && error == 2);
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_SCRATCH_FRAMES, &error) && error == 2);
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_CPU_RASTER_P95, &error) && error == (int)r.cpu_raster_p95_us);
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_SCRATCH_RASTER_P95, &error) && error == (int)r.scratch_raster_p95_us);
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_SCRATCH_FRAME_P95, &error) && error == (int)r.scratch_frame_p95_us);
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_SCRATCH_FRAME_MAX, &error) && error == (int)r.scratch_frame_max_us);
    CHECK(find_event(DIAG_UI_RENDERER, 1, NULL) && find_event(DIAG_GPU_STAGE, GPU_PROBE_DONE, &error) && error == 0);
    CHECK(!find_event(DIAG_GPU_FAILED, DRAW_VK_STAGE_FRAME, NULL));
    for (unsigned i = 0; i < event_count; ++i) /* receiver range: result 0..1e6 */
        CHECK(events[i][1] >= 0 && events[i][1] <= 1000000);
    clean();
    printf("{\"ok\":true,\"events\":%u}\n", event_count);
}

static void scenario_probe_claimed(void)
{
    fake.no_1080 = 1;
    GpuProbeConfig c = {.max_frames = 5, .get_instance_proc_addr = gipa(), .skip_selftest = 1};
    GpuProbeReport r;
    CHECK(gpu_probe_run(&c, &r) == 1);
    CHECK(r.display_claimed && r.failed_stage == DRAW_VK_STAGE_MODE && r.frames == 0);
    int error = 0;
    CHECK(find_event(DIAG_GPU_FAILED, DRAW_VK_STAGE_MODE, &error) && error == VK_ERROR_FORMAT_NOT_SUPPORTED);
    CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_DONE, &error) && error == 1);
    clean();
    printf("{\"ok\":true}\n");
}

static void scenario_scene(void)
{
    /* The probe scene is valid for every frame and renders on the CPU. */
    FontAtlas *atlas = font_atlas_create();
    DrawList *dl = dl_create(0, 0);
    uint32_t *pixels = memory_calloc(480u * 270u, 4);
    CHECK(atlas && dl && pixels);
    DrawCpuTarget target;
    CHECK(draw_cpu_target(&target, pixels, 480, 270, 0) == 0);
    DrawCpuSources sources = {atlas, gpu_probe_lookup, NULL};
    uint32_t instances = 0, runs = 0;
    for (unsigned frame = 0; frame < 240; frame += 7) {
        dl_reset(dl);
        CHECK(gpu_probe_scene(dl, atlas, frame, "0123456789ab") == 0);
        DrawCpuStats st;
        CHECK(draw_cpu_render(dl, &target, &sources, NULL, &st) == 0);
        CHECK(st.invalid == 0 && st.missing_textures == 0 && st.drawn > 20);
        dl_instances(dl, &instances);
        dl_runs(dl, &runs);
    }
    CHECK(gpu_probe_scene(NULL, atlas, 0, NULL) == -1 && errno == EINVAL);
    dl_reset(dl);
    CHECK(gpu_probe_scene(dl, NULL, 3, NULL) == 0);
    DlTexture t;
    CHECK(gpu_probe_lookup(NULL, 1, &t) == -1 && gpu_probe_lookup(NULL, 0x50000001u, NULL) == -1);
    memory_free(pixels);
    dl_destroy(dl);
    font_atlas_destroy(atlas);
    clean();
    printf("{\"ok\":true,\"instances\":%u,\"runs\":%u}\n", instances, runs);
}

/* ---- verifier additions ---- */

/* A failed attach (any step, before or after the claim) releases its partial
 * surface/swapchain/views/semaphores; a retry then succeeds and draws. */
static void scenario_attach_retry(void)
{
    unsigned retried = 0, claimed = 0, k;
    int completed = 0;
    for (k = 1; k < 64u && !completed; ++k) {
        fake_reset();
        draw_vk_test_reset();
        DrawVk *vk = NULL;
        DrawVkConfig c = config(0);
        CHECK(draw_vk_init(&vk, &c) == 0);
        fake.fail_at = fake.calls + k;
        if (draw_vk_attach_display(vk) == 0) {
            CHECK(fake.calls < fake.fail_at);
            fake.fail_at = 0;
            completed = 1;
        } else {
            CHECK(errno != 0);
            claimed += draw_vk_display_claimed() != 0;
            DrawVkStats st;
            draw_vk_stats(vk, &st);
            CHECK(!st.display_attached);
            fake.fail_at = 0;
            CHECK(draw_vk_attach_display(vk) == 0);
            ++retried;
        }
        DrawList *dl = dl_create(0, 0);
        CHECK(dl);
        scene(dl, 0);
        CHECK(draw_vk_frame(vk, dl, NULL, 0) == 0 && draw_vk_present(vk) == 0);
        dl_destroy(dl);
        draw_vk_shutdown(vk);
        clean();
    }
    CHECK(completed && retried >= 5 && claimed >= 4);
    printf("{\"ok\":true,\"retried\":%u,\"claimed\":%u}\n", retried, claimed);
}

/* One failure anywhere in the frame phase (acquire, record, submit, present,
 * CPU frame upload) must leave the swapchain and its semaphores usable: the
 * following frames succeed and nothing leaks. */
static void scenario_recover(void)
{
    uint32_t *pixels = memory_calloc(64u * 36u, 4);
    CHECK(pixels);
    uint64_t base = managed();
    static const VkResult results[] = {VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_OUT_OF_DATE_KHR};
    unsigned failed_runs = 0, total = 0;
    for (unsigned variant = 0; variant < 2; ++variant) {
        int completed = 0;
        for (unsigned k = 1; k < 400u && !completed; ++k) {
            fake_reset();
            draw_vk_test_reset();
            DrawVk *vk = NULL;
            DrawVkConfig c = config(0);
            CHECK(draw_vk_init(&vk, &c) == 0 && draw_vk_attach_display(vk) == 0);
            DrawList *dl = dl_create(0, 0);
            CHECK(dl);
            DrawCpuSources sources = {NULL, lookup, NULL};
            fake.fail_result = results[variant];
            fake.fail_at = fake.calls + k;
            unsigned failures = 0, after = 0;
            for (unsigned f = 0; f < 16u && (f < 8u || (failures && after < 3u)); ++f) {
                int rc;
                if (f % 3 == 2) {
                    rc = draw_vk_frame_pixels(vk, pixels, 64, 36, 0);
                } else {
                    scene(dl, 300u + f);
                    rc = draw_vk_frame(vk, dl, &sources, 0);
                }
                if (!rc)
                    rc = draw_vk_present(vk);
                if (rc)
                    ++failures;
                else if (failures)
                    ++after;
            }
            int injected = fake.calls >= fake.fail_at;
            CHECK(failures <= 1);
            CHECK(!failures || (injected && after >= 3));
            failed_runs += failures;
            if (!injected)
                completed = 1;
            ++total;
            dl_destroy(dl);
            draw_vk_shutdown(vk);
            CHECK(fake_live_total() == 0 && fake.memory_bytes == 0 && managed() == base);
        }
        CHECK(completed);
    }
    memory_free(pixels);
    clean();
    CHECK(failed_runs > 20);
    printf("{\"ok\":true,\"runs\":%u,\"failed_runs\":%u}\n", total, failed_runs);
}

/* A frame drawn but not presented is handed to the presentation engine at
 * shutdown (no acquired image or signalled semaphore is destroyed). */
static void scenario_shutdown_pending(void)
{
    DrawVk *vk = NULL;
    DrawVkConfig c = config(0);
    CHECK(draw_vk_init(&vk, &c) == 0 && draw_vk_attach_display(vk) == 0);
    DrawList *dl = dl_create(0, 0);
    CHECK(dl);
    scene(dl, 0);
    CHECK(draw_vk_frame(vk, dl, NULL, 0) == 0);
    CHECK(fake.presents == 0);
    draw_vk_shutdown(vk);
    CHECK(fake.presents == 1);
    dl_destroy(dl);
    clean();
    printf("{\"ok\":true}\n");
}

static uint32_t *big_pixels;

static int big_lookup(void *context, uint32_t texture, DlTexture *out)
{
    (void)context;
    if (texture == 1u || texture == 3u) { /* full-HD background: 8 294 400 B, fits the staging */
        *out = (DlTexture){big_pixels, 1920, 1080, 1920 * 4, DL_TEXTURE_RGBA8};
        return 0;
    }
    if (texture == 2u) { /* 2048x2048: larger than the per-slot staging */
        *out = (DlTexture){big_pixels, 2048, 2048, 2048 * 4, DL_TEXTURE_RGBA8};
        return 0;
    }
    return -1;
}

static void scenario_big_texture(void)
{
    big_pixels = memory_calloc(2048u * 2048u, 4);
    CHECK(big_pixels);
    DrawVk *vk = NULL;
    DrawVkConfig c = config(1);
    c.width = 192;
    c.height = 108;
    CHECK(draw_vk_init(&vk, &c) == 0);
    DrawList *dl = dl_create(0, 0);
    CHECK(dl);
    DrawCpuSources sources = {NULL, big_lookup, NULL};
    dl_image(dl, 1u, dl_make_rect(0, 0, 1920, 1080), dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffff), 0);
    CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0);
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    CHECK(st.texture_uploads == 1 && st.texture_misses == 0 && fake.last_upload_bytes == 1920u * 1080u * 4u);
    dl_reset(dl);
    dl_image(dl, 2u, dl_make_rect(0, 0, 100, 100), dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffff), 0);
    CHECK(draw_vk_frame(vk, dl, &sources, 0) == 0); /* skipped, never fatal */
    draw_vk_stats(vk, &st);
    CHECK(st.texture_uploads == 1 && st.texture_misses == 1);
    dl_destroy(dl);
    draw_vk_shutdown(vk);
    memory_free(big_pixels);
    clean();
    printf("{\"ok\":true}\n");
}

static void scenario_upload_retry(void)
{
    big_pixels = memory_calloc(1920u * 1080u, 4);
    CHECK(big_pixels);
    DrawVk *vk = NULL;
    DrawVkConfig c = config(1);
    c.width = 192;
    c.height = 108;
    CHECK(!draw_vk_init(&vk, &c));
    DrawList *dl = dl_create(0, 0);
    CHECK(dl);
    DrawCpuSources sources = {NULL, big_lookup, NULL};
    DlRect dst = dl_make_rect(10, 10, 100, 100), uv = dl_make_rect(0, 0, 1, 1);
    dl_image(dl, 1u, dst, uv, dl_rgb(0xffffff), 0);
    dl_image(dl, 3u, dst, uv, dl_rgb(0xffffff), 0);
    dl_image(dl, 1u, dst, uv, dl_rgb(0xffffff), 0);
    unsigned calls = fake.calls;
    CHECK(!draw_vk_frame(vk, dl, &sources, 0));
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    CHECK(st.texture_uploads == 1 && st.texture_upload_pending && count_cmd(FAKE_UPLOAD) == 1);
    /* Different fresh slot, one new image again. Fail the same final call (submit). */
    fake.fail_at = fake.calls + (fake.calls - calls);
    CHECK(draw_vk_frame(vk, dl, &sources, 0) == -1);
    draw_vk_stats(vk, &st);
    CHECK(st.textures == 1 && st.texture_uploads == 1 && count_cmd(FAKE_UPLOAD) == 1);
    CHECK(!draw_vk_frame(vk, dl, &sources, 0));
    draw_vk_stats(vk, &st);
    CHECK(st.textures == 2 && st.texture_uploads == 2 && !st.texture_upload_pending && count_cmd(FAKE_UPLOAD) == 1);
    CHECK(!draw_vk_frame(vk, dl, &sources, 0) && count_cmd(FAKE_UPLOAD) == 0);
    dl_destroy(dl);
    draw_vk_shutdown(vk);
    memory_free(big_pixels);
    clean();
    printf("{\"ok\":true}\n");
}

/* Every fallible call of a probe run fails once in turn. Before the claim the
 * probe returns -1, after it 1; a GPU frame failure after the claim still runs
 * the CPU-raster/Vulkan-present phase; nothing leaks. */
static void scenario_probe_sweep(void)
{
    unsigned k, cpu_after_gpu_failure = 0, before = 0, after = 0;
    int completed = 0;
    for (k = 1; k < 2000u && !completed; ++k) {
        fake_reset();
        draw_vk_test_reset();
        event_count = 0;
        fake.fail_at = k;
        GpuProbeConfig c = {.max_frames = 3, .cpu_frames = 2, .get_instance_proc_addr = gipa(), .skip_selftest = 1};
        GpuProbeReport r;
        int rc = gpu_probe_run(&c, &r);
        int injected = fake.calls >= fake.fail_at;
        if (!injected) {
            CHECK(rc == 0 && r.frames == 3 && r.cpu_frames == 2 && r.scratch_frames == 2);
            completed = 1;
        } else if (rc == -1) {
            CHECK(!r.display_claimed && !draw_vk_display_claimed() && errno != 0);
            ++before;
        } else if (rc == 1) {
            CHECK(r.display_claimed && draw_vk_display_claimed());
            ++after;
            if (r.frames < 3 && (find_event(DIAG_GPU_FAILED, DRAW_VK_STAGE_FRAME, NULL) ||
                                 find_event(DIAG_GPU_FAILED, DRAW_VK_STAGE_PRESENT, NULL)) &&
                !find_event(DIAG_GPU_FAILED, DRAW_VK_STAGE_CPU_FRAME, NULL)) {
                CHECK(r.cpu_frames == 2);
                CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_CPU_FRAMES, NULL));
                if (!r.frames)
                    CHECK(find_event(DIAG_UI_RENDERER, 2, NULL));
                ++cpu_after_gpu_failure;
            }
        } else {
            CHECK(rc == 0); /* a tolerated texture failure */
        }
        CHECK(find_event(DIAG_GPU_STAGE, GPU_PROBE_DONE, NULL));
        clean();
    }
    CHECK(completed && before > 20 && after > 10 && cpu_after_gpu_failure > 5);
    printf("{\"ok\":true,\"before\":%u,\"after\":%u,\"cpu_after_gpu_failure\":%u}\n", before, after,
           cpu_after_gpu_failure);
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    fake_reset();
    const char *s = argv[1];
    if (!strcmp(s, "pure"))
        scenario_pure();
    else if (!strcmp(s, "offscreen"))
        scenario_offscreen();
    else if (!strcmp(s, "selftest"))
        scenario_selftest();
    else if (!strcmp(s, "display"))
        scenario_display();
    else if (!strcmp(s, "claim_failure"))
        scenario_claim_failure();
    else if (!strcmp(s, "cpu_frame"))
        scenario_cpu_frame();
    else if (!strcmp(s, "lru"))
        scenario_lru();
    else if (!strcmp(s, "budget"))
        scenario_budget();
    else if (!strcmp(s, "oom"))
        scenario_oom();
    else if (!strcmp(s, "invalid"))
        scenario_invalid();
    else if (!strcmp(s, "sweep"))
        scenario_sweep();
    else if (!strcmp(s, "probe"))
        scenario_probe();
    else if (!strcmp(s, "probe_device"))
        scenario_probe_device();
    else if (!strcmp(s, "probe_ok"))
        scenario_probe_ok();
    else if (!strcmp(s, "probe_claimed"))
        scenario_probe_claimed();
    else if (!strcmp(s, "scene"))
        scenario_scene();
    else if (!strcmp(s, "attach_retry"))
        scenario_attach_retry();
    else if (!strcmp(s, "recover"))
        scenario_recover();
    else if (!strcmp(s, "shutdown_pending"))
        scenario_shutdown_pending();
    else if (!strcmp(s, "big_texture"))
        scenario_big_texture();
    else if (!strcmp(s, "upload_retry"))
        scenario_upload_retry();
    else if (!strcmp(s, "probe_sweep"))
        scenario_probe_sweep();
    else
        return 2;
    return 0;
}
