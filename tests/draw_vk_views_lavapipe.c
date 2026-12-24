/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Item 60 step 3: every UI 2.0 view of tests/ui_screens_harness.c drawn by
 * draw_vk on Mesa lavapipe (Docker, scripts/radv_build.py lavapipe-views)
 * and compared with the CPU raster of the same draw list (tolerance of the
 * probe scene, docs/GPU_RENDERER.md: max <= 16, mean <= 1 level per channel).
 *
 * The harness is included as is: ui_render_begin/ui_render_cpu are renamed
 * in its translation unit only (ui_render.h is included first, its guard
 * keeps the real declarations), so every CPU frame of `views` is followed by
 * a Vulkan frame of the same list and a readback. Both frames of each view
 * are compared: the first one still animates (focus zoom, scroll), the second
 * is settled (the golden picture). Prints the harness JSON, then one line:
 * {"ok":..,"views":[{"max":..,"mean_x1000":..,"over":..,"box":[x0,y0,x1,y1],
 *  "anim_max":..,"anim_mean_x1000":..}..],..} (settled frame first; pixels
 * "over" the per-channel limit 16 and their bounding box)
 * (view names come from the harness line, same order). Optional argument: a
 * directory for the PPM pairs (cpu/gpu/diff) of views outside the tolerance.
 * LVP_NEGATIVE=1 (control run of the test): the Vulkan frames get no image
 * sources, so views with covers must fall outside the tolerance.
 * LVP_TEXTURE_BUDGET=<MiB>: a small texture budget, so the LRU evicts and
 * uploads covers again between views on a real driver. */
#include "ui_render.h"
#include <dlfcn.h>
static DrawList *lvp_begin(UiRender *render);
static int lvp_cpu(UiRender *render, uint32_t *pixels, uint32_t width, uint32_t height, const DrawCpuSources *sources);
#define ui_render_begin lvp_begin
#define ui_render_cpu lvp_cpu
#define main ui_screens_harness_main
#include "ui_screens_harness.c"
#undef main
#undef ui_render_cpu
#undef ui_render_begin

#define LVP_VIEWS 384u
_Static_assert(VIEW_TOTAL <= LVP_VIEWS, "LVP_VIEWS: room for every view of tests/ui_screens_harness.c");
#define LVP_MAX_DIFF 16u
#define LVP_MEAN_X1000 1000u
typedef struct { uint32_t max, mean, over, full_max; int32_t box[4]; } LvpView;
static DrawVk *lvp_vk;
static DrawList *lvp_list;
static uint32_t lvp_gpu[W * H], lvp_full[W * H];
static unsigned lvp_calls, lvp_failed;
static LvpView lvp_frames[2u * LVP_VIEWS]; /* [2i] animating, [2i+1] settled frame of view i */
static const char *lvp_dump;
static int lvp_negative;
static int lvp_trace = -1;
static float lvp_trace_y;

static DrawList *lvp_begin(UiRender *r) { return lvp_list = ui_render_begin(r); }

static void lvp_write(const char *kind, unsigned index, const uint32_t *px, const uint32_t *other)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%03u-%s-%s.ppm", lvp_dump, index / 2u, index & 1u ? "settled" : "anim", kind);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%u %u\n255\n", W, H);
    static unsigned char row[W * 3];
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            uint32_t p = px[y * W + x];
            if (other) { /* diff: |a-b| per channel, x8 */
                uint32_t q = other[y * W + x], d = 0;
                for (int s = 0; s < 24; s += 8) {
                    int a = (int)(p >> s & 255u), b = (int)(q >> s & 255u), v = (a > b ? a - b : b - a) * 8;
                    d |= (uint32_t)(v > 255 ? 255 : v) << s;
                }
                p = d;
            }
            row[x * 3] = (unsigned char)p; row[x * 3 + 1] = (unsigned char)(p >> 8); row[x * 3 + 2] = (unsigned char)(p >> 16);
        }
        fwrite(row, 1, sizeof(row), f);
    }
    fclose(f);
}

static int lvp_cpu(UiRender *r, uint32_t *px, uint32_t width, uint32_t height, const DrawCpuSources *sources)
{
    int rc = ui_render_cpu(r, px, width, height, sources);
    unsigned call = lvp_calls++;
    if (rc < 0 || call >= 2u * LVP_VIEWS) { ++lvp_failed; return rc; }
    LvpView *v = &lvp_frames[call];
    if (lvp_trace >= 0 && (unsigned)lvp_trace == call) { /* LVP_TRACE=<frame>: the instances over one row (debugging) */
        uint32_t n = 0, runs = 0;
        const DlInstance *in = dl_instances(lvp_list, &n);
        const DlRun *run = dl_runs(lvp_list, &runs);
        for (uint32_t k = 0; k < runs; ++k)
            for (uint32_t i = run[k].first; i < run[k].first + run[k].count; ++i) {
                const float *q = in[i].rect;
                if (q[1] > lvp_trace_y + 2 || q[1] + q[3] < lvp_trace_y - 2) continue;
                fprintf(stderr, "run %u tex %u clip %u [%g %g %g %g] inst %u shape %g rect [%.9g %.9g %.9g %.9g] params [%.9g %.9g %.9g] extra [%.9g %.9g %.9g %.9g] top [%.9g %.9g %.9g %.9g]\n",
                        k, run[k].texture, run[k].clipped, run[k].clip.x, run[k].clip.y, run[k].clip.w, run[k].clip.h, i,
                        in[i].params[3], q[0], q[1], q[2], q[3], in[i].params[0], in[i].params[1], in[i].params[2],
                        in[i].extra[0], in[i].extra[1], in[i].extra[2], in[i].extra[3], in[i].color_top[0], in[i].color_top[1], in[i].color_top[2], in[i].color_top[3]);
            }
    }
    if (draw_vk_frame(lvp_vk, lvp_list, lvp_negative ? NULL : sources, UI_COLOR_BACKGROUND) || draw_vk_present(lvp_vk) ||
        draw_vk_readback(lvp_vk, lvp_gpu, W, H)) {
        ++lvp_failed; v->max = 256; return rc;
    }
    /* the frame as a full CPU raster: ui_render_cpu redraws only the damage of the second frame */
    DrawCpuTarget full;
    uint32_t full_mean = 0;
    if (draw_cpu_target(&full, lvp_full, W, H, 0) || draw_cpu_clear(&full, UI_COLOR_BACKGROUND, NULL) ||
        draw_cpu_render(lvp_list, &full, sources, NULL, NULL)) { ++lvp_failed; return rc; }
    draw_vk_compare(px, lvp_full, (size_t)W * H, &v->full_max, &full_mean);
    draw_vk_compare(px, lvp_gpu, (size_t)W * H, &v->max, &v->mean);
    v->box[0] = v->box[1] = INT32_MAX; v->box[2] = v->box[3] = -1;
    for (uint32_t y = 0; y < H; ++y)
        for (uint32_t x = 0; x < W; ++x) {
            uint32_t a = px[y * W + x], b = lvp_gpu[y * W + x], m = 0;
            for (int s = 0; s < 24; s += 8) { uint32_t ca = a >> s & 255u, cb = b >> s & 255u, d = ca > cb ? ca - cb : cb - ca; if (d > m) m = d; }
            if (m <= LVP_MAX_DIFF) continue;
            ++v->over;
            if ((int32_t)x < v->box[0]) v->box[0] = (int32_t)x;
            if ((int32_t)y < v->box[1]) v->box[1] = (int32_t)y;
            if ((int32_t)x > v->box[2]) v->box[2] = (int32_t)x;
            if ((int32_t)y > v->box[3]) v->box[3] = (int32_t)y;
        }
    if (!v->over) v->box[0] = v->box[1] = v->box[2] = v->box[3] = 0;
    if (lvp_dump && (v->max > LVP_MAX_DIFF || v->mean > LVP_MEAN_X1000)) {
        lvp_write("cpu", call, px, NULL); lvp_write("gpu", call, lvp_gpu, NULL); lvp_write("diff", call, px, lvp_gpu);
    }
    return rc;
}

int main(int argc, char **argv)
{
    lvp_dump = argc > 1 ? argv[1] : NULL;
    lvp_negative = getenv("LVP_NEGATIVE") && !strcmp(getenv("LVP_NEGATIVE"), "1");
    if (getenv("LVP_TRACE")) { lvp_trace = atoi(getenv("LVP_TRACE")); lvp_trace_y = getenv("LVP_TRACE_Y") ? (float)atof(getenv("LVP_TRACE_Y")) : 0.0f; }
    void *loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    DrawVkGetInstanceProcAddr gipa = loader ? (DrawVkGetInstanceProcAddr)dlsym(loader, "vkGetInstanceProcAddr") : NULL;
    if (!gipa) { printf("{\"ok\":false,\"step\":\"loader\"}\n"); return 1; }
    make_covers(); make_large_covers();
    render = ui_render_create(&(UiRenderConfig){0});
    if (!render) { printf("{\"ok\":false,\"step\":\"ui_render\"}\n"); return 1; }
    DrawVkConfig config = {.get_instance_proc_addr = gipa, .atlas = ui_render_atlas(render), .offscreen = 1};
    if (getenv("LVP_TEXTURE_BUDGET")) config.texture_budget = (uint64_t)strtoul(getenv("LVP_TEXTURE_BUDGET"), NULL, 10) << 20;
    if (draw_vk_init(&lvp_vk, &config)) {
        int stage = 0, result = 0;
        draw_vk_last_error(&stage, &result);
        printf("{\"ok\":false,\"step\":\"draw_vk_init\",\"stage\":%d,\"vk_result\":%d}\n", stage, result);
        return 1;
    }
    int failed = views(NULL);
    DrawVkStats st;
    draw_vk_stats(lvp_vk, &st);
    draw_vk_shutdown(lvp_vk);
    ui_forest_prepare(&forest, UI_THEME_STEAM);
    ui_render_destroy(render);
    MemoryStats ms;
    memory_stats(&ms);
    unsigned count = lvp_calls / 2u, outside = 0;
    uint32_t worst = 0, worst_mean = 0;
    printf("{\"views\":[");
    for (unsigned i = 0; i < count && i < LVP_VIEWS; ++i) {
        const LvpView *a = &lvp_frames[2u * i], *v = &lvp_frames[2u * i + 1u];
        outside += v->max > LVP_MAX_DIFF || v->mean > LVP_MEAN_X1000 || a->max > LVP_MAX_DIFF || a->mean > LVP_MEAN_X1000;
        worst = v->max > worst ? v->max : worst; worst = a->max > worst ? a->max : worst;
        worst_mean = v->mean > worst_mean ? v->mean : worst_mean; worst_mean = a->mean > worst_mean ? a->mean : worst_mean;
        printf("%s{\"max\":%u,\"mean_x1000\":%u,\"over\":%u,\"box\":[%d,%d,%d,%d],\"anim_max\":%u,\"anim_mean_x1000\":%u,"
               "\"anim_over\":%u,\"partial_vs_full\":%u}", i ? "," : "", v->max, v->mean, v->over, v->box[0], v->box[1], v->box[2],
               v->box[3], a->max, a->mean, a->over, v->full_max > a->full_max ? v->full_max : a->full_max);
    }
    int ok = !failed && !lvp_failed && count == VIEW_TOTAL && lvp_calls == 2u * VIEW_TOTAL && !outside && ms.current == 0;
    printf("],\"ok\":%s,\"count\":%u,\"outside\":%u,\"vk_failed\":%u,\"worst_max\":%u,\"worst_mean_x1000\":%u,\"textures\":%u,"
           "\"misses\":%u,\"evictions\":%u,\"budget_mib\":%llu,\"managed_end\":%llu}\n", ok ? "true" : "false", count, outside,
           lvp_failed, worst, worst_mean, st.texture_uploads, st.texture_misses, st.texture_evictions,
           (unsigned long long)(st.texture_budget >> 20), (unsigned long long)ms.current);
    dlclose(loader);
    return ok ? 0 : 1;
}
