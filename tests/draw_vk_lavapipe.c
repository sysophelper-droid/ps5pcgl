/* SPDX-License-Identifier: GPL-3.0-or-later */
/* draw_vk on a real Vulkan implementation: Mesa lavapipe (software) inside
 * the docker/radv image (scripts/radv_build.py lavapipe). Runs the init
 * self-test, then compares full 1920x1080 frames of the probe scene drawn by
 * draw_vk with draw_cpu (GPU_RENDERER.md tolerance: max <= 16, mean <= 1
 * level), and checks the CPU-raster/Vulkan-present path is bit exact.
 * Prints one JSON line; exit 0 on success. */

#include "../src/diagnostics.h"
#include "../src/draw_cpu.h"
#include "../src/draw_list.h"
#include "../src/draw_vk.h"
#include "../src/font_atlas.h"
#include "../src/gpu_probe.h"
#include "../src/memory_budget.h"
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_emit(diag_event event, int result, int error_number)
{
    (void)event;
    (void)result;
    (void)error_number;
}

static int fail(const char *what)
{
    int stage = 0, result = 0;
    draw_vk_last_error(&stage, &result);
    printf("{\"ok\":false,\"step\":\"%s\",\"errno\":%d,\"stage\":%d,\"vk_result\":%d}\n", what, errno, stage, result);
    return 1;
}

int main(void)
{
    void *loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!loader)
        return fail("dlopen libvulkan.so.1");
    DrawVkGetInstanceProcAddr gipa = (DrawVkGetInstanceProcAddr)dlsym(loader, "vkGetInstanceProcAddr");
    if (!gipa)
        return fail("vkGetInstanceProcAddr");
    FontAtlas *atlas = font_atlas_create();
    DrawList *dl = dl_create(0, 0);
    const size_t pixels = (size_t)DRAW_VK_WIDTH * DRAW_VK_HEIGHT;
    uint32_t *cpu = memory_calloc(pixels, 4), *gpu = memory_calloc(pixels, 4);
    if (!atlas || !dl || !cpu || !gpu)
        return fail("allocation");
    DrawVk *vk = NULL;
    DrawVkConfig config = {.get_instance_proc_addr = gipa, .atlas = atlas, .offscreen = 1};
    if (draw_vk_init(&vk, &config))
        return fail("draw_vk_init (self-test)");
    DrawVkStats st;
    draw_vk_stats(vk, &st);
    uint32_t selftest_max = st.selftest_max_diff, selftest_mean = st.selftest_mean_diff_x1000;
    DrawCpuSources sources = {atlas, gpu_probe_lookup, NULL};
    DrawCpuTarget target;
    if (draw_cpu_target(&target, cpu, DRAW_VK_WIDTH, DRAW_VK_HEIGHT, 0))
        return fail("draw_cpu_target");
    uint32_t worst = 0, worst_mean = 0;
    for (unsigned frame = 0; frame < 3; ++frame) {
        dl_reset(dl);
        if (gpu_probe_scene(dl, atlas, frame * 37u, "lavapipe"))
            return fail("scene");
        if (draw_cpu_clear(&target, 0x172638u, NULL) || draw_cpu_render(dl, &target, &sources, NULL, NULL))
            return fail("draw_cpu");
        if (draw_vk_frame(vk, dl, &sources, 0x172638u) || draw_vk_present(vk) ||
            draw_vk_readback(vk, gpu, DRAW_VK_WIDTH, DRAW_VK_HEIGHT))
            return fail("draw_vk_frame");
        uint32_t max_diff, mean;
        draw_vk_compare(cpu, gpu, pixels, &max_diff, &mean);
        if (max_diff > worst)
            worst = max_diff;
        if (mean > worst_mean)
            worst_mean = mean;
    }
    /* CPU raster, Vulkan present: nearest sampling at texel centres, exact. */
    if (draw_vk_frame_pixels(vk, cpu, DRAW_VK_WIDTH, DRAW_VK_HEIGHT, 0) || draw_vk_present(vk) ||
        draw_vk_readback(vk, gpu, DRAW_VK_WIDTH, DRAW_VK_HEIGHT))
        return fail("draw_vk_frame_pixels");
    uint32_t cpu_max, cpu_mean;
    draw_vk_compare(cpu, gpu, pixels, &cpu_max, &cpu_mean);
    draw_vk_stats(vk, &st);
    draw_vk_shutdown(vk);
    memory_free(cpu);
    memory_free(gpu);
    dl_destroy(dl);
    font_atlas_destroy(atlas);
    MemoryStats mem;
    memory_stats(&mem);
    int ok = selftest_max <= DRAW_VK_SELFTEST_MAX_DIFF && worst <= 16u && worst_mean <= 1000u && cpu_max == 0 &&
             mem.current == 0;
    printf("{\"ok\":%s,\"selftest_max\":%u,\"selftest_mean_x1000\":%u,\"scene_max\":%u,\"scene_mean_x1000\":%u,"
           "\"cpu_present_max\":%u,\"textures\":%u,\"device_kib\":%llu,\"init_ms\":%llu,\"managed_end\":%llu}\n",
           ok ? "true" : "false", selftest_max, selftest_mean, worst, worst_mean, cpu_max, st.texture_uploads,
           (unsigned long long)(st.device_bytes / 1024u), (unsigned long long)(st.init_us / 1000u),
           (unsigned long long)mem.current);
    dlclose(loader);
    return ok ? 0 : 1;
}
