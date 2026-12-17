/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Vulkan (RADV) backend of the draw list, the default GPU renderer | Backend Vulkan (RADV) listy rysowania, domyślny renderer GPU */
/* Vulkan (RADV) backend of the draw list; see draw_vk.h and docs/GPU_RENDERER.md.
 *
 * Init order, display hand-over and the per-frame recording follow
 * PS5_Vulkan radv/radv_smoke.c (GPL-3.0-or-later, rev f410e67a),
 * PS5_VulkanTemplate base/VulkanSwapChain.cpp (_DIRECT2DISPLAY path, MIT,
 * rev 91179df7) and PS5_VKHomebrewUI src/gfx/vk/vk_renderer.cpp (GPL-3.0-or-later,
 * rev 2188642a): one pipeline, instanced quads, font atlas in set 0, the run
 * texture in set 1, push constants {viewport, surface, flip}, dynamic rendering. */
#include "draw_vk.h"
#include "font_atlas.h"
#include "memory_budget.h"
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

/* ---- pure helpers (every build) ---- */

static int floor_int(float v)
{
    if (!(v > -1.0e9f))
        return -1000000000;
    if (v > 1.0e9f)
        return 1000000000;
    int i = (int)v;
    return (float)i > v ? i - 1 : i;
}

int draw_vk_scissor(const DlRect *clip, float scale, float offset_x, float offset_y, uint32_t width,
                    uint32_t height, int32_t *x, int32_t *y, uint32_t *w, uint32_t *h)
{
    if (!x || !y || !w || !h)
        return 0;
    *x = *y = 0;
    *w = *h = 0;
    if (!(scale > 0.0f) || scale > 16.0f || !(offset_x == offset_x) || !(offset_y == offset_y) || !width ||
        !height || width > 16384u || height > 16384u)
        return 0;
    /* The canvas is the root clip; pixel rows/columns follow draw_cpu's
     * round_box_pixels: [floor(edge + 0.5), floor(edge + 0.5)). */
    float cx0 = 0.0f, cy0 = 0.0f, cx1 = DL_VIRTUAL_WIDTH, cy1 = DL_VIRTUAL_HEIGHT;
    if (clip) {
        if (!(clip->x == clip->x) || !(clip->y == clip->y) || !(clip->w >= 0.0f) || !(clip->h >= 0.0f) ||
            clip->w > 1.0e6f || clip->h > 1.0e6f)
            return 0;
        float x0 = clip->x, y0 = clip->y, x1 = clip->x + clip->w, y1 = clip->y + clip->h;
        cx0 = x0 > cx0 ? x0 : cx0;
        cy0 = y0 > cy0 ? y0 : cy0;
        cx1 = x1 < cx1 ? x1 : cx1;
        cy1 = y1 < cy1 ? y1 : cy1;
    }
    int px0 = floor_int(cx0 * scale + offset_x + 0.5f), py0 = floor_int(cy0 * scale + offset_y + 0.5f);
    int px1 = floor_int(cx1 * scale + offset_x + 0.5f), py1 = floor_int(cy1 * scale + offset_y + 0.5f);
    if (px0 < 0)
        px0 = 0;
    if (py0 < 0)
        py0 = 0;
    if (px1 > (int)width)
        px1 = (int)width;
    if (py1 > (int)height)
        py1 = (int)height;
    if (px1 <= px0 || py1 <= py0)
        return 0;
    *x = px0;
    *y = py0;
    *w = (uint32_t)(px1 - px0);
    *h = (uint32_t)(py1 - py0);
    return 1;
}

void draw_vk_compare(const uint32_t *a, const uint32_t *b, size_t count, uint32_t *max_diff, uint32_t *mean_x1000)
{
    uint64_t sum = 0;
    uint32_t worst = 0;
    for (size_t i = 0; a && b && i < count; ++i)
        for (unsigned s = 0; s < 32; s += 8) {
            int d = (int)((a[i] >> s) & 255u) - (int)((b[i] >> s) & 255u);
            uint32_t v = (uint32_t)(d < 0 ? -d : d);
            sum += v;
            if (v > worst)
                worst = v;
        }
    if (max_diff)
        *max_diff = worst;
    if (mean_x1000)
        *mean_x1000 = count && a && b ? (uint32_t)((sum * 1000u) / ((uint64_t)count * 4u)) : 0u;
}

uint64_t draw_vk_texture_budget(uint64_t direct_free)
{
    if (!direct_free)
        return DRAW_VK_TEXTURE_BUDGET;
    uint64_t budget = direct_free / DRAW_VK_TEXTURE_BUDGET_SHARE & ~(uint64_t)((1u << 20) - 1u);
    return budget < DRAW_VK_TEXTURE_BUDGET_MIN ? DRAW_VK_TEXTURE_BUDGET_MIN
           : budget > DRAW_VK_TEXTURE_BUDGET_MAX ? DRAW_VK_TEXTURE_BUDGET_MAX
                                                 : budget;
}

static int display_claimed_flag;
static int last_stage, last_result;

int draw_vk_display_claimed(void) { return display_claimed_flag; }

void draw_vk_last_error(int *stage, int *vk_result)
{
    if (stage)
        *stage = last_stage;
    if (vk_result)
        *vk_result = last_result;
}

#ifdef DRAW_VK_TEST
/* Host tests run several display scenarios in one process. */
void draw_vk_test_reset(void)
{
    display_claimed_flag = 0;
    last_stage = last_result = 0;
}
#endif

#if defined(PS5PCGL_GPU) && PS5PCGL_GPU

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#include "diagnostics.h"
#include <stdlib.h>

#include "shaders/batch.frag.spv.inc"
#include "shaders/batch.vert.spv.inc"

#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
/* RADV's loader-less entry point, statically linked from libvulkan_radeon.ps5.a. */
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);
int64_t sceKernelGetDirectMemorySize(void);
int sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t alignment, int64_t *start_out,
                                       size_t *size_out);

/* Largest free direct memory range (as gpu_probe.c reports it), 0 when the query fails. */
static uint64_t direct_free_bytes(void)
{
    int64_t pool = sceKernelGetDirectMemorySize(), start = -1;
    size_t available = 0;
    if (pool <= 0 || sceKernelAvailableDirectMemorySize(0, pool, 0x10000, &start, &available))
        return 0;
    return (uint64_t)available;
}
#else
static uint64_t direct_free_bytes(void) { return 0; }
#endif

#define GLOBAL_COMMANDS(X) X(CreateInstance) X(EnumerateInstanceExtensionProperties)

#define INSTANCE_COMMANDS(X)                                                                                       \
    X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties)                                \
    X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceMemoryProperties)                               \
    X(GetPhysicalDeviceFormatProperties) X(CreateDevice) X(GetDeviceProcAddr) X(EnumerateDeviceExtensionProperties)

#define DISPLAY_COMMANDS(X)                                                                                        \
    X(GetPhysicalDeviceDisplayPropertiesKHR) X(GetDisplayModePropertiesKHR) X(CreateDisplayPlaneSurfaceKHR)        \
    X(DestroySurfaceKHR) X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceCapabilitiesKHR)          \
    X(GetPhysicalDeviceSurfaceFormatsKHR)

#define DEVICE_COMMANDS(X)                                                                                         \
    X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) X(QueueSubmit) X(CreateFence) X(DestroyFence)            \
    X(WaitForFences) X(ResetFences) X(CreateSemaphore) X(DestroySemaphore) X(CreateCommandPool)                   \
    X(DestroyCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer)                     \
    X(ResetCommandBuffer) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory)    \
    X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView)           \
    X(DestroyImageView) X(AllocateMemory) X(FreeMemory) X(MapMemory) X(UnmapMemory) X(CreateSampler)             \
    X(DestroySampler) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreateDescriptorPool)         \
    X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(FreeDescriptorSets) X(UpdateDescriptorSets)             \
    X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateShaderModule) X(DestroyShaderModule)                \
    X(CreateGraphicsPipelines) X(DestroyPipeline) X(CmdPipelineBarrier2) X(CmdCopyBufferToImage)                 \
    X(CmdCopyImageToBuffer) X(CmdBeginRendering) X(CmdEndRendering) X(CmdBindPipeline) X(CmdBindDescriptorSets) \
    X(CmdBindVertexBuffers) X(CmdPushConstants) X(CmdSetViewport) X(CmdSetScissor) X(CmdDraw)

#define SWAPCHAIN_COMMANDS(X)                                                                                      \
    X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR)

#define DECLARE(name) PFN_vk##name name;
typedef struct {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
    GLOBAL_COMMANDS(DECLARE)
    INSTANCE_COMMANDS(DECLARE)
    DISPLAY_COMMANDS(DECLARE)
    DEVICE_COMMANDS(DECLARE)
    SWAPCHAIN_COMMANDS(DECLARE)
} VkFns;
#undef DECLARE

#define MAX_SWAPCHAIN_IMAGES 8u
/* Per-slot texture staging: one 1920x1080 RGBA image fits (8 294 400 B). */
#define STAGING_BYTES DRAW_VK_UPLOAD_LIMIT
#define FENCE_TIMEOUT_NS UINT64_C(3000000000)
#define CPU_FRAME_TEXTURE 0xfffffffeu

typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *map;
    VkDeviceSize size, allocated;
} Buf;

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorSet set;
    uint32_t id, width, height;
    uint64_t bytes, last_used;
    VkDeviceSize staged_at; /* offset + 1 until the upload is submitted */
} Tex;

typedef struct {
    VkCommandBuffer cmd;
    VkFence fence;
    VkSemaphore acquired;
    Buf instances, staging, frame_staging;
    VkDeviceSize staged;
    int submitted;
} Slot;

typedef struct {
    VkImage image;
    VkImageView view;
    uint32_t width, height;
    float scale, offset_x, offset_y;
    int swapchain;
} Target;

struct DrawVk {
    DrawVkConfig config;
    VkFns f;
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    int display_extensions;
    VkPhysicalDeviceMemoryProperties memory;
    VkCommandPool pool;
    VkSampler linear, nearest;
    VkDescriptorSetLayout set_layout;
    VkDescriptorPool descriptors;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    Tex font, dummy, cpu_frame;
    /* offscreen target + readback */
    VkImage off_image;
    VkDeviceMemory off_memory;
    VkImageView off_view;
    uint64_t off_bytes;
    Buf readback;
    uint32_t off_width, off_height;
    int off_valid;
    /* display */
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    VkImage images[MAX_SWAPCHAIN_IMAGES];
    VkImageView views[MAX_SWAPCHAIN_IMAGES];
    VkSemaphore rendered[MAX_SWAPCHAIN_IMAGES];
    uint32_t image_count, image_index;
    int acquired;
    Slot slots[DRAW_VK_FRAMES];
    uint32_t slot, last_slot;
    uint64_t frame;
    Tex *textures;
    uint32_t texture_count;
    uint64_t budget_initial;   /* texture budget at init: the ceiling for regrowing after OOM */
    uint64_t budget_frame;     /* frame of the last budget change (OOM drop or regrow step) */
    uint64_t oom_backoff_until; /* no new textures before this frame (an OOM ended in a miss) */
    uint32_t oom_reported_mib; /* budget last reported as ui.renderer 13 (0 = none yet) */
    VkDescriptorSet *run_sets; /* per run of the frame being recorded */
    uint32_t run_capacity;
    DrawVkStats stats;
    uint64_t created_us;
};

static uint64_t now_us(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static int fail(DrawVk *vk, int stage, VkResult result, int error)
{
    if (vk) {
        vk->stats.failed_stage = stage;
        if (result != VK_SUCCESS)
            vk->stats.last_result = (int)result;
    }
    last_stage = stage;
    last_result = (int)result;
    errno = error;
    return -1;
}

static int vk_error(VkResult r)
{
    if (r == VK_ERROR_OUT_OF_HOST_MEMORY || r == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        return ENOMEM;
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR)
        return EAGAIN;
    if (r == VK_ERROR_INITIALIZATION_FAILED || r == VK_ERROR_INCOMPATIBLE_DRIVER ||
        r == VK_ERROR_EXTENSION_NOT_PRESENT || r == VK_ERROR_FEATURE_NOT_PRESENT)
        return ENODEV;
    return EIO;
}

#define CHECK(vk, stage, call)                                                                                     \
    do {                                                                                                           \
        VkResult r_ = (call);                                                                                      \
        if (r_ != VK_SUCCESS)                                                                                      \
            return fail((vk), (stage), r_, vk_error(r_));                                                          \
    } while (0)

/* ---- loading ---- */

static int load_global(DrawVk *vk)
{
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)(void (*)(void))vk->config.get_instance_proc_addr;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    if (!gipa)
        gipa = vk_icdGetInstanceProcAddr;
#endif
    if (!gipa)
        return fail(vk, DRAW_VK_STAGE_LOADER, VK_SUCCESS, EINVAL);
    vk->f.GetInstanceProcAddr = gipa;
#define LOAD(name)                                                                                                 \
    if (!(vk->f.name = (PFN_vk##name)gipa(NULL, "vk" #name)))                                                      \
        return fail(vk, DRAW_VK_STAGE_LOADER, VK_SUCCESS, ENODEV);
    GLOBAL_COMMANDS(LOAD)
#undef LOAD
    return 0;
}

static int load_instance(DrawVk *vk)
{
#define LOAD(name)                                                                                                 \
    if (!(vk->f.name = (PFN_vk##name)vk->f.GetInstanceProcAddr(vk->instance, "vk" #name)))                         \
        return fail(vk, DRAW_VK_STAGE_INSTANCE, VK_SUCCESS, ENODEV);
    INSTANCE_COMMANDS(LOAD)
    if (vk->display_extensions) {
        DISPLAY_COMMANDS(LOAD)
    }
#undef LOAD
    return 0;
}

static int load_device(DrawVk *vk)
{
#define LOAD(name)                                                                                                 \
    if (!(vk->f.name = (PFN_vk##name)vk->f.GetDeviceProcAddr(vk->device, "vk" #name)))                             \
        return fail(vk, DRAW_VK_STAGE_DEVICE, VK_SUCCESS, ENODEV);
    DEVICE_COMMANDS(LOAD)
    if (vk->display_extensions) {
        SWAPCHAIN_COMMANDS(LOAD)
    }
#undef LOAD
    return 0;
}

static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name)
{
    for (uint32_t i = 0; i < count; ++i)
        if (!strncmp(list[i].extensionName, name, VK_MAX_EXTENSION_NAME_SIZE))
            return 1;
    return 0;
}

/* ---- instance and device ---- */

static int create_instance(DrawVk *vk)
{
    uint32_t count = 0;
    CHECK(vk, DRAW_VK_STAGE_INSTANCE, vk->f.EnumerateInstanceExtensionProperties(NULL, &count, NULL));
    if (count > 512u)
        count = 512u;
    VkExtensionProperties *list = count ? memory_calloc(count, sizeof(*list)) : NULL;
    if (count && !list)
        return fail(vk, DRAW_VK_STAGE_INSTANCE, VK_SUCCESS, ENOMEM);
    VkResult r = count ? vk->f.EnumerateInstanceExtensionProperties(NULL, &count, list) : VK_SUCCESS;
    int display = r >= 0 && has_extension(list, count, VK_KHR_SURFACE_EXTENSION_NAME) &&
                  has_extension(list, count, VK_KHR_DISPLAY_EXTENSION_NAME);
    memory_free(list);
    if (r < 0)
        return fail(vk, DRAW_VK_STAGE_INSTANCE, r, vk_error(r));
    if (!vk->config.offscreen && !display)
        return fail(vk, DRAW_VK_STAGE_INSTANCE, VK_ERROR_EXTENSION_NOT_PRESENT, ENODEV);
    vk->display_extensions = !vk->config.offscreen;
    const char *extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                             .pApplicationName = "PS5 PC Game Launcher",
                             .applicationVersion = 1,
                             .pEngineName = "ps5pcgl-draw-vk",
                             .engineVersion = 1,
                             .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                 .pApplicationInfo = &app,
                                 .enabledExtensionCount = vk->display_extensions ? 2u : 0u,
                                 .ppEnabledExtensionNames = vk->display_extensions ? extensions : NULL};
    CHECK(vk, DRAW_VK_STAGE_INSTANCE, vk->f.CreateInstance(&info, NULL, &vk->instance));
    return load_instance(vk);
}

static int pick_device(DrawVk *vk)
{
    VkPhysicalDevice devices[8];
    uint32_t count = 8;
    VkResult r = vk->f.EnumeratePhysicalDevices(vk->instance, &count, devices);
    if (r < 0)
        return fail(vk, DRAW_VK_STAGE_PHYSICAL, r, vk_error(r));
    for (uint32_t d = 0; d < count && d < 8u; ++d) {
        VkPhysicalDeviceProperties props;
        vk->f.GetPhysicalDeviceProperties(devices[d], &props);
        if (VK_API_VERSION_MAJOR(props.apiVersion) < 1 ||
            (VK_API_VERSION_MAJOR(props.apiVersion) == 1 && VK_API_VERSION_MINOR(props.apiVersion) < 3))
            continue;
        VkQueueFamilyProperties families[16];
        uint32_t family_count = 16;
        vk->f.GetPhysicalDeviceQueueFamilyProperties(devices[d], &family_count, families);
        for (uint32_t q = 0; q < family_count && q < 16u; ++q)
            if ((families[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) && families[q].queueCount) {
                vk->physical = devices[d];
                vk->family = q;
                vk->f.GetPhysicalDeviceMemoryProperties(vk->physical, &vk->memory);
                return 0;
            }
    }
    return fail(vk, DRAW_VK_STAGE_PHYSICAL, VK_ERROR_INCOMPATIBLE_DRIVER, ENODEV);
}

static int create_device(DrawVk *vk)
{
    if (vk->display_extensions) {
        uint32_t count = 0;
        CHECK(vk, DRAW_VK_STAGE_DEVICE, vk->f.EnumerateDeviceExtensionProperties(vk->physical, NULL, &count, NULL));
        if (count > 1024u)
            count = 1024u;
        VkExtensionProperties *list = count ? memory_calloc(count, sizeof(*list)) : NULL;
        if (count && !list)
            return fail(vk, DRAW_VK_STAGE_DEVICE, VK_SUCCESS, ENOMEM);
        VkResult r = count ? vk->f.EnumerateDeviceExtensionProperties(vk->physical, NULL, &count, list) : VK_SUCCESS;
        int swapchain = r >= 0 && has_extension(list, count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        memory_free(list);
        if (r < 0)
            return fail(vk, DRAW_VK_STAGE_DEVICE, r, vk_error(r));
        if (!swapchain)
            return fail(vk, DRAW_VK_STAGE_DEVICE, VK_ERROR_EXTENSION_NOT_PRESENT, ENODEV);
    }
    float priority = 1.0f;
    VkDeviceQueueCreateInfo queue = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                     .queueFamilyIndex = vk->family,
                                     .queueCount = 1,
                                     .pQueuePriorities = &priority};
    VkPhysicalDeviceVulkan13Features features13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                                   .synchronization2 = VK_TRUE,
                                                   .dynamicRendering = VK_TRUE};
    const char *extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                               .pNext = &features13,
                               .queueCreateInfoCount = 1,
                               .pQueueCreateInfos = &queue,
                               .enabledExtensionCount = vk->display_extensions ? 1u : 0u,
                               .ppEnabledExtensionNames = vk->display_extensions ? extensions : NULL};
    CHECK(vk, DRAW_VK_STAGE_DEVICE, vk->f.CreateDevice(vk->physical, &info, NULL, &vk->device));
    if (load_device(vk))
        return -1;
    vk->f.GetDeviceQueue(vk->device, vk->family, 0, &vk->queue);
    return vk->queue ? 0 : fail(vk, DRAW_VK_STAGE_DEVICE, VK_ERROR_INITIALIZATION_FAILED, ENODEV);
}

/* ---- memory, buffers, images ---- */

static uint32_t memory_type(const DrawVk *vk, uint32_t bits, VkMemoryPropertyFlags wanted)
{
    for (uint32_t i = 0; i < vk->memory.memoryTypeCount && i < 32u; ++i)
        if ((bits & (1u << i)) && (vk->memory.memoryTypes[i].propertyFlags & wanted) == wanted)
            return i;
    return UINT32_MAX;
}

static int allocate(DrawVk *vk, int stage, VkMemoryRequirements req, VkMemoryPropertyFlags wanted,
                    VkMemoryPropertyFlags fallback, VkDeviceMemory *out)
{
    uint32_t type = memory_type(vk, req.memoryTypeBits, wanted);
    if (type == UINT32_MAX)
        type = memory_type(vk, req.memoryTypeBits, fallback);
    if (type == UINT32_MAX)
        return fail(vk, stage, VK_ERROR_OUT_OF_DEVICE_MEMORY, ENOMEM);
    VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                 .allocationSize = req.size,
                                 .memoryTypeIndex = type};
    CHECK(vk, stage, vk->f.AllocateMemory(vk->device, &info, NULL, out));
    vk->stats.device_bytes += req.size;
    return 0;
}

static void release_memory(DrawVk *vk, VkDeviceMemory *memory, VkDeviceSize size)
{
    if (*memory) {
        vk->f.FreeMemory(vk->device, *memory, NULL);
        vk->stats.device_bytes = vk->stats.device_bytes >= size ? vk->stats.device_bytes - size : 0;
    }
    *memory = VK_NULL_HANDLE;
}

static int buffer_create(DrawVk *vk, int stage, VkDeviceSize size, VkBufferUsageFlags usage, Buf *out)
{
    memset(out, 0, sizeof(*out));
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                               .size = size,
                               .usage = usage,
                               .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    CHECK(vk, stage, vk->f.CreateBuffer(vk->device, &info, NULL, &out->buffer));
    VkMemoryRequirements req;
    vk->f.GetBufferMemoryRequirements(vk->device, out->buffer, &req);
    VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (allocate(vk, stage, req, host, host, &out->memory))
        return -1;
    out->allocated = req.size;
    CHECK(vk, stage, vk->f.BindBufferMemory(vk->device, out->buffer, out->memory, 0));
    CHECK(vk, stage, vk->f.MapMemory(vk->device, out->memory, 0, VK_WHOLE_SIZE, 0, &out->map));
    if (!out->map)
        return fail(vk, stage, VK_ERROR_MEMORY_MAP_FAILED, EIO);
    out->size = size;
    return 0;
}

static void buffer_destroy(DrawVk *vk, Buf *b)
{
    if (b->map && b->memory)
        vk->f.UnmapMemory(vk->device, b->memory);
    if (b->buffer)
        vk->f.DestroyBuffer(vk->device, b->buffer, NULL);
    release_memory(vk, &b->memory, b->allocated);
    memset(b, 0, sizeof(*b));
}

static int image_create(DrawVk *vk, int stage, uint32_t width, uint32_t height, VkFormat format,
                        VkImageUsageFlags usage, VkComponentMapping swizzle, VkImage *image, VkDeviceMemory *memory,
                        VkImageView *view, uint64_t *bytes)
{
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                              .imageType = VK_IMAGE_TYPE_2D,
                              .format = format,
                              .extent = {width, height, 1},
                              .mipLevels = 1,
                              .arrayLayers = 1,
                              .samples = VK_SAMPLE_COUNT_1_BIT,
                              .tiling = VK_IMAGE_TILING_OPTIMAL,
                              .usage = usage,
                              .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                              .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    CHECK(vk, stage, vk->f.CreateImage(vk->device, &info, NULL, image));
    VkMemoryRequirements req;
    vk->f.GetImageMemoryRequirements(vk->device, *image, &req);
    if (allocate(vk, stage, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, memory))
        return -1;
    if (bytes)
        *bytes = req.size;
    CHECK(vk, stage, vk->f.BindImageMemory(vk->device, *image, *memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                       .image = *image,
                                       .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                       .format = format,
                                       .components = swizzle,
                                       .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    CHECK(vk, stage, vk->f.CreateImageView(vk->device, &view_info, NULL, view));
    return 0;
}

static void image_destroy(DrawVk *vk, VkImage *image, VkDeviceMemory *memory, VkImageView *view, uint64_t bytes)
{
    if (*view)
        vk->f.DestroyImageView(vk->device, *view, NULL);
    if (*image)
        vk->f.DestroyImage(vk->device, *image, NULL);
    release_memory(vk, memory, bytes);
    *view = VK_NULL_HANDLE;
    *image = VK_NULL_HANDLE;
}

static void barrier(DrawVk *vk, VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                    VkAccessFlags2 dst_access)
{
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = src_stage,
                               .srcAccessMask = src_access,
                               .dstStageMask = dst_stage,
                               .dstAccessMask = dst_access,
                               .oldLayout = from,
                               .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = image,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo dep = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                            .pImageMemoryBarriers = &b};
    vk->f.CmdPipelineBarrier2(cmd, &dep);
}

/* ---- textures ---- */

static int set_for(DrawVk *vk, Tex *t, VkSampler sampler)
{
    VkDescriptorSetAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = vk->descriptors,
                                        .descriptorSetCount = 1,
                                        .pSetLayouts = &vk->set_layout};
    CHECK(vk, DRAW_VK_STAGE_TEXTURE, vk->f.AllocateDescriptorSets(vk->device, &info, &t->set));
    VkDescriptorImageInfo image = {sampler, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                  .dstSet = t->set,
                                  .dstBinding = 0,
                                  .descriptorCount = 1,
                                  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                  .pImageInfo = &image};
    vk->f.UpdateDescriptorSets(vk->device, 1, &write, 0, NULL);
    return 0;
}

static void tex_destroy(DrawVk *vk, Tex *t)
{
    if (t->set && vk->descriptors)
        vk->f.FreeDescriptorSets(vk->device, vk->descriptors, 1, &t->set);
    image_destroy(vk, &t->image, &t->memory, &t->view, t->bytes);
    memset(t, 0, sizeof(*t));
}

typedef struct {
    VkFormat format;
    VkComponentMapping swizzle;
    uint32_t bpp;
} TexFormat;

static int texture_format(int format, TexFormat *out)
{
    VkComponentMapping identity = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                   VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
    if (format == DL_TEXTURE_RGBA8) {
        *out = (TexFormat){VK_FORMAT_R8G8B8A8_UNORM, identity, 4};
        return 0;
    }
    if (format == DL_TEXTURE_XRGB32) { /* uint32 0x00RRGGBB = bytes B,G,R,X: opaque */
        VkComponentMapping m = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_ONE};
        *out = (TexFormat){VK_FORMAT_B8G8R8A8_UNORM, m, 4};
        return 0;
    }
    if (format == DL_TEXTURE_R8) { /* coverage: white with alpha = byte */
        VkComponentMapping m = {VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE,
                                VK_COMPONENT_SWIZZLE_R};
        *out = (TexFormat){VK_FORMAT_R8_UNORM, m, 1};
        return 0;
    }
    return -1;
}

static int texture_valid(const DlTexture *t, TexFormat *format)
{
    if (!t || !t->pixels || texture_format(t->format, format) || !t->width || !t->height ||
        t->width > DRAW_CPU_TEXTURE_LIMIT || t->height > DRAW_CPU_TEXTURE_LIMIT ||
        t->stride < t->width * format->bpp || t->stride > DRAW_CPU_TEXTURE_LIMIT * 4u)
        return 0;
    return 1;
}

static void stage_pixels(Buf *buf, VkDeviceSize offset, const DlTexture *src, const TexFormat *format)
{
    size_t row = (size_t)src->width * format->bpp;
    for (uint32_t y = 0; y < src->height; ++y)
        memcpy((unsigned char *)buf->map + offset + (size_t)y * row,
               (const unsigned char *)src->pixels + (size_t)y * src->stride, row);
}

static void record_upload(DrawVk *vk, VkCommandBuffer cmd, const Buf *buf, VkDeviceSize offset, const Tex *t)
{
    barrier(vk, cmd, t->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy = {.bufferOffset = offset,
                              .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                              .imageExtent = {t->width, t->height, 1}};
    vk->f.CmdCopyBufferToImage(cmd, buf->buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier(vk, cmd, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static int tex_create(DrawVk *vk, uint32_t id, uint32_t width, uint32_t height, const TexFormat *format,
                      VkSampler sampler, Tex *t)
{
    memset(t, 0, sizeof(*t));
    t->id = id;
    t->width = width;
    t->height = height;
    if (image_create(vk, DRAW_VK_STAGE_TEXTURE, width, height, format->format,
                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, format->swizzle, &t->image,
                     &t->memory, &t->view, &t->bytes) ||
        set_for(vk, t, sampler)) {
        int error = errno;
        tex_destroy(vk, t);
        errno = error;
        return -1;
    }
    return 0;
}

static void remove_texture(DrawVk *vk, uint32_t index)
{
    Tex *t = &vk->textures[index];
    vk->stats.texture_bytes -= vk->stats.texture_bytes >= t->bytes ? t->bytes : vk->stats.texture_bytes;
    tex_destroy(vk, t);
    vk->textures[index] = vk->textures[--vk->texture_count];
    memset(&vk->textures[vk->texture_count], 0, sizeof(Tex));
}

/* Frees least recently used textures not referenced by a frame that may still
 * run (last_used + DRAW_VK_FRAMES <= frame) until `need` more bytes fit and a
 * slot is free. 0 when there is room. */
static int make_room(DrawVk *vk, uint64_t need)
{
    uint64_t budget = vk->config.texture_budget;
    while (vk->texture_count >= DRAW_VK_TEXTURE_LIMIT || vk->stats.texture_bytes + need > budget) {
        uint32_t victim = UINT32_MAX;
        for (uint32_t i = 0; i < vk->texture_count; ++i) {
            const Tex *t = &vk->textures[i];
            if (t->last_used + DRAW_VK_FRAMES > vk->frame)
                continue;
            if (victim == UINT32_MAX || t->last_used < vk->textures[victim].last_used)
                victim = i;
        }
        if (victim == UINT32_MAX)
            return -1;
        remove_texture(vk, victim);
        ++vk->stats.texture_evictions;
    }
    return 0;
}

/* The driver ran out of memory for a texture (VK_ERROR_OUT_OF_DEVICE/HOST_MEMORY): the budget drops
 * to half of what the cached textures hold (not below DRAW_VK_TEXTURE_BUDGET_FLOOR, never above the old
 * budget), LRU textures outside the frames in flight are freed down to it, ui.renderer 13
 * (error = -budget MiB) only when the reported budget changes. 0 when something was freed (worth one
 * retry even if the frames in flight still hold more than the new budget). */
static int texture_oom(DrawVk *vk, uint64_t need)
{
    ++vk->stats.texture_oom;
    uint64_t budget = vk->stats.texture_bytes / 2u, evictions = vk->stats.texture_evictions;
    if (budget < DRAW_VK_TEXTURE_BUDGET_FLOOR)
        budget = DRAW_VK_TEXTURE_BUDGET_FLOOR;
    if (budget < vk->config.texture_budget)
        vk->config.texture_budget = budget;
    vk->stats.texture_budget = vk->config.texture_budget;
    vk->budget_frame = vk->frame;
    (void)make_room(vk, need);
    uint32_t mib = (uint32_t)(vk->config.texture_budget >> 20);
    if (vk->oom_reported_mib != mib) {
        vk->oom_reported_mib = mib;
        diag_emit(DIAG_UI_RENDERER, DRAW_VK_DIAG_TEXTURES, -(int)mib);
    }
    errno = ENOMEM;
    return vk->stats.texture_evictions == evictions || vk->texture_count >= DRAW_VK_TEXTURE_LIMIT ? -1 : 0;
}

/* Resolves a run before recording, creating and staging misses within the
 * frame's byte budget. Repeated runs reuse the descriptor and staging copy. */
static VkDescriptorSet resolve(DrawVk *vk, Slot *slot, uint32_t id, const DrawCpuSources *sources)
{
    if (!id)
        return vk->dummy.set;
    for (uint32_t i = 0; i < vk->texture_count; ++i)
        if (vk->textures[i].id == id) {
            vk->textures[i].last_used = vk->frame;
            return vk->textures[i].set;
        }
    DlTexture src;
    TexFormat format;
    if (!sources || !sources->lookup || sources->lookup(sources->context, id, &src) || !texture_valid(&src, &format)) {
        ++vk->stats.texture_misses;
        return vk->dummy.set;
    }
    if (vk->frame < vk->oom_backoff_until) {
        ++vk->stats.texture_misses; /* the driver was out of memory: retried after the back-off */
        return vk->dummy.set;
    }
    uint64_t bytes = (uint64_t)src.width * src.height * format.bpp;
    VkDeviceSize offset = (slot->staged + 15u) & ~(VkDeviceSize)15u;
    if (bytes <= slot->staging.size && bytes <= vk->config.texture_budget && offset + bytes > slot->staging.size)
        vk->stats.texture_upload_pending = 1;
    if (bytes > slot->staging.size || offset + bytes > slot->staging.size || make_room(vk, bytes)) {
        ++vk->stats.texture_misses; /* retried on a later frame */
        return vk->dummy.set;
    }
    Tex t;
    if (tex_create(vk, id, src.width, src.height, &format, vk->linear, &t) &&
        (errno != ENOMEM || texture_oom(vk, bytes) || tex_create(vk, id, src.width, src.height, &format, vk->linear, &t))) {
        if (errno == ENOMEM)
            vk->oom_backoff_until = vk->frame + DRAW_VK_OOM_BACKOFF_FRAMES;
        ++vk->stats.texture_misses;
        return vk->dummy.set;
    }
    stage_pixels(&slot->staging, offset, &src, &format);
    slot->staged = offset + bytes;
    t.staged_at = offset + 1u;
    t.last_used = vk->frame;
    vk->textures[vk->texture_count++] = t;
    vk->stats.texture_bytes += t.bytes;
    return t.set;
}

static void prepare_textures(DrawVk *vk, Slot *slot, const DlRun *runs, uint32_t count,
                             const DrawCpuSources *sources)
{
    slot->staged = 0;
    vk->stats.texture_upload_pending = 0;
    for (uint32_t i = 0; i < count; ++i)
        vk->run_sets[i] = resolve(vk, slot, runs[i].texture, sources);
}

static void finish_uploads(DrawVk *vk, Slot *slot, int submitted)
{
    if (!slot->staged)
        return;
    for (uint32_t i = vk->texture_count; i-- > 0;) {
        Tex *t = &vk->textures[i];
        if (!t->staged_at)
            continue;
        if (submitted) {
            t->staged_at = 0;
            ++vk->stats.texture_uploads;
        } else {
            remove_texture(vk, i); /* a later frame must upload it again */
        }
    }
}

void draw_vk_texture_forget(DrawVk *vk, uint32_t texture)
{
    if (!vk || !vk->device)
        return;
    /* Forgotten textures may still be sampled by frames in flight. */
    if (vk->f.DeviceWaitIdle)
        vk->f.DeviceWaitIdle(vk->device);
    for (uint32_t i = vk->texture_count; i-- > 0;)
        if (texture == DL_TEXTURE_NONE || vk->textures[i].id == texture) {
            remove_texture(vk, i);
            ++vk->stats.texture_evictions;
        }
    vk->oom_backoff_until = 0; /* memory was freed: missing textures may be retried now */
}

/* ---- pipeline ---- */

static int create_pipeline(DrawVk *vk)
{
    VkSamplerCreateInfo sampler = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                   .magFilter = VK_FILTER_LINEAR,
                                   .minFilter = VK_FILTER_LINEAR,
                                   .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                   .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                   .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                   .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                   .maxLod = 0.0f,
                                   .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK};
    CHECK(vk, DRAW_VK_STAGE_PIPELINE, vk->f.CreateSampler(vk->device, &sampler, NULL, &vk->linear));
    sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
    CHECK(vk, DRAW_VK_STAGE_PIPELINE, vk->f.CreateSampler(vk->device, &sampler, NULL, &vk->nearest));
    VkDescriptorSetLayoutBinding binding = {.binding = 0,
                                            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                            .descriptorCount = 1,
                                            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                .bindingCount = 1,
                                                .pBindings = &binding};
    CHECK(vk, DRAW_VK_STAGE_PIPELINE, vk->f.CreateDescriptorSetLayout(vk->device, &set_info, NULL, &vk->set_layout));
    uint32_t sets = DRAW_VK_TEXTURE_LIMIT + 8u;
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sets};
    VkDescriptorPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                       .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
                                       .maxSets = sets,
                                       .poolSizeCount = 1,
                                       .pPoolSizes = &size};
    CHECK(vk, DRAW_VK_STAGE_PIPELINE, vk->f.CreateDescriptorPool(vk->device, &pool, NULL, &vk->descriptors));
    VkPushConstantRange push = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32};
    VkDescriptorSetLayout layouts[2] = {vk->set_layout, vk->set_layout};
    VkPipelineLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                         .setLayoutCount = 2,
                                         .pSetLayouts = layouts,
                                         .pushConstantRangeCount = 1,
                                         .pPushConstantRanges = &push};
    CHECK(vk, DRAW_VK_STAGE_PIPELINE, vk->f.CreatePipelineLayout(vk->device, &layout, NULL, &vk->layout));
    VkShaderModule modules[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkShaderModuleCreateInfo vert = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                     .codeSize = sizeof(draw_vk_spv_batch_vert),
                                     .pCode = draw_vk_spv_batch_vert};
    VkShaderModuleCreateInfo frag = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                     .codeSize = sizeof(draw_vk_spv_batch_frag),
                                     .pCode = draw_vk_spv_batch_frag};
    VkResult r = vk->f.CreateShaderModule(vk->device, &vert, NULL, &modules[0]);
    if (r == VK_SUCCESS)
        r = vk->f.CreateShaderModule(vk->device, &frag, NULL, &modules[1]);
    if (r == VK_SUCCESS) {
        VkPipelineShaderStageCreateInfo stages[2] = {
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = modules[0],
             .pName = "main"},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = modules[1],
             .pName = "main"}};
        VkVertexInputBindingDescription vertex_binding = {0, sizeof(DlInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
        VkVertexInputAttributeDescription attributes[6];
        for (uint32_t i = 0; i < 6; ++i)
            attributes[i] = (VkVertexInputAttributeDescription){i, 0, VK_FORMAT_R32G32B32A32_SFLOAT, i * 16u};
        VkPipelineVertexInputStateCreateInfo input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
                                                      .vertexBindingDescriptionCount = 1,
                                                      .pVertexBindingDescriptions = &vertex_binding,
                                                      .vertexAttributeDescriptionCount = 6,
                                                      .pVertexAttributeDescriptions = attributes};
        VkPipelineInputAssemblyStateCreateInfo assembly = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkPipelineViewportStateCreateInfo viewport = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                                      .viewportCount = 1,
                                                      .scissorCount = 1};
        VkPipelineRasterizationStateCreateInfo raster = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL,
            .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
            .lineWidth = 1.0f};
        VkPipelineMultisampleStateCreateInfo multisample = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        /* Straight alpha, same equation as draw_cpu (draw_cpu.h). */
        VkPipelineColorBlendAttachmentState blend = {.blendEnable = VK_TRUE,
                                                     .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
                                                     .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                                                     .colorBlendOp = VK_BLEND_OP_ADD,
                                                     .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
                                                     .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                                                     .alphaBlendOp = VK_BLEND_OP_ADD,
                                                     .colorWriteMask = 0xf};
        VkPipelineColorBlendStateCreateInfo color = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                     .attachmentCount = 1,
                                                     .pAttachments = &blend};
        VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                                    .dynamicStateCount = 2,
                                                    .pDynamicStates = dynamic_states};
        VkFormat target = VK_FORMAT_B8G8R8A8_UNORM;
        VkPipelineRenderingCreateInfo rendering = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                                   .colorAttachmentCount = 1,
                                                   .pColorAttachmentFormats = &target};
        VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                             .pNext = &rendering,
                                             .stageCount = 2,
                                             .pStages = stages,
                                             .pVertexInputState = &input,
                                             .pInputAssemblyState = &assembly,
                                             .pViewportState = &viewport,
                                             .pRasterizationState = &raster,
                                             .pMultisampleState = &multisample,
                                             .pColorBlendState = &color,
                                             .pDynamicState = &dynamic,
                                             .layout = vk->layout};
        r = vk->f.CreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &info, NULL, &vk->pipeline);
    }
    for (int i = 0; i < 2; ++i)
        if (modules[i])
            vk->f.DestroyShaderModule(vk->device, modules[i], NULL);
    if (r != VK_SUCCESS)
        return fail(vk, DRAW_VK_STAGE_PIPELINE, r, vk_error(r));
    return 0;
}

/* ---- per-frame resources ---- */

static int one_shot_begin(DrawVk *vk, Slot *slot)
{
    if (slot->submitted) {
        VkResult r = vk->f.WaitForFences(vk->device, 1, &slot->fence, VK_TRUE, FENCE_TIMEOUT_NS);
        if (r != VK_SUCCESS)
            return fail(vk, DRAW_VK_STAGE_FRAME, r, r == VK_TIMEOUT ? EIO : vk_error(r));
        slot->submitted = 0;
    }
    CHECK(vk, DRAW_VK_STAGE_FRAME, vk->f.ResetCommandBuffer(slot->cmd, 0));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vk, DRAW_VK_STAGE_FRAME, vk->f.BeginCommandBuffer(slot->cmd, &begin));
    return 0;
}

static int submit(DrawVk *vk, Slot *slot, int stage, VkSemaphore wait, VkSemaphore signal)
{
    CHECK(vk, stage, vk->f.EndCommandBuffer(slot->cmd));
    CHECK(vk, stage, vk->f.ResetFences(vk->device, 1, &slot->fence));
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo info = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                         .waitSemaphoreCount = wait ? 1u : 0u,
                         .pWaitSemaphores = wait ? &wait : NULL,
                         .pWaitDstStageMask = wait ? &wait_stage : NULL,
                         .commandBufferCount = 1,
                         .pCommandBuffers = &slot->cmd,
                         .signalSemaphoreCount = signal ? 1u : 0u,
                         .pSignalSemaphores = signal ? &signal : NULL};
    CHECK(vk, stage, vk->f.QueueSubmit(vk->queue, 1, &info, slot->fence));
    slot->submitted = 1;
    return 0;
}

static int wait_slot(DrawVk *vk, Slot *slot, int stage)
{
    if (!slot->submitted)
        return 0;
    VkResult r = vk->f.WaitForFences(vk->device, 1, &slot->fence, VK_TRUE, FENCE_TIMEOUT_NS);
    if (r != VK_SUCCESS)
        return fail(vk, stage, r, r == VK_TIMEOUT ? EIO : vk_error(r));
    slot->submitted = 0;
    return 0;
}

static int create_resources(DrawVk *vk)
{
    VkCommandPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                    .queueFamilyIndex = vk->family};
    CHECK(vk, DRAW_VK_STAGE_RESOURCES, vk->f.CreateCommandPool(vk->device, &pool, NULL, &vk->pool));
    for (uint32_t i = 0; i < DRAW_VK_FRAMES; ++i) {
        Slot *s = &vk->slots[i];
        VkCommandBufferAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                             .commandPool = vk->pool,
                                             .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                             .commandBufferCount = 1};
        CHECK(vk, DRAW_VK_STAGE_RESOURCES, vk->f.AllocateCommandBuffers(vk->device, &alloc, &s->cmd));
        VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        CHECK(vk, DRAW_VK_STAGE_RESOURCES, vk->f.CreateFence(vk->device, &fence, NULL, &s->fence));
        VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        CHECK(vk, DRAW_VK_STAGE_RESOURCES, vk->f.CreateSemaphore(vk->device, &sem, NULL, &s->acquired));
        if (buffer_create(vk, DRAW_VK_STAGE_RESOURCES, (VkDeviceSize)vk->config.max_instances * sizeof(DlInstance),
                          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &s->instances) ||
            buffer_create(vk, DRAW_VK_STAGE_RESOURCES, STAGING_BYTES, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &s->staging))
            return -1;
    }
    /* 1x1 transparent texture for runs whose image is missing. */
    TexFormat format;
    texture_format(DL_TEXTURE_RGBA8, &format);
    if (tex_create(vk, 0, 1, 1, &format, vk->linear, &vk->dummy))
        return -1;
    static const uint32_t clear_texel = 0;
    DlTexture src = {&clear_texel, 1, 1, 4, DL_TEXTURE_RGBA8};
    Slot *s = &vk->slots[0];
    stage_pixels(&s->staging, 0, &src, &format);
    if (one_shot_begin(vk, s))
        return -1;
    record_upload(vk, s->cmd, &s->staging, 0, &vk->dummy);
    if (submit(vk, s, DRAW_VK_STAGE_RESOURCES, VK_NULL_HANDLE, VK_NULL_HANDLE) ||
        wait_slot(vk, s, DRAW_VK_STAGE_RESOURCES))
        return -1;
    return 0;
}

static int upload_atlas(DrawVk *vk)
{
    unsigned w = 0, h = 0;
    const uint8_t *pixels = vk->config.atlas ? font_atlas_pixels(vk->config.atlas, &w, &h) : NULL;
    TexFormat format = {VK_FORMAT_R8_UNORM,
                        {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                         VK_COMPONENT_SWIZZLE_IDENTITY},
                        1};
    if (!pixels || !w || !h) { /* glyphs then sample a transparent texel */
        static const uint8_t zero = 0;
        pixels = &zero;
        w = h = 1;
    }
    if (w > DRAW_CPU_TEXTURE_LIMIT || h > DRAW_CPU_TEXTURE_LIMIT)
        return fail(vk, DRAW_VK_STAGE_ATLAS, VK_SUCCESS, EINVAL);
    if (tex_create(vk, DL_FONT_TEXTURE, w, h, &format, vk->linear, &vk->font))
        return -1;
    Buf staging;
    if (buffer_create(vk, DRAW_VK_STAGE_ATLAS, (VkDeviceSize)w * h, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &staging)) {
        int error = errno;
        buffer_destroy(vk, &staging);
        errno = error;
        return -1;
    }
    DlTexture src = {pixels, w, h, w, DL_TEXTURE_R8};
    Slot *s = &vk->slots[0];
    stage_pixels(&staging, 0, &src, &format);
    int rc = one_shot_begin(vk, s);
    if (!rc) {
        record_upload(vk, s->cmd, &staging, 0, &vk->font);
        rc = submit(vk, s, DRAW_VK_STAGE_ATLAS, VK_NULL_HANDLE, VK_NULL_HANDLE);
        if (!rc)
            rc = wait_slot(vk, s, DRAW_VK_STAGE_ATLAS);
    }
    int error = errno;
    buffer_destroy(vk, &staging);
    errno = error;
    return rc;
}

static void offscreen_destroy(DrawVk *vk)
{
    image_destroy(vk, &vk->off_image, &vk->off_memory, &vk->off_view, vk->off_bytes);
    vk->off_bytes = 0;
    buffer_destroy(vk, &vk->readback);
    vk->off_width = vk->off_height = 0;
    vk->off_valid = 0;
}

static int offscreen_create(DrawVk *vk, uint32_t width, uint32_t height)
{
    VkComponentMapping identity = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                   VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
    vk->off_width = width;
    vk->off_height = height;
    if (image_create(vk, DRAW_VK_STAGE_READBACK, width, height, VK_FORMAT_B8G8R8A8_UNORM,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, identity, &vk->off_image,
                     &vk->off_memory, &vk->off_view, &vk->off_bytes) ||
        buffer_create(vk, DRAW_VK_STAGE_READBACK, (VkDeviceSize)width * height * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      &vk->readback))
        return -1;
    return 0;
}

/* Fits the virtual canvas into the target like draw_cpu_target. */
static void fit(Target *t)
{
    float sx = (float)t->width / DL_VIRTUAL_WIDTH, sy = (float)t->height / DL_VIRTUAL_HEIGHT;
    t->scale = sx < sy ? sx : sy;
    t->offset_x = ((float)t->width - DL_VIRTUAL_WIDTH * t->scale) * 0.5f;
    t->offset_y = ((float)t->height - DL_VIRTUAL_HEIGHT * t->scale) * 0.5f;
}

/* Records clear + list into target (layout UNDEFINED -> COLOR_ATTACHMENT ->
 * PRESENT_SRC or TRANSFER_SRC + copy into the readback buffer). */
static void record(DrawVk *vk, Slot *slot, const Target *target, const DlInstance *instances, uint32_t count,
                   const DlRun *runs, uint32_t run_count, uint32_t clear_rgb)
{
    if (count > vk->config.max_instances) {
        vk->stats.dropped_instances += count - vk->config.max_instances;
        count = vk->config.max_instances;
    }
    if (count)
        memcpy(slot->instances.map, instances, (size_t)count * sizeof(DlInstance));
    VkCommandBuffer cmd = slot->cmd;
    if (slot->staged)
        for (uint32_t i = 0; i < vk->texture_count; ++i) {
            const Tex *t = &vk->textures[i];
            if (t->staged_at)
                record_upload(vk, cmd, &slot->staging, t->staged_at - 1u, t);
        }
    barrier(vk, cmd, target->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, 0,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo attachment = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = target->view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.color = {.float32 = {(float)((clear_rgb >> 16) & 255u) / 255.0f,
                                             (float)((clear_rgb >> 8) & 255u) / 255.0f,
                                             (float)(clear_rgb & 255u) / 255.0f, 1.0f}}}};
    VkRenderingInfo rendering = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                 .renderArea = {{0, 0}, {target->width, target->height}},
                                 .layerCount = 1,
                                 .colorAttachmentCount = 1,
                                 .pColorAttachments = &attachment};
    vk->f.CmdBeginRendering(cmd, &rendering);
    if (count && run_count) {
        vk->f.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->pipeline);
        VkViewport viewport = {0.0f, 0.0f, (float)target->width, (float)target->height, 0.0f, 1.0f};
        vk->f.CmdSetViewport(cmd, 0, 1, &viewport);
        float push[8] = {target->scale, target->offset_x, target->offset_y, 0.0f,
                         (float)target->width, (float)target->height, 1.0f, 0.0f};
        vk->f.CmdPushConstants(cmd, vk->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(push), push);
        VkDeviceSize offset = 0;
        vk->f.CmdBindVertexBuffers(cmd, 0, 1, &slot->instances.buffer, &offset);
        vk->f.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->layout, 0, 1, &vk->font.set, 0, NULL);
        VkDescriptorSet bound = VK_NULL_HANDLE;
        for (uint32_t r = 0; r < run_count; ++r) {
            const DlRun *run = &runs[r];
            if (run->first >= count || !run->count)
                continue;
            uint32_t n = run->count > count - run->first ? count - run->first : run->count;
            VkRect2D scissor;
            if (!draw_vk_scissor(run->clipped ? &run->clip : NULL, target->scale, target->offset_x,
                                 target->offset_y, target->width, target->height, &scissor.offset.x,
                                 &scissor.offset.y, &scissor.extent.width, &scissor.extent.height))
                continue;
            vk->f.CmdSetScissor(cmd, 0, 1, &scissor);
            if (vk->run_sets[r] != bound) {
                bound = vk->run_sets[r];
                vk->f.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->layout, 1, 1, &bound, 0, NULL);
            }
            vk->f.CmdDraw(cmd, 6, n, 0, run->first);
        }
    }
    vk->f.CmdEndRendering(cmd);
    if (target->swapchain) {
        barrier(vk, cmd, target->image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
        return;
    }
    barrier(vk, cmd, target->image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy copy = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                              .imageExtent = {target->width, target->height, 1}};
    vk->f.CmdCopyImageToBuffer(cmd, target->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, vk->readback.buffer, 1,
                               &copy);
    VkMemoryBarrier2 host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                             .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                             .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                             .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                             .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    VkDependencyInfo dep = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1,
                            .pMemoryBarriers = &host};
    vk->f.CmdPipelineBarrier2(cmd, &dep);
}

/* Readback buffer (B,G,R,A bytes) -> draw_cpu pixels (R,G,B,A bytes). */
static void convert_readback(const DrawVk *vk, uint32_t *pixels, uint32_t width, uint32_t height)
{
    const uint32_t *src = vk->readback.map;
    for (size_t i = 0; i < (size_t)width * height; ++i) {
        uint32_t v = src[i];
        pixels[i] = (v & 0xff00ff00u) | ((v >> 16) & 255u) | ((v & 255u) << 16);
    }
}

/* ---- self-test: a small scene through the GPU vs draw_cpu ---- */

static int selftest_lookup(void *context, uint32_t texture, DlTexture *out)
{
    static const uint32_t checker[16] = {0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0x80ffffffu,
                                         0xff00ff00u, 0xffff0000u, 0x80ffffffu, 0xff0000ffu,
                                         0xffff0000u, 0x80ffffffu, 0xff0000ffu, 0xff00ff00u,
                                         0x80ffffffu, 0xff0000ffu, 0xff00ff00u, 0xffff0000u};
    (void)context;
    if (texture != 7u)
        return -1;
    *out = (DlTexture){checker, 4, 4, 16, DL_TEXTURE_RGBA8};
    return 0;
}

static int selftest(DrawVk *vk)
{
    const uint32_t size = DRAW_VK_SELFTEST_SIZE;
    DrawList *dl = dl_create(64, 16);
    uint32_t *cpu = memory_calloc((size_t)size * size, sizeof(uint32_t));
    uint32_t *gpu = memory_calloc((size_t)size * size, sizeof(uint32_t));
    int rc = -1, error = ENOMEM;
    if (!dl || !cpu || !gpu)
        goto done;
    DlColor white = dl_rgb(0xedf4f8u), accent = dl_rgb(0x7eccefu);
    dl_gradient(dl, dl_make_rect(4, 4, 120, 40), 10, dl_rgb(0x304c65u), dl_rgb(0x111d2bu));
    dl_bordered_rect(dl, dl_make_rect(10, 52, 50, 30), 8, dl_rgba(0x23374cu, 0.9f), 3, accent);
    dl_circle(dl, 92, 70, 16, dl_rgba(0xf2727fu, 0.8f));
    dl_capsule(dl, 12, 100, 70, 116, 6, white);
    dl_triangle(dl, dl_make_rect(84, 92, 28, 28), dl_rgb(0x4fd1b5u), 0, 0);
    dl_image(dl, 7u, dl_make_rect(64, 8, 32, 32), dl_make_rect(0, 0, 1, 1), dl_rgb(0xffffffu), 6);
    if (vk->config.atlas)
        dl_text(dl, vk->config.atlas, FONT_ROLE_SMALL, "Ąż", 16, 40, white, NULL);
    DrawCpuSources sources = {vk->config.atlas, selftest_lookup, NULL};
    DrawCpuTarget ct = {cpu, size, size, size, 1.0f, 0.0f, 0.0f};
    error = EIO;
    if (draw_cpu_clear(&ct, 0x172638u, NULL) || draw_cpu_render(dl, &ct, &sources, NULL, NULL))
        goto done;
    Target t = {vk->off_image, vk->off_view, size, size, 1.0f, 0.0f, 0.0f, 0};
    Slot *s = &vk->slots[0];
    uint32_t count = 0, runs = 0;
    const DlInstance *in = dl_instances(dl, &count);
    const DlRun *run = dl_runs(dl, &runs);
    if (runs > vk->run_capacity)
        runs = vk->run_capacity;
    prepare_textures(vk, s, run, runs, &sources);
    int submitted = 0;
    if (!one_shot_begin(vk, s)) {
        record(vk, s, &t, in, count, run, runs, 0x172638u);
        submitted = !submit(vk, s, DRAW_VK_STAGE_SELFTEST, VK_NULL_HANDLE, VK_NULL_HANDLE);
    }
    finish_uploads(vk, s, submitted);
    vk->stats.texture_upload_pending = 0;
    if (!submitted || wait_slot(vk, s, DRAW_VK_STAGE_SELFTEST)) {
        error = errno;
        goto done;
    }
    convert_readback(vk, gpu, size, size);
    draw_vk_compare(cpu, gpu, (size_t)size * size, &vk->stats.selftest_max_diff, &vk->stats.selftest_mean_diff_x1000);
    if (vk->stats.selftest_max_diff > DRAW_VK_SELFTEST_MAX_DIFF ||
        vk->stats.selftest_mean_diff_x1000 > DRAW_VK_SELFTEST_MEAN_DIFF_X1000) {
        fail(vk, DRAW_VK_STAGE_SELFTEST, VK_SUCCESS, EIO);
        error = EIO;
        goto done;
    }
    rc = 0;
done:
    if (rc && !vk->stats.failed_stage)
        vk->stats.failed_stage = DRAW_VK_STAGE_SELFTEST;
    draw_vk_texture_forget(vk, 7u);
    dl_destroy(dl);
    memory_free(cpu);
    memory_free(gpu);
    if (rc)
        errno = error;
    return rc;
}

/* ---- life cycle ---- */

static void destroy_display(DrawVk *vk)
{
    for (uint32_t i = 0; i < MAX_SWAPCHAIN_IMAGES; ++i) {
        if (vk->views[i])
            vk->f.DestroyImageView(vk->device, vk->views[i], NULL);
        if (vk->rendered[i])
            vk->f.DestroySemaphore(vk->device, vk->rendered[i], NULL);
        vk->views[i] = VK_NULL_HANDLE;
        vk->rendered[i] = VK_NULL_HANDLE;
        vk->images[i] = VK_NULL_HANDLE;
    }
    if (vk->swapchain && vk->f.DestroySwapchainKHR)
        vk->f.DestroySwapchainKHR(vk->device, vk->swapchain, NULL);
    if (vk->surface && vk->f.DestroySurfaceKHR)
        vk->f.DestroySurfaceKHR(vk->instance, vk->surface, NULL);
    vk->swapchain = VK_NULL_HANDLE;
    vk->surface = VK_NULL_HANDLE;
    vk->image_count = 0;
    vk->stats.display_attached = 0;
}

void draw_vk_shutdown(DrawVk *vk)
{
    if (!vk)
        return;
    int error = errno;
    if (vk->device) {
        /* A frame drawn but never presented holds an acquired image and a
         * signalled semaphore: hand it to the presentation engine first. */
        if (vk->acquired)
            (void)draw_vk_present(vk);
        if (vk->f.DeviceWaitIdle)
            vk->f.DeviceWaitIdle(vk->device);
        destroy_display(vk);
        while (vk->texture_count)
            remove_texture(vk, vk->texture_count - 1);
        tex_destroy(vk, &vk->cpu_frame);
        tex_destroy(vk, &vk->font);
        tex_destroy(vk, &vk->dummy);
        offscreen_destroy(vk);
        for (uint32_t i = 0; i < DRAW_VK_FRAMES; ++i) {
            Slot *s = &vk->slots[i];
            buffer_destroy(vk, &s->instances);
            buffer_destroy(vk, &s->staging);
            buffer_destroy(vk, &s->frame_staging);
            if (s->acquired)
                vk->f.DestroySemaphore(vk->device, s->acquired, NULL);
            if (s->fence)
                vk->f.DestroyFence(vk->device, s->fence, NULL);
        }
        if (vk->pool)
            vk->f.DestroyCommandPool(vk->device, vk->pool, NULL);
        if (vk->pipeline)
            vk->f.DestroyPipeline(vk->device, vk->pipeline, NULL);
        if (vk->layout)
            vk->f.DestroyPipelineLayout(vk->device, vk->layout, NULL);
        if (vk->descriptors)
            vk->f.DestroyDescriptorPool(vk->device, vk->descriptors, NULL);
        if (vk->set_layout)
            vk->f.DestroyDescriptorSetLayout(vk->device, vk->set_layout, NULL);
        if (vk->linear)
            vk->f.DestroySampler(vk->device, vk->linear, NULL);
        if (vk->nearest)
            vk->f.DestroySampler(vk->device, vk->nearest, NULL);
        vk->f.DestroyDevice(vk->device, NULL);
    }
    if (vk->instance && vk->f.DestroyInstance)
        vk->f.DestroyInstance(vk->instance, NULL);
    memory_free(vk->textures);
    memory_free(vk->run_sets);
    memset(vk, 0, sizeof(*vk));
    memory_free(vk);
    errno = error;
}

int draw_vk_available(void) { return 1; }

int draw_vk_init(DrawVk **out, const DrawVkConfig *config)
{
    if (!out || !config || config->max_instances > DL_INSTANCE_LIMIT ||
        (config->width && (config->width > DRAW_CPU_SIZE_LIMIT || config->width < 16u)) ||
        (config->height && (config->height > DRAW_CPU_SIZE_LIMIT || config->height < 16u))) {
        errno = EINVAL;
        return -1;
    }
    *out = NULL;
    if (!config->offscreen && display_claimed_flag) {
        errno = EPERM; /* one display owner per process */
        return -1;
    }
    DrawVk *vk = memory_calloc(1, sizeof(*vk));
    if (!vk)
        return -1;
    vk->created_us = now_us();
    vk->config = *config;
    if (!vk->config.max_instances)
        vk->config.max_instances = DL_DEFAULT_INSTANCES;
    if (!vk->config.width || !vk->config.height) {
        vk->config.width = DRAW_VK_WIDTH;
        vk->config.height = DRAW_VK_HEIGHT;
    }
    vk->stats.direct_free = vk->config.direct_free ? vk->config.direct_free : direct_free_bytes();
    if (!vk->config.texture_budget)
        vk->config.texture_budget = draw_vk_texture_budget(vk->stats.direct_free);
    vk->stats.texture_budget = vk->budget_initial = vk->config.texture_budget;
    vk->run_capacity = DL_RUN_LIMIT;
    vk->textures = memory_calloc(DRAW_VK_TEXTURE_LIMIT, sizeof(Tex));
    vk->run_sets = memory_calloc(vk->run_capacity, sizeof(VkDescriptorSet));
    if (!vk->textures || !vk->run_sets) {
        draw_vk_shutdown(vk);
        errno = ENOMEM;
        return -1;
    }
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    /* RADV's default cache lives in the title folder (/app0), which the
     * updater hashes: keep it off (2 pipelines compile in milliseconds). */
    setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
#endif
    last_stage = last_result = 0;
    /* Everything that can fail happens here, before the display is touched.
     * The self-test draws a 128x128 window of the canvas at scale 1. */
    if (load_global(vk) || create_instance(vk) || pick_device(vk) || create_device(vk) || create_pipeline(vk) ||
        create_resources(vk) || upload_atlas(vk))
        goto failed;
    if (!config->skip_selftest &&
        (offscreen_create(vk, DRAW_VK_SELFTEST_SIZE, DRAW_VK_SELFTEST_SIZE) || selftest(vk)))
        goto failed;
    offscreen_destroy(vk);
    if (vk->config.offscreen && offscreen_create(vk, vk->config.width, vk->config.height))
        goto failed;
    vk->stats.init_us = now_us() - vk->created_us;
    *out = vk;
    return 0;
failed:;
    int error = errno;
    draw_vk_shutdown(vk);
    errno = error;
    return -1;
}

/* ---- display (point of no return) ---- */

static int attach_steps(DrawVk *vk)
{
    uint64_t start = now_us();
    VkDisplayPropertiesKHR displays[4];
    uint32_t count = 4;
    VkResult r = vk->f.GetPhysicalDeviceDisplayPropertiesKHR(vk->physical, &count, displays);
    if (r < 0)
        return fail(vk, DRAW_VK_STAGE_DISPLAY, r, vk_error(r));
    if (!count)
        return fail(vk, DRAW_VK_STAGE_DISPLAY, VK_ERROR_INITIALIZATION_FAILED, ENODEV);
    /* POINT OF NO RETURN: on RADV/PS5 this opens VideoOut for the process. */
    display_claimed_flag = 1;
    vk->stats.display_claimed = 1;
    VkDisplayModePropertiesKHR modes[16];
    uint32_t mode_count = 16;
    r = vk->f.GetDisplayModePropertiesKHR(vk->physical, displays[0].display, &mode_count, modes);
    if (r < 0)
        return fail(vk, DRAW_VK_STAGE_MODE, r, vk_error(r));
    VkDisplayModeKHR mode = VK_NULL_HANDLE;
    uint32_t best = UINT32_MAX, refresh = 0;
    for (uint32_t i = 0; i < mode_count && i < 16u; ++i) {
        const VkDisplayModeParametersKHR *p = &modes[i].parameters;
        if (p->visibleRegion.width != vk->config.width || p->visibleRegion.height != vk->config.height)
            continue;
        uint32_t distance = p->refreshRate > 59940u ? p->refreshRate - 59940u : 59940u - p->refreshRate;
        if (distance < best) {
            best = distance;
            mode = modes[i].displayMode;
            refresh = p->refreshRate;
        }
    }
    if (!mode || best > 1000u)
        return fail(vk, DRAW_VK_STAGE_MODE, VK_ERROR_FORMAT_NOT_SUPPORTED, ENODEV);
    vk->stats.refresh_mhz = refresh; /* the UI schedule follows this mode (ui_render_period_us) */
    VkDisplaySurfaceCreateInfoKHR surface = {.sType = VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR,
                                             .displayMode = mode,
                                             .planeIndex = 0,
                                             .planeStackIndex = 0,
                                             .transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
                                             .globalAlpha = 1.0f,
                                             .alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR,
                                             .imageExtent = {vk->config.width, vk->config.height}};
    CHECK(vk, DRAW_VK_STAGE_SURFACE, vk->f.CreateDisplayPlaneSurfaceKHR(vk->instance, &surface, NULL, &vk->surface));
    VkBool32 supported = VK_FALSE;
    CHECK(vk, DRAW_VK_STAGE_SURFACE,
          vk->f.GetPhysicalDeviceSurfaceSupportKHR(vk->physical, vk->family, vk->surface, &supported));
    if (!supported)
        return fail(vk, DRAW_VK_STAGE_SURFACE, VK_ERROR_SURFACE_LOST_KHR, ENODEV);
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vk, DRAW_VK_STAGE_SWAPCHAIN, vk->f.GetPhysicalDeviceSurfaceCapabilitiesKHR(vk->physical, vk->surface, &caps));
    VkSurfaceFormatKHR formats[16];
    uint32_t format_count = 16;
    r = vk->f.GetPhysicalDeviceSurfaceFormatsKHR(vk->physical, vk->surface, &format_count, formats);
    if (r < 0)
        return fail(vk, DRAW_VK_STAGE_SWAPCHAIN, r, vk_error(r));
    int unorm = 0;
    for (uint32_t i = 0; i < format_count && i < 16u; ++i)
        unorm |= formats[i].format == VK_FORMAT_B8G8R8A8_UNORM;
    if (!unorm)
        return fail(vk, DRAW_VK_STAGE_SWAPCHAIN, VK_ERROR_FORMAT_NOT_SUPPORTED, ENODEV);
    uint32_t images = caps.minImageCount > 3u ? caps.minImageCount : 3u;
    if (caps.maxImageCount && images > caps.maxImageCount)
        images = caps.maxImageCount;
    VkCompositeAlphaFlagBitsKHR alpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                                            ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                            : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    VkSwapchainCreateInfoKHR info = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                                     .surface = vk->surface,
                                     .minImageCount = images,
                                     .imageFormat = VK_FORMAT_B8G8R8A8_UNORM,
                                     .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
                                     .imageExtent = {vk->config.width, vk->config.height},
                                     .imageArrayLayers = 1,
                                     .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                   VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                     .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                     .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
                                     .compositeAlpha = alpha,
                                     .presentMode = VK_PRESENT_MODE_FIFO_KHR,
                                     .clipped = VK_TRUE};
    CHECK(vk, DRAW_VK_STAGE_SWAPCHAIN, vk->f.CreateSwapchainKHR(vk->device, &info, NULL, &vk->swapchain));
    uint32_t n = MAX_SWAPCHAIN_IMAGES;
    r = vk->f.GetSwapchainImagesKHR(vk->device, vk->swapchain, &n, vk->images);
    if (r < 0 || !n)
        return fail(vk, DRAW_VK_STAGE_SWAPCHAIN, r < 0 ? r : VK_ERROR_INITIALIZATION_FAILED, r < 0 ? vk_error(r) : EIO);
    vk->image_count = n > MAX_SWAPCHAIN_IMAGES ? MAX_SWAPCHAIN_IMAGES : n;
    for (uint32_t i = 0; i < vk->image_count; ++i) {
        VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                      .image = vk->images[i],
                                      .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                      .format = VK_FORMAT_B8G8R8A8_UNORM,
                                      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        CHECK(vk, DRAW_VK_STAGE_SWAPCHAIN, vk->f.CreateImageView(vk->device, &view, NULL, &vk->views[i]));
        VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        CHECK(vk, DRAW_VK_STAGE_SWAPCHAIN, vk->f.CreateSemaphore(vk->device, &sem, NULL, &vk->rendered[i]));
    }
    vk->stats.swapchain_images = vk->image_count;
    vk->stats.display_attached = 1;
    vk->stats.display_us = now_us() - start;
    return 0;
}

int draw_vk_attach_display(DrawVk *vk)
{
    if (!vk || !vk->device) {
        errno = EINVAL;
        return -1;
    }
    if (vk->config.offscreen || !vk->display_extensions || vk->swapchain) {
        errno = EPERM;
        return -1;
    }
    if (!attach_steps(vk))
        return 0;
    /* Release the partial surface/swapchain/views/semaphores so a retry (or
     * the shutdown) starts clean; the VideoOut claim itself stays. */
    int error = errno;
    destroy_display(vk);
    errno = error;
    return -1;
}

/* ---- frames ---- */

/* Replaces a semaphore whose state is unknown after a failed submit/present
 * (a failed vkQueuePresentKHR may leave its wait semaphore signalled and a
 * failed submit its acquire semaphore): reusing it would signal a signalled
 * semaphore. The GPU is idle first, so nothing still refers to it. A failed
 * create leaves VK_NULL_HANDLE; begin_frame retries before acquiring. */
static void renew_semaphore(DrawVk *vk, VkSemaphore *semaphore)
{
    if (vk->f.DeviceWaitIdle)
        vk->f.DeviceWaitIdle(vk->device);
    if (*semaphore)
        vk->f.DestroySemaphore(vk->device, *semaphore, NULL);
    *semaphore = VK_NULL_HANDLE;
    VkSemaphoreCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore fresh = VK_NULL_HANDLE;
    if (vk->f.CreateSemaphore(vk->device, &info, NULL, &fresh) == VK_SUCCESS)
        *semaphore = fresh;
}

static int ensure_semaphore(DrawVk *vk, VkSemaphore *semaphore)
{
    if (*semaphore)
        return 0;
    VkSemaphoreCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore fresh = VK_NULL_HANDLE;
    VkResult r = vk->f.CreateSemaphore(vk->device, &info, NULL, &fresh);
    if (r != VK_SUCCESS)
        return fail(vk, DRAW_VK_STAGE_FRAME, r, vk_error(r));
    *semaphore = fresh;
    return 0;
}

static int prepare_frame(DrawVk *vk, Slot *slot)
{
    if (!vk->config.offscreen && !vk->stats.display_attached) {
        errno = EPERM;
        return -1;
    }
    if (vk->acquired) { /* previous frame never presented */
        errno = EPERM;
        return -1;
    }
    if (!vk->config.offscreen) {
        if (ensure_semaphore(vk, &slot->acquired))
            return -1;
        for (uint32_t i = 0; i < vk->image_count; ++i)
            if (ensure_semaphore(vk, &vk->rendered[i]))
                return -1;
    }
    return wait_slot(vk, slot, DRAW_VK_STAGE_FRAME);
}

static int begin_frame(DrawVk *vk, Slot *slot, Target *target)
{
    if (one_shot_begin(vk, slot))
        return -1;
    memset(target, 0, sizeof(*target));
    if (vk->config.offscreen) {
        target->image = vk->off_image;
        target->view = vk->off_view;
        target->width = vk->off_width;
        target->height = vk->off_height;
    } else {
        uint32_t index = 0;
        uint64_t acquire_start = now_us();   /* item 60: a long acquire = every image queued (ui_render pacing) */
        VkResult r = vk->f.AcquireNextImageKHR(vk->device, vk->swapchain, FENCE_TIMEOUT_NS, slot->acquired,
                                               VK_NULL_HANDLE, &index);
        vk->stats.last_acquire_us = now_us() - acquire_start;
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
            vk->f.EndCommandBuffer(slot->cmd);
            return fail(vk, DRAW_VK_STAGE_FRAME, r, vk_error(r));
        }
        if (index >= vk->image_count) {
            vk->f.EndCommandBuffer(slot->cmd);
            return fail(vk, DRAW_VK_STAGE_FRAME, VK_ERROR_UNKNOWN, EIO);
        }
        vk->image_index = index;
        vk->acquired = 1;
        target->image = vk->images[index];
        target->view = vk->views[index];
        target->width = vk->config.width;
        target->height = vk->config.height;
        target->swapchain = 1;
    }
    fit(target);
    return 0;
}

/* A frame failed between acquire and submit: consume the acquire semaphore
 * and give the image back with an empty submit + present, so the swapchain
 * and the semaphores stay usable for the next frame (or the CPU fallback). */
static void abandon_frame(DrawVk *vk, Slot *slot)
{
    if (!vk->acquired)
        return;
    int error = errno;
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo info = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                         .waitSemaphoreCount = 1,
                         .pWaitSemaphores = &slot->acquired,
                         .pWaitDstStageMask = &wait_stage,
                         .signalSemaphoreCount = 1,
                         .pSignalSemaphores = &vk->rendered[vk->image_index]};
    if (vk->f.QueueSubmit(vk->queue, 1, &info, VK_NULL_HANDLE) == VK_SUCCESS) {
        VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                    .waitSemaphoreCount = 1,
                                    .pWaitSemaphores = &vk->rendered[vk->image_index],
                                    .swapchainCount = 1,
                                    .pSwapchains = &vk->swapchain,
                                    .pImageIndices = &vk->image_index};
        VkResult r = vk->f.QueuePresentKHR(vk->queue, &present);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR)
            renew_semaphore(vk, &vk->rendered[vk->image_index]);
    } else {
        renew_semaphore(vk, &slot->acquired); /* still signalled by the acquire */
    }
    vk->acquired = 0;
    errno = error;
}

static int end_frame(DrawVk *vk, Slot *slot, int stage)
{
    int rc = submit(vk, slot, stage, vk->config.offscreen ? VK_NULL_HANDLE : slot->acquired,
                    vk->config.offscreen ? VK_NULL_HANDLE : vk->rendered[vk->image_index]);
    if (rc) {
        abandon_frame(vk, slot);
        return -1;
    }
    vk->last_slot = vk->slot;
    vk->slot = (vk->slot + 1u) % DRAW_VK_FRAMES;
    ++vk->frame;
    ++vk->stats.frames;
    if (vk->config.texture_budget < vk->budget_initial && vk->frame >= vk->budget_frame + DRAW_VK_OOM_REGROW_FRAMES) {
        uint64_t grown = vk->config.texture_budget * 2u; /* no OOM for a while: double back towards the start */
        vk->config.texture_budget = vk->stats.texture_budget = grown < vk->budget_initial ? grown : vk->budget_initial;
        vk->budget_frame = vk->frame;
    }
    if (vk->config.offscreen)
        vk->off_valid = 1;
    return 0;
}

int draw_vk_frame(DrawVk *vk, const DrawList *dl, const DrawCpuSources *sources, uint32_t clear_rgb)
{
    if (!vk || !vk->device || !dl) {
        errno = EINVAL;
        return -1;
    }
    Slot *slot = &vk->slots[vk->slot];
    Target target;
    if (prepare_frame(vk, slot))
        return -1;
    uint32_t count = 0, run_count = 0;
    const DlInstance *instances = dl_instances(dl, &count);
    const DlRun *runs = dl_runs(dl, &run_count);
    if (run_count > vk->run_capacity)
        run_count = vk->run_capacity;
    prepare_textures(vk, slot, runs, run_count, sources);
    int rc = begin_frame(vk, slot, &target);
    if (!rc) {
        record(vk, slot, &target, instances, count, runs, run_count, clear_rgb & 0xffffffu);
        rc = end_frame(vk, slot, DRAW_VK_STAGE_FRAME);
    }
    int error = errno;
    finish_uploads(vk, slot, !rc);
    errno = error;
    return rc;
}

uint32_t *draw_vk_raster_scratch(DrawVk *vk)
{
    if (!vk || !vk->device) { errno = EINVAL; return NULL; }
    Slot *slot = &vk->slots[vk->slot];
    if (slot->staging.size < DRAW_VK_WIDTH * DRAW_VK_HEIGHT * 4u) { errno = ENOMEM; return NULL; }
    if (prepare_frame(vk, slot)) return NULL;
    return slot->staging.map;
}

int draw_vk_frame_pixels(DrawVk *vk, const uint32_t *pixels, uint32_t width, uint32_t height, uint32_t stride)
{
    if (!vk || !vk->device || !pixels || !width || !height || width > DRAW_CPU_SIZE_LIMIT ||
        height > DRAW_CPU_SIZE_LIMIT || (stride && stride < width) || (stride ? stride : width) > DRAW_CPU_SIZE_LIMIT) {
        errno = EINVAL;
        return -1;
    }
    TexFormat format;
    texture_format(DL_TEXTURE_RGBA8, &format);
    if (vk->cpu_frame.image && (vk->cpu_frame.width != width || vk->cpu_frame.height != height)) {
        if (vk->f.DeviceWaitIdle)
            vk->f.DeviceWaitIdle(vk->device);
        tex_destroy(vk, &vk->cpu_frame);
    }
    if (!vk->cpu_frame.image && tex_create(vk, CPU_FRAME_TEXTURE, width, height, &format, vk->nearest, &vk->cpu_frame))
        return fail(vk, DRAW_VK_STAGE_CPU_FRAME, VK_SUCCESS, errno);
    VkDeviceSize bytes = (VkDeviceSize)width * height * 4u;
    Slot *slot = &vk->slots[vk->slot];
    if (prepare_frame(vk, slot))
        return -1;
    Buf *upload = &slot->frame_staging;
    if (pixels == slot->staging.map) {
        if (bytes > slot->staging.size || (stride && stride != width)) { errno = EINVAL; return -1; }
        upload = &slot->staging;
    } else if (slot->frame_staging.size < bytes) {
        buffer_destroy(vk, &slot->frame_staging);
        if (buffer_create(vk, DRAW_VK_STAGE_CPU_FRAME, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &slot->frame_staging)) {
            int error = errno;
            buffer_destroy(vk, &slot->frame_staging);
            errno = error;
            return -1;
        }
    }
    DlTexture src = {pixels, width, height, (stride ? stride : width) * 4u, DL_TEXTURE_RGBA8};
    if (upload == &slot->frame_staging) stage_pixels(upload, 0, &src, &format);
    Target target;
    if (begin_frame(vk, slot, &target))
        return -1;
    record_upload(vk, slot->cmd, upload, 0, &vk->cpu_frame);
    /* One opaque quad over the whole target; nearest sampling at texel centres. */
    DlInstance quad;
    memset(&quad, 0, sizeof(quad));
    float w = (float)target.width / target.scale, h = (float)target.height / target.scale;
    quad.rect[0] = -target.offset_x / target.scale;
    quad.rect[1] = -target.offset_y / target.scale;
    quad.rect[2] = w;
    quad.rect[3] = h;
    for (int i = 0; i < 4; ++i)
        quad.color_top[i] = quad.color_bottom[i] = 1.0f;
    quad.params[3] = (float)DL_SHAPE_IMAGE;
    quad.extra[2] = quad.extra[3] = 1.0f;
    memcpy(slot->instances.map, &quad, sizeof(quad));
    VkCommandBuffer cmd = slot->cmd;
    barrier(vk, cmd, target.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, 0,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo attachment = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                            .imageView = target.view,
                                            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                            .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo rendering = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                 .renderArea = {{0, 0}, {target.width, target.height}},
                                 .layerCount = 1,
                                 .colorAttachmentCount = 1,
                                 .pColorAttachments = &attachment};
    vk->f.CmdBeginRendering(cmd, &rendering);
    vk->f.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->pipeline);
    VkViewport viewport = {0.0f, 0.0f, (float)target.width, (float)target.height, 0.0f, 1.0f};
    vk->f.CmdSetViewport(cmd, 0, 1, &viewport);
    VkRect2D scissor = {{0, 0}, {target.width, target.height}};
    vk->f.CmdSetScissor(cmd, 0, 1, &scissor);
    float push[8] = {target.scale, target.offset_x, target.offset_y, 0.0f, (float)target.width,
                     (float)target.height, 1.0f, 0.0f};
    vk->f.CmdPushConstants(cmd, vk->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(push), push);
    VkDeviceSize offset = 0;
    vk->f.CmdBindVertexBuffers(cmd, 0, 1, &slot->instances.buffer, &offset);
    VkDescriptorSet sets[2] = {vk->font.set, vk->cpu_frame.set};
    vk->f.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->layout, 0, 2, sets, 0, NULL);
    vk->f.CmdDraw(cmd, 6, 1, 0, 0);
    vk->f.CmdEndRendering(cmd);
    if (target.swapchain) {
        barrier(vk, cmd, target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
    } else {
        barrier(vk, cmd, target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy copy = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                  .imageExtent = {target.width, target.height, 1}};
        vk->f.CmdCopyImageToBuffer(cmd, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, vk->readback.buffer, 1,
                                   &copy);
        VkMemoryBarrier2 host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                 .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                                 .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                 .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                                 .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
        VkDependencyInfo dep = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1,
                                .pMemoryBarriers = &host};
        vk->f.CmdPipelineBarrier2(cmd, &dep);
    }
    if (end_frame(vk, slot, DRAW_VK_STAGE_CPU_FRAME))
        return -1;
    ++vk->stats.cpu_frames;
    return 0;
}

int draw_vk_present(DrawVk *vk)
{
    if (!vk || !vk->device) {
        errno = EINVAL;
        return -1;
    }
    if (vk->config.offscreen)
        return 0;
    if (!vk->acquired) {
        errno = EPERM;
        return -1;
    }
    vk->acquired = 0;
    VkPresentInfoKHR info = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                             .waitSemaphoreCount = 1,
                             .pWaitSemaphores = &vk->rendered[vk->image_index],
                             .swapchainCount = 1,
                             .pSwapchains = &vk->swapchain,
                             .pImageIndices = &vk->image_index};
    VkResult r = vk->f.QueuePresentKHR(vk->queue, &info);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        int rc = fail(vk, DRAW_VK_STAGE_PRESENT, r, vk_error(r));
        int error = errno;
        renew_semaphore(vk, &vk->rendered[vk->image_index]);
        errno = error;
        return rc;
    }
    if (!vk->stats.presents++)
        vk->stats.first_present_us = now_us() - vk->created_us;
    return 0;
}

int draw_vk_readback(DrawVk *vk, uint32_t *pixels, uint32_t width, uint32_t height)
{
    if (!vk || !vk->device || !pixels) {
        errno = EINVAL;
        return -1;
    }
    if (!vk->config.offscreen || !vk->off_valid || width != vk->off_width || height != vk->off_height) {
        errno = vk->config.offscreen && vk->off_valid ? EINVAL : EPERM;
        return -1;
    }
    if (wait_slot(vk, &vk->slots[vk->last_slot], DRAW_VK_STAGE_READBACK))
        return -1;
    convert_readback(vk, pixels, width, height);
    return 0;
}

void draw_vk_stats(const DrawVk *vk, DrawVkStats *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    if (!vk)
        return;
    *out = vk->stats;
    out->textures = vk->texture_count;
    out->display_claimed = vk->stats.display_claimed;
}

#else /* !PS5PCGL_GPU: the default build carries no Vulkan code. */

int draw_vk_available(void) { return 0; }

int draw_vk_init(DrawVk **out, const DrawVkConfig *config)
{
    (void)config;
    if (out)
        *out = NULL;
    errno = ENOSYS;
    return -1;
}

int draw_vk_attach_display(DrawVk *vk)
{
    (void)vk;
    errno = ENOSYS;
    return -1;
}

int draw_vk_frame(DrawVk *vk, const DrawList *dl, const DrawCpuSources *sources, uint32_t clear_rgb)
{
    (void)vk;
    (void)dl;
    (void)sources;
    (void)clear_rgb;
    errno = ENOSYS;
    return -1;
}

int draw_vk_present(DrawVk *vk)
{
    (void)vk;
    errno = ENOSYS;
    return -1;
}

uint32_t *draw_vk_raster_scratch(DrawVk *vk)
{
    (void)vk;
    errno = ENOSYS;
    return NULL;
}

int draw_vk_frame_pixels(DrawVk *vk, const uint32_t *pixels, uint32_t width, uint32_t height, uint32_t stride)
{
    (void)vk;
    (void)pixels;
    (void)width;
    (void)height;
    (void)stride;
    errno = ENOSYS;
    return -1;
}

int draw_vk_readback(DrawVk *vk, uint32_t *pixels, uint32_t width, uint32_t height)
{
    (void)vk;
    (void)pixels;
    (void)width;
    (void)height;
    errno = ENOSYS;
    return -1;
}

void draw_vk_texture_forget(DrawVk *vk, uint32_t texture)
{
    (void)vk;
    (void)texture;
}

void draw_vk_stats(const DrawVk *vk, DrawVkStats *out)
{
    (void)vk;
    if (out)
        memset(out, 0, sizeof(*out));
}

void draw_vk_shutdown(DrawVk *vk) { (void)vk; }
#endif
