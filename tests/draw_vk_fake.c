/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fake Vulkan driver for draw_vk host tests (no GPU on the Mac).
 *
 * Implements exactly the entry points draw_vk.c loads, tracks every object
 * (live counts per kind, parent checks, implicit frees of pool children),
 * executes command buffers synchronously at submit (fences/semaphores become
 * signalled), records draws/scissors/copies of the last submission, models one
 * display with the PS5 mode list and a FIFO swapchain, and injects a failure
 * at the N-th fallible call (fake_fail_at). Image contents are not rasterised:
 * a copy image->buffer writes a deterministic B,G,R,A pattern (or zeros). */
#define VK_NO_PROTOTYPES
#include "draw_vk_fake.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { K_INSTANCE = 1, K_PHYSICAL, K_DEVICE, K_QUEUE, K_FENCE, K_SEMAPHORE, K_POOL, K_CMD, K_BUFFER, K_IMAGE, K_VIEW,
       K_MEMORY, K_SAMPLER, K_SET_LAYOUT, K_DESC_POOL, K_SET, K_LAYOUT, K_SHADER, K_PIPELINE, K_SURFACE,
       K_SWAPCHAIN, K_SWAP_IMAGE, K_DISPLAY, K_MODE, K_KINDS };

typedef struct Obj {
    int kind;
    struct Obj *parent, *bound;
    unsigned char *data; /* memory */
    VkDeviceSize size, offset;
    uint32_t width, height, format;
    int signaled, recording, ended, mapped;
    uint32_t current;
} Obj;

FakeState fake;
static Obj *live_objects[1 << 14];
static unsigned live_total;
static Obj physical_obj = {.kind = K_PHYSICAL}, queue_obj = {.kind = K_QUEUE}, display_obj = {.kind = K_DISPLAY};
static Obj mode_objs[5] = {{.kind = K_MODE}, {.kind = K_MODE}, {.kind = K_MODE}, {.kind = K_MODE}, {.kind = K_MODE}};
static Obj swap_images[FAKE_SWAPCHAIN_IMAGES];

static void die(const char *what)
{
    fprintf(stderr, "fake vulkan misuse: %s\n", what);
    abort();
}

static Obj *make(int kind, Obj *parent)
{
    Obj *o = calloc(1, sizeof(*o));
    if (!o)
        die("calloc");
    o->kind = kind;
    o->parent = parent;
    ++fake.live[kind];
    for (unsigned i = 0; i < sizeof(live_objects) / sizeof(live_objects[0]); ++i)
        if (!live_objects[i]) {
            live_objects[i] = o;
            ++live_total;
            return o;
        }
    die("too many objects");
    return NULL;
}

static void drop(Obj *o, int kind)
{
    if (!o)
        return;
    if (o->kind != kind)
        die("destroy with wrong handle kind");
    for (unsigned i = 0; i < sizeof(live_objects) / sizeof(live_objects[0]); ++i)
        if (live_objects[i] == o) {
            live_objects[i] = NULL;
            --live_total;
            --fake.live[kind];
            free(o->data);
            free(o);
            return;
        }
    die("destroy of unknown or freed object");
}

static void drop_children(Obj *parent, int kind)
{
    for (unsigned i = 0; i < sizeof(live_objects) / sizeof(live_objects[0]); ++i)
        if (live_objects[i] && live_objects[i]->kind == kind && live_objects[i]->parent == parent)
            drop(live_objects[i], kind);
}

static Obj *check(const void *handle, int kind)
{
    Obj *o = (Obj *)handle;
    if (!o || o->kind != kind)
        die("bad handle");
    return o;
}

static VkResult fallible(void)
{
    ++fake.calls;
    if (fake.fail_at && fake.calls == fake.fail_at)
        return fake.fail_result ? fake.fail_result : VK_ERROR_OUT_OF_DEVICE_MEMORY;
    return VK_SUCCESS;
}

static void log_cmd(int type, int64_t a, int64_t b, int64_t c, int64_t d)
{
    if (fake.recorded < FAKE_LOG)
        fake.log[fake.recorded++] = (FakeCmd){type, {a, b, c, d}};
}

#define F(ret, name, ...) static VKAPI_ATTR ret VKAPI_CALL fake_##name(__VA_ARGS__)

/* ---- global / instance ---- */
F(VkResult, EnumerateInstanceExtensionProperties, const char *layer, uint32_t *count, VkExtensionProperties *props)
{
    (void)layer;
    VkResult r = fallible();
    if (r)
        return r;
    const char *names[] = {"VK_KHR_surface", "VK_KHR_display"};
    uint32_t n = fake.no_display ? 0u : 2u;
    if (!props) {
        *count = n;
        return VK_SUCCESS;
    }
    uint32_t k = *count < n ? *count : n;
    for (uint32_t i = 0; i < k; ++i)
        snprintf(props[i].extensionName, sizeof(props[i].extensionName), "%s", names[i]);
    *count = k;
    return k < n ? VK_INCOMPLETE : VK_SUCCESS;
}

F(VkResult, CreateInstance, const VkInstanceCreateInfo *info, const VkAllocationCallbacks *a, VkInstance *out)
{
    (void)a;
    VkResult r = fallible();
    if (r)
        return r;
    if (!info || !info->pApplicationInfo || info->pApplicationInfo->apiVersion < VK_API_VERSION_1_3)
        die("instance info");
    fake.instance_extensions = info->enabledExtensionCount;
    *out = (VkInstance)make(K_INSTANCE, NULL);
    return VK_SUCCESS;
}

F(void, DestroyInstance, VkInstance instance, const VkAllocationCallbacks *a)
{
    (void)a;
    if (!instance)
        return;
    if (fake.live[K_DEVICE] || fake.live[K_SURFACE])
        die("instance destroyed before its children");
    drop((Obj *)instance, K_INSTANCE);
}

F(VkResult, EnumeratePhysicalDevices, VkInstance instance, uint32_t *count, VkPhysicalDevice *out)
{
    check(instance, K_INSTANCE);
    VkResult r = fallible();
    if (r)
        return r;
    if (fake.no_device) {
        *count = 0;
        return VK_SUCCESS;
    }
    if (out && *count)
        out[0] = (VkPhysicalDevice)&physical_obj;
    *count = 1;
    return VK_SUCCESS;
}

F(void, GetPhysicalDeviceProperties, VkPhysicalDevice p, VkPhysicalDeviceProperties *props)
{
    check(p, K_PHYSICAL);
    memset(props, 0, sizeof(*props));
    props->apiVersion = fake.old_api ? VK_API_VERSION_1_2 : VK_API_VERSION_1_4;
    snprintf(props->deviceName, sizeof(props->deviceName), "fake RADV");
}

F(void, GetPhysicalDeviceQueueFamilyProperties, VkPhysicalDevice p, uint32_t *count, VkQueueFamilyProperties *out)
{
    check(p, K_PHYSICAL);
    if (out && *count) {
        memset(out, 0, sizeof(*out));
        out[0].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
        out[0].queueCount = 1;
    }
    *count = 1;
}

F(void, GetPhysicalDeviceMemoryProperties, VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties *out)
{
    check(p, K_PHYSICAL);
    memset(out, 0, sizeof(*out));
    out->memoryTypeCount = 2;
    out->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    out->memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    out->memoryHeapCount = 1;
    out->memoryHeaps[0].size = (VkDeviceSize)1 << 32;
}

F(void, GetPhysicalDeviceFormatProperties, VkPhysicalDevice p, VkFormat f, VkFormatProperties *out)
{
    (void)f;
    check(p, K_PHYSICAL);
    memset(out, 0, sizeof(*out));
}

F(VkResult, EnumerateDeviceExtensionProperties, VkPhysicalDevice p, const char *layer, uint32_t *count,
  VkExtensionProperties *props)
{
    (void)layer;
    check(p, K_PHYSICAL);
    VkResult r = fallible();
    if (r)
        return r;
    if (!props) {
        *count = fake.no_display ? 0u : 1u;
        return VK_SUCCESS;
    }
    if (*count && !fake.no_display)
        snprintf(props[0].extensionName, sizeof(props[0].extensionName), "VK_KHR_swapchain");
    return VK_SUCCESS;
}

F(VkResult, CreateDevice, VkPhysicalDevice p, const VkDeviceCreateInfo *info, const VkAllocationCallbacks *a,
  VkDevice *out)
{
    (void)a;
    check(p, K_PHYSICAL);
    VkResult r = fallible();
    if (r)
        return r;
    const VkPhysicalDeviceVulkan13Features *f13 = info->pNext;
    if (!f13 || f13->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES || !f13->dynamicRendering ||
        !f13->synchronization2)
        die("device features");
    fake.device_extensions = info->enabledExtensionCount;
    *out = (VkDevice)make(K_DEVICE, NULL);
    return VK_SUCCESS;
}

/* ---- display ---- */
F(VkResult, GetPhysicalDeviceDisplayPropertiesKHR, VkPhysicalDevice p, uint32_t *count, VkDisplayPropertiesKHR *out)
{
    check(p, K_PHYSICAL);
    VkResult r = fallible();
    if (r)
        return r;
    if (out && *count) {
        memset(out, 0, sizeof(*out));
        out[0].display = (VkDisplayKHR)&display_obj;
        out[0].physicalResolution = (VkExtent2D){3840, 2160};
    }
    *count = 1;
    return VK_SUCCESS;
}

F(VkResult, GetDisplayModePropertiesKHR, VkPhysicalDevice p, VkDisplayKHR d, uint32_t *count,
  VkDisplayModePropertiesKHR *out)
{
    check(p, K_PHYSICAL);
    check(d, K_DISPLAY);
    fake.videoout_opened = 1;
    VkResult r = fallible();
    if (r)
        return r;
    static const struct { uint32_t w, h, hz; } modes[5] = {
        {3840, 2160, 59940}, {2560, 1440, 59940}, {1920, 1080, 119880}, {1920, 1080, 59940}, {1280, 720, 59940}};
    uint32_t n = fake.no_1080 ? 2u : 5u;
    if (out) {
        uint32_t k = *count < n ? *count : n;
        for (uint32_t i = 0; i < k; ++i) {
            out[i].displayMode = (VkDisplayModeKHR)&mode_objs[i];
            out[i].parameters.visibleRegion = (VkExtent2D){modes[i].w, modes[i].h};
            out[i].parameters.refreshRate = i == 3u && fake.mode_1080_hz ? fake.mode_1080_hz : modes[i].hz;
        }
        *count = k;
        return VK_SUCCESS;
    }
    *count = n;
    return VK_SUCCESS;
}

F(VkResult, CreateDisplayPlaneSurfaceKHR, VkInstance instance, const VkDisplaySurfaceCreateInfoKHR *info,
  const VkAllocationCallbacks *a, VkSurfaceKHR *out)
{
    (void)a;
    check(instance, K_INSTANCE);
    VkResult r = fallible();
    if (r)
        return r;
    Obj *mode = check(info->displayMode, K_MODE);
    fake.chosen_mode = (int)(mode - mode_objs);
    if (info->imageExtent.width != 1920 || info->imageExtent.height != 1080 || info->planeIndex ||
        info->alphaMode != VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR)
        die("surface info");
    *out = (VkSurfaceKHR)make(K_SURFACE, (Obj *)instance);
    return VK_SUCCESS;
}

F(void, DestroySurfaceKHR, VkInstance instance, VkSurfaceKHR s, const VkAllocationCallbacks *a)
{
    (void)a;
    check(instance, K_INSTANCE);
    if (s && fake.live[K_SWAPCHAIN])
        die("surface destroyed before swapchain");
    drop((Obj *)s, K_SURFACE);
}

F(VkResult, GetPhysicalDeviceSurfaceSupportKHR, VkPhysicalDevice p, uint32_t family, VkSurfaceKHR s, VkBool32 *out)
{
    check(p, K_PHYSICAL);
    check(s, K_SURFACE);
    VkResult r = fallible();
    if (r)
        return r;
    *out = family == 0;
    return VK_SUCCESS;
}

F(VkResult, GetPhysicalDeviceSurfaceCapabilitiesKHR, VkPhysicalDevice p, VkSurfaceKHR s,
  VkSurfaceCapabilitiesKHR *out)
{
    check(p, K_PHYSICAL);
    check(s, K_SURFACE);
    VkResult r = fallible();
    if (r)
        return r;
    memset(out, 0, sizeof(*out));
    out->minImageCount = 2;
    out->maxImageCount = 5;
    out->currentExtent = (VkExtent2D){1920, 1080};
    out->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    out->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    out->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return VK_SUCCESS;
}

F(VkResult, GetPhysicalDeviceSurfaceFormatsKHR, VkPhysicalDevice p, VkSurfaceKHR s, uint32_t *count,
  VkSurfaceFormatKHR *out)
{
    check(p, K_PHYSICAL);
    check(s, K_SURFACE);
    VkResult r = fallible();
    if (r)
        return r;
    if (out && *count >= 2) {
        out[0] = (VkSurfaceFormatKHR){VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        out[1] = (VkSurfaceFormatKHR){VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    }
    *count = 2;
    return VK_SUCCESS;
}

/* ---- device ---- */
F(PFN_vkVoidFunction, GetDeviceProcAddr, VkDevice d, const char *name);

F(void, DestroyDevice, VkDevice d, const VkAllocationCallbacks *a)
{
    (void)a;
    if (!d)
        return;
    for (int k = K_FENCE; k < K_KINDS; ++k)
        if (k != K_SURFACE && k != K_SWAP_IMAGE && k != K_DISPLAY && k != K_MODE && fake.live[k]) {
            fprintf(stderr, "kind %d live %d\n", k, fake.live[k]);
            die("device destroyed with live children");
        }
    drop((Obj *)d, K_DEVICE);
}

F(void, GetDeviceQueue, VkDevice d, uint32_t family, uint32_t index, VkQueue *out)
{
    check(d, K_DEVICE);
    if (family || index)
        die("queue index");
    *out = (VkQueue)&queue_obj;
}

F(VkResult, DeviceWaitIdle, VkDevice d)
{
    check(d, K_DEVICE);
    ++fake.wait_idle;
    return VK_SUCCESS;
}

#define SIMPLE_CREATE(Name, Type, Kind, Info)                                                                      \
    F(VkResult, Create##Name, VkDevice d, const Info *info, const VkAllocationCallbacks *a, Type *out)            \
    {                                                                                                              \
        (void)info;                                                                                                \
        (void)a;                                                                                                   \
        check(d, K_DEVICE);                                                                                        \
        VkResult r = fallible();                                                                                   \
        if (r)                                                                                                     \
            return r;                                                                                              \
        *out = (Type)make(Kind, (Obj *)d);                                                                         \
        return VK_SUCCESS;                                                                                         \
    }                                                                                                              \
    F(void, Destroy##Name, VkDevice d, Type h, const VkAllocationCallbacks *a)                                     \
    {                                                                                                              \
        (void)a;                                                                                                   \
        check(d, K_DEVICE);                                                                                        \
        drop((Obj *)h, Kind);                                                                                      \
    }

SIMPLE_CREATE(Semaphore, VkSemaphore, K_SEMAPHORE, VkSemaphoreCreateInfo)
SIMPLE_CREATE(Sampler, VkSampler, K_SAMPLER, VkSamplerCreateInfo)
SIMPLE_CREATE(DescriptorSetLayout, VkDescriptorSetLayout, K_SET_LAYOUT, VkDescriptorSetLayoutCreateInfo)
SIMPLE_CREATE(PipelineLayout, VkPipelineLayout, K_LAYOUT, VkPipelineLayoutCreateInfo)

F(VkResult, CreateShaderModule, VkDevice d, const VkShaderModuleCreateInfo *info, const VkAllocationCallbacks *a,
  VkShaderModule *out)
{
    (void)a;
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    if (!info->codeSize || info->codeSize % 4 || info->pCode[0] != 0x07230203u)
        die("SPIR-V");
    *out = (VkShaderModule)make(K_SHADER, (Obj *)d);
    return VK_SUCCESS;
}

F(void, DestroyShaderModule, VkDevice d, VkShaderModule h, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    drop((Obj *)h, K_SHADER);
}

F(VkResult, CreateGraphicsPipelines, VkDevice d, VkPipelineCache cache, uint32_t n,
  const VkGraphicsPipelineCreateInfo *info, const VkAllocationCallbacks *a, VkPipeline *out)
{
    (void)cache;
    (void)a;
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    if (n != 1 || info->stageCount != 2 || info->pVertexInputState->pVertexBindingDescriptions[0].stride != 96 ||
        info->pVertexInputState->vertexAttributeDescriptionCount != 6)
        die("pipeline info");
    check(info->pStages[0].module, K_SHADER);
    *out = (VkPipeline)make(K_PIPELINE, (Obj *)d);
    return VK_SUCCESS;
}

F(void, DestroyPipeline, VkDevice d, VkPipeline h, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    drop((Obj *)h, K_PIPELINE);
}

F(VkResult, CreateFence, VkDevice d, const VkFenceCreateInfo *info, const VkAllocationCallbacks *a, VkFence *out)
{
    (void)a;
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    Obj *o = make(K_FENCE, (Obj *)d);
    o->signaled = (info->flags & VK_FENCE_CREATE_SIGNALED_BIT) != 0;
    *out = (VkFence)o;
    return VK_SUCCESS;
}

F(void, DestroyFence, VkDevice d, VkFence h, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    drop((Obj *)h, K_FENCE);
}

F(VkResult, WaitForFences, VkDevice d, uint32_t n, const VkFence *fences, VkBool32 all, uint64_t timeout)
{
    (void)all;
    (void)timeout;
    check(d, K_DEVICE);
    ++fake.fence_waits;
    VkResult r = fallible();
    if (r)
        return r;
    for (uint32_t i = 0; i < n; ++i)
        if (!check(fences[i], K_FENCE)->signaled)
            die("waiting on a fence that was never submitted (would hang)");
    return VK_SUCCESS;
}

F(VkResult, ResetFences, VkDevice d, uint32_t n, const VkFence *fences)
{
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    for (uint32_t i = 0; i < n; ++i)
        check(fences[i], K_FENCE)->signaled = 0;
    return VK_SUCCESS;
}

F(VkResult, CreateCommandPool, VkDevice d, const VkCommandPoolCreateInfo *info, const VkAllocationCallbacks *a,
  VkCommandPool *out)
{
    (void)a;
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    if (!(info->flags & VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT))
        die("command pool without reset flag");
    *out = (VkCommandPool)make(K_POOL, (Obj *)d);
    return VK_SUCCESS;
}

F(void, DestroyCommandPool, VkDevice d, VkCommandPool h, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    if (!h)
        return;
    drop_children((Obj *)h, K_CMD);
    drop((Obj *)h, K_POOL);
}

F(VkResult, AllocateCommandBuffers, VkDevice d, const VkCommandBufferAllocateInfo *info, VkCommandBuffer *out)
{
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    Obj *pool = check(info->commandPool, K_POOL);
    for (uint32_t i = 0; i < info->commandBufferCount; ++i)
        out[i] = (VkCommandBuffer)make(K_CMD, pool);
    return VK_SUCCESS;
}

F(VkResult, BeginCommandBuffer, VkCommandBuffer c, const VkCommandBufferBeginInfo *info)
{
    (void)info;
    Obj *o = check(c, K_CMD);
    VkResult r = fallible();
    if (r)
        return r;
    if (o->recording)
        die("begin while recording");
    o->recording = 1;
    ++fake.recording_buffers;
    o->ended = 0;
    fake.recorded = 0;
    return VK_SUCCESS;
}

F(VkResult, EndCommandBuffer, VkCommandBuffer c)
{
    Obj *o = check(c, K_CMD);
    if (!o->recording)
        die("end without begin");
    o->recording = 0;
    --fake.recording_buffers;
    o->ended = 1;
    return fallible();
}

F(VkResult, ResetCommandBuffer, VkCommandBuffer c, VkCommandBufferResetFlags flags)
{
    (void)flags;
    Obj *o = check(c, K_CMD);
    if (o->recording)
        die("reset while recording");
    o->ended = 0;
    return fallible();
}

static Obj *recording(VkCommandBuffer c)
{
    Obj *o = check(c, K_CMD);
    if (!o->recording)
        die("command outside recording");
    return o;
}

F(VkResult, AllocateMemory, VkDevice d, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *a,
  VkDeviceMemory *out)
{
    (void)a;
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    if (info->memoryTypeIndex > 1)
        die("memory type");
    if (fake.memory_limit && fake.memory_bytes + info->allocationSize > fake.memory_limit) {
        ++fake.oom_failures;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    Obj *o = make(K_MEMORY, (Obj *)d);
    o->size = info->allocationSize;
    if (info->memoryTypeIndex == 1) {
        o->data = calloc(1, (size_t)info->allocationSize);
        if (!o->data)
            die("calloc memory");
    }
    fake.memory_bytes += info->allocationSize;
    *out = (VkDeviceMemory)o;
    return VK_SUCCESS;
}

F(void, FreeMemory, VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    if (!m)
        return;
    Obj *o = check(m, K_MEMORY);
    if (o->mapped)
        o->mapped = 0; /* implicitly unmapped */
    fake.memory_bytes -= o->size;
    drop(o, K_MEMORY);
}

F(VkResult, MapMemory, VkDevice d, VkDeviceMemory m, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags f,
  void **out)
{
    (void)size;
    (void)f;
    check(d, K_DEVICE);
    Obj *o = check(m, K_MEMORY);
    VkResult r = fallible();
    if (r)
        return r;
    if (!o->data || o->mapped)
        die("map of device-local or mapped memory");
    o->mapped = 1;
    *out = o->data + offset;
    return VK_SUCCESS;
}

F(void, UnmapMemory, VkDevice d, VkDeviceMemory m)
{
    check(d, K_DEVICE);
    Obj *o = check(m, K_MEMORY);
    if (!o->mapped)
        die("unmap of unmapped memory");
    o->mapped = 0;
}

F(VkResult, CreateBuffer, VkDevice d, const VkBufferCreateInfo *info, const VkAllocationCallbacks *a, VkBuffer *out)
{
    (void)a;
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    Obj *o = make(K_BUFFER, (Obj *)d);
    o->size = info->size;
    *out = (VkBuffer)o;
    return VK_SUCCESS;
}

F(void, DestroyBuffer, VkDevice d, VkBuffer b, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    drop((Obj *)b, K_BUFFER);
}

F(void, GetBufferMemoryRequirements, VkDevice d, VkBuffer b, VkMemoryRequirements *out)
{
    check(d, K_DEVICE);
    Obj *o = check(b, K_BUFFER);
    out->size = (o->size + 255u) & ~(VkDeviceSize)255u;
    out->alignment = 256;
    out->memoryTypeBits = 3;
}

F(VkResult, BindBufferMemory, VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize offset)
{
    check(d, K_DEVICE);
    Obj *o = check(b, K_BUFFER);
    VkResult r = fallible();
    if (r)
        return r;
    o->bound = check(m, K_MEMORY);
    o->offset = offset;
    return VK_SUCCESS;
}

F(VkResult, CreateImage, VkDevice d, const VkImageCreateInfo *info, const VkAllocationCallbacks *a, VkImage *out)
{
    (void)a;
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    ++fake.images_created;
    fake.images_created_while_recording += !!fake.recording_buffers;
    if (!info->extent.width || !info->extent.height || info->extent.width > 16384 || info->extent.height > 16384)
        die("image extent");
    Obj *o = make(K_IMAGE, (Obj *)d);
    o->width = info->extent.width;
    o->height = info->extent.height;
    o->format = (uint32_t)info->format;
    *out = (VkImage)o;
    return VK_SUCCESS;
}

F(void, DestroyImage, VkDevice d, VkImage i, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    drop((Obj *)i, K_IMAGE);
}

F(void, GetImageMemoryRequirements, VkDevice d, VkImage i, VkMemoryRequirements *out)
{
    check(d, K_DEVICE);
    Obj *o = check(i, K_IMAGE);
    out->size = ((VkDeviceSize)o->width * o->height * 4u + 65535u) & ~(VkDeviceSize)65535u;
    out->alignment = 65536;
    out->memoryTypeBits = 1;
}

F(VkResult, BindImageMemory, VkDevice d, VkImage i, VkDeviceMemory m, VkDeviceSize offset)
{
    (void)offset;
    check(d, K_DEVICE);
    Obj *o = check(i, K_IMAGE);
    VkResult r = fallible();
    if (r)
        return r;
    o->bound = check(m, K_MEMORY);
    return VK_SUCCESS;
}

F(VkResult, CreateImageView, VkDevice d, const VkImageViewCreateInfo *info, const VkAllocationCallbacks *a,
  VkImageView *out)
{
    (void)a;
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    Obj *image = (Obj *)info->image;
    if (!image || (image->kind != K_IMAGE && image->kind != K_SWAP_IMAGE))
        die("view of a bad image");
    Obj *o = make(K_VIEW, (Obj *)d);
    o->bound = image;
    *out = (VkImageView)o;
    return VK_SUCCESS;
}

F(void, DestroyImageView, VkDevice d, VkImageView v, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    drop((Obj *)v, K_VIEW);
}

F(VkResult, CreateDescriptorPool, VkDevice d, const VkDescriptorPoolCreateInfo *info, const VkAllocationCallbacks *a,
  VkDescriptorPool *out)
{
    (void)a;
    check(d, K_DEVICE);
    VkResult r = fallible();
    if (r)
        return r;
    if (!(info->flags & VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT))
        die("pool without free flag");
    Obj *o = make(K_DESC_POOL, (Obj *)d);
    o->size = info->maxSets;
    *out = (VkDescriptorPool)o;
    return VK_SUCCESS;
}

F(void, DestroyDescriptorPool, VkDevice d, VkDescriptorPool p, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    if (!p)
        return;
    drop_children((Obj *)p, K_SET);
    drop((Obj *)p, K_DESC_POOL);
}

F(VkResult, AllocateDescriptorSets, VkDevice d, const VkDescriptorSetAllocateInfo *info, VkDescriptorSet *out)
{
    check(d, K_DEVICE);
    Obj *pool = check(info->descriptorPool, K_DESC_POOL);
    VkResult r = fallible();
    if (r)
        return r;
    if ((VkDeviceSize)fake.live[K_SET] + info->descriptorSetCount > pool->size)
        return VK_ERROR_OUT_OF_POOL_MEMORY;
    for (uint32_t i = 0; i < info->descriptorSetCount; ++i)
        out[i] = (VkDescriptorSet)make(K_SET, pool);
    return VK_SUCCESS;
}

F(VkResult, FreeDescriptorSets, VkDevice d, VkDescriptorPool p, uint32_t n, const VkDescriptorSet *sets)
{
    check(d, K_DEVICE);
    check(p, K_DESC_POOL);
    for (uint32_t i = 0; i < n; ++i)
        drop((Obj *)sets[i], K_SET);
    return VK_SUCCESS;
}

F(void, UpdateDescriptorSets, VkDevice d, uint32_t n, const VkWriteDescriptorSet *writes, uint32_t copies,
  const VkCopyDescriptorSet *c)
{
    (void)c;
    check(d, K_DEVICE);
    if (copies)
        die("descriptor copies");
    for (uint32_t i = 0; i < n; ++i) {
        check(writes[i].dstSet, K_SET);
        check(writes[i].pImageInfo->sampler, K_SAMPLER);
        check(writes[i].pImageInfo->imageView, K_VIEW);
    }
}

/* ---- commands ---- */
F(void, CmdPipelineBarrier2, VkCommandBuffer c, const VkDependencyInfo *dep)
{
    recording(c);
    for (uint32_t i = 0; i < dep->imageMemoryBarrierCount; ++i) {
        Obj *image = (Obj *)dep->pImageMemoryBarriers[i].image;
        if (!image || (image->kind != K_IMAGE && image->kind != K_SWAP_IMAGE))
            die("barrier on a bad image");
    }
    log_cmd(FAKE_BARRIER, dep->imageMemoryBarrierCount, dep->memoryBarrierCount, 0, 0);
}

F(void, CmdCopyBufferToImage, VkCommandBuffer c, VkBuffer b, VkImage i, VkImageLayout layout, uint32_t n,
  const VkBufferImageCopy *regions)
{
    recording(c);
    Obj *buffer = check(b, K_BUFFER), *image = check(i, K_IMAGE);
    if (layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL || n != 1 || regions[0].imageExtent.width != image->width ||
        regions[0].imageExtent.height != image->height)
        die("copy to image");
    uint32_t bpp = image->format == VK_FORMAT_R8_UNORM ? 1u : 4u;
    if (regions[0].bufferOffset + (VkDeviceSize)image->width * image->height * bpp > buffer->size)
        die("copy reads past the staging buffer");
    fake.last_upload = buffer->bound->data + buffer->offset + regions[0].bufferOffset;
    fake.last_upload_bytes = (size_t)image->width * image->height * bpp;
    ++fake.uploads;
    log_cmd(FAKE_UPLOAD, image->width, image->height, (int64_t)regions[0].bufferOffset, image->format);
}

F(void, CmdCopyImageToBuffer, VkCommandBuffer c, VkImage i, VkImageLayout layout, VkBuffer b, uint32_t n,
  const VkBufferImageCopy *regions)
{
    recording(c);
    Obj *image = check(i, K_IMAGE), *buffer = check(b, K_BUFFER);
    if (layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL || n != 1 ||
        (VkDeviceSize)regions[0].imageExtent.width * regions[0].imageExtent.height * 4u > buffer->size)
        die("copy to buffer");
    unsigned char *dst = buffer->bound->data + buffer->offset;
    for (uint32_t p = 0; p < image->width * image->height; ++p) {
        unsigned char px[4] = {(unsigned char)p, (unsigned char)(p >> 8), 0x40, 0xff}; /* B,G,R,A */
        memcpy(dst + (size_t)p * 4u, fake.zero_readback ? (unsigned char[4]){0, 0, 0, 0} : px, 4);
    }
    log_cmd(FAKE_READBACK, image->width, image->height, 0, 0);
}

F(void, CmdBeginRendering, VkCommandBuffer c, const VkRenderingInfo *info)
{
    recording(c);
    Obj *view = check(info->pColorAttachments[0].imageView, K_VIEW);
    fake.clear[0] = info->pColorAttachments[0].clearValue.color.float32[0];
    fake.clear[1] = info->pColorAttachments[0].clearValue.color.float32[1];
    fake.clear[2] = info->pColorAttachments[0].clearValue.color.float32[2];
    log_cmd(FAKE_BEGIN_RENDERING, info->renderArea.extent.width, info->renderArea.extent.height,
            view->bound->kind == K_SWAP_IMAGE, 0);
}

F(void, CmdEndRendering, VkCommandBuffer c)
{
    recording(c);
    log_cmd(FAKE_END_RENDERING, 0, 0, 0, 0);
}

F(void, CmdBindPipeline, VkCommandBuffer c, VkPipelineBindPoint bp, VkPipeline p)
{
    (void)bp;
    recording(c);
    check(p, K_PIPELINE);
}

F(void, CmdBindDescriptorSets, VkCommandBuffer c, VkPipelineBindPoint bp, VkPipelineLayout layout, uint32_t first,
  uint32_t n, const VkDescriptorSet *sets, uint32_t dynamic, const uint32_t *offsets)
{
    (void)bp;
    (void)dynamic;
    (void)offsets;
    recording(c);
    check(layout, K_LAYOUT);
    for (uint32_t i = 0; i < n; ++i)
        check(sets[i], K_SET);
    log_cmd(FAKE_BIND_SET, first, n, 0, 0);
}

F(void, CmdBindVertexBuffers, VkCommandBuffer c, uint32_t first, uint32_t n, const VkBuffer *buffers,
  const VkDeviceSize *offsets)
{
    (void)first;
    (void)offsets;
    recording(c);
    for (uint32_t i = 0; i < n; ++i)
        check(buffers[i], K_BUFFER);
}

F(void, CmdPushConstants, VkCommandBuffer c, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t offset,
  uint32_t size, const void *data)
{
    (void)stages;
    recording(c);
    check(layout, K_LAYOUT);
    if (offset || size != 32)
        die("push constants");
    memcpy(fake.push, data, 32);
}

F(void, CmdSetViewport, VkCommandBuffer c, uint32_t first, uint32_t n, const VkViewport *v)
{
    (void)first;
    (void)n;
    (void)v;
    recording(c);
}

F(void, CmdSetScissor, VkCommandBuffer c, uint32_t first, uint32_t n, const VkRect2D *s)
{
    (void)first;
    (void)n;
    recording(c);
    log_cmd(FAKE_SCISSOR, s->offset.x, s->offset.y, s->extent.width, s->extent.height);
}

F(void, CmdDraw, VkCommandBuffer c, uint32_t vertices, uint32_t instances, uint32_t first_vertex,
  uint32_t first_instance)
{
    (void)first_vertex;
    recording(c);
    if (vertices != 6 || !instances)
        die("draw arguments");
    ++fake.draws;
    log_cmd(FAKE_DRAW, instances, first_instance, 0, 0);
}

static void signal_semaphores(uint32_t n, const VkSemaphore *s)
{
    for (uint32_t i = 0; i < n; ++i) {
        Obj *o = check(s[i], K_SEMAPHORE);
        if (o->signaled)
            die("signal of a signalled semaphore");
        o->signaled = 1;
    }
}

static void wait_semaphores(uint32_t n, const VkSemaphore *s)
{
    for (uint32_t i = 0; i < n; ++i) {
        Obj *o = check(s[i], K_SEMAPHORE);
        if (!o->signaled)
            die("wait on a semaphore nothing signals (would hang)");
        o->signaled = 0;
    }
}

F(VkResult, QueueSubmit, VkQueue q, uint32_t n, const VkSubmitInfo *info, VkFence fence)
{
    check(q, K_QUEUE);
    VkResult r = fallible();
    if (r)
        return r;
    for (uint32_t i = 0; i < n; ++i) {
        for (uint32_t k = 0; k < info[i].commandBufferCount; ++k)
            if (!check(info[i].pCommandBuffers[k], K_CMD)->ended)
                die("submit of a command buffer that is not ended");
        wait_semaphores(info[i].waitSemaphoreCount, info[i].pWaitSemaphores);
        signal_semaphores(info[i].signalSemaphoreCount, info[i].pSignalSemaphores);
    }
    if (fence) {
        Obj *f = check(fence, K_FENCE);
        if (f->signaled)
            die("submit with a signalled fence");
        f->signaled = 1;
    }
    ++fake.submits;
    return VK_SUCCESS;
}

/* ---- swapchain ---- */
F(VkResult, CreateSwapchainKHR, VkDevice d, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *a,
  VkSwapchainKHR *out)
{
    (void)a;
    check(d, K_DEVICE);
    check(info->surface, K_SURFACE);
    VkResult r = fallible();
    if (r)
        return r;
    if (info->presentMode != VK_PRESENT_MODE_FIFO_KHR || info->imageFormat != VK_FORMAT_B8G8R8A8_UNORM ||
        info->imageExtent.width != 1920 || info->imageExtent.height != 1080 || info->minImageCount < 2 ||
        info->minImageCount > 5)
        die("swapchain info");
    fake.swapchain_min_images = info->minImageCount;
    Obj *o = make(K_SWAPCHAIN, (Obj *)d);
    for (unsigned i = 0; i < FAKE_SWAPCHAIN_IMAGES; ++i)
        swap_images[i] = (Obj){.kind = K_SWAP_IMAGE, .width = 1920, .height = 1080};
    *out = (VkSwapchainKHR)o;
    return VK_SUCCESS;
}

F(void, DestroySwapchainKHR, VkDevice d, VkSwapchainKHR s, const VkAllocationCallbacks *a)
{
    (void)a;
    check(d, K_DEVICE);
    drop((Obj *)s, K_SWAPCHAIN);
}

F(VkResult, GetSwapchainImagesKHR, VkDevice d, VkSwapchainKHR s, uint32_t *count, VkImage *out)
{
    check(d, K_DEVICE);
    check(s, K_SWAPCHAIN);
    VkResult r = fallible();
    if (r)
        return r;
    if (out)
        for (uint32_t i = 0; i < FAKE_SWAPCHAIN_IMAGES && i < *count; ++i)
            out[i] = (VkImage)&swap_images[i];
    *count = FAKE_SWAPCHAIN_IMAGES;
    return VK_SUCCESS;
}

F(VkResult, AcquireNextImageKHR, VkDevice d, VkSwapchainKHR s, uint64_t timeout, VkSemaphore sem, VkFence fence,
  uint32_t *index)
{
    (void)timeout;
    check(d, K_DEVICE);
    Obj *sc = check(s, K_SWAPCHAIN);
    if (fence)
        die("acquire with fence");
    VkResult r = fallible();
    if (r)
        return r;
    signal_semaphores(1, &sem);
    *index = sc->current;
    sc->current = (sc->current + 1u) % FAKE_SWAPCHAIN_IMAGES;
    ++fake.acquires;
    return VK_SUCCESS;
}

F(VkResult, QueuePresentKHR, VkQueue q, const VkPresentInfoKHR *info)
{
    check(q, K_QUEUE);
    VkResult r = fallible();
    if (r)
        return r;
    wait_semaphores(info->waitSemaphoreCount, info->pWaitSemaphores);
    check(info->pSwapchains[0], K_SWAPCHAIN);
    ++fake.presents;
    return VK_SUCCESS;
}

/* ---- dispatch ---- */
#define ENTRY(name) {"vk" #name, (PFN_vkVoidFunction)fake_##name}
static const struct {
    const char *name;
    PFN_vkVoidFunction fn;
} table[] = {
    ENTRY(EnumerateInstanceExtensionProperties), ENTRY(CreateInstance), ENTRY(DestroyInstance),
    ENTRY(EnumeratePhysicalDevices), ENTRY(GetPhysicalDeviceProperties), ENTRY(GetPhysicalDeviceQueueFamilyProperties),
    ENTRY(GetPhysicalDeviceMemoryProperties), ENTRY(GetPhysicalDeviceFormatProperties), ENTRY(CreateDevice),
    ENTRY(GetDeviceProcAddr), ENTRY(EnumerateDeviceExtensionProperties), ENTRY(GetPhysicalDeviceDisplayPropertiesKHR),
    ENTRY(GetDisplayModePropertiesKHR), ENTRY(CreateDisplayPlaneSurfaceKHR), ENTRY(DestroySurfaceKHR),
    ENTRY(GetPhysicalDeviceSurfaceSupportKHR), ENTRY(GetPhysicalDeviceSurfaceCapabilitiesKHR),
    ENTRY(GetPhysicalDeviceSurfaceFormatsKHR), ENTRY(DestroyDevice), ENTRY(GetDeviceQueue), ENTRY(DeviceWaitIdle),
    ENTRY(QueueSubmit), ENTRY(CreateFence), ENTRY(DestroyFence), ENTRY(WaitForFences), ENTRY(ResetFences),
    ENTRY(CreateSemaphore), ENTRY(DestroySemaphore), ENTRY(CreateCommandPool), ENTRY(DestroyCommandPool),
    ENTRY(AllocateCommandBuffers), ENTRY(BeginCommandBuffer), ENTRY(EndCommandBuffer), ENTRY(ResetCommandBuffer),
    ENTRY(CreateBuffer), ENTRY(DestroyBuffer), ENTRY(GetBufferMemoryRequirements), ENTRY(BindBufferMemory),
    ENTRY(CreateImage), ENTRY(DestroyImage), ENTRY(GetImageMemoryRequirements), ENTRY(BindImageMemory),
    ENTRY(CreateImageView), ENTRY(DestroyImageView), ENTRY(AllocateMemory), ENTRY(FreeMemory), ENTRY(MapMemory),
    ENTRY(UnmapMemory), ENTRY(CreateSampler), ENTRY(DestroySampler), ENTRY(CreateDescriptorSetLayout),
    ENTRY(DestroyDescriptorSetLayout), ENTRY(CreateDescriptorPool), ENTRY(DestroyDescriptorPool),
    ENTRY(AllocateDescriptorSets), ENTRY(FreeDescriptorSets), ENTRY(UpdateDescriptorSets), ENTRY(CreatePipelineLayout),
    ENTRY(DestroyPipelineLayout), ENTRY(CreateShaderModule), ENTRY(DestroyShaderModule), ENTRY(CreateGraphicsPipelines),
    ENTRY(DestroyPipeline), ENTRY(CmdPipelineBarrier2), ENTRY(CmdCopyBufferToImage), ENTRY(CmdCopyImageToBuffer),
    ENTRY(CmdBeginRendering), ENTRY(CmdEndRendering), ENTRY(CmdBindPipeline), ENTRY(CmdBindDescriptorSets),
    ENTRY(CmdBindVertexBuffers), ENTRY(CmdPushConstants), ENTRY(CmdSetViewport), ENTRY(CmdSetScissor), ENTRY(CmdDraw),
    ENTRY(CreateSwapchainKHR), ENTRY(DestroySwapchainKHR), ENTRY(GetSwapchainImagesKHR), ENTRY(AcquireNextImageKHR),
    ENTRY(QueuePresentKHR),
};

static PFN_vkVoidFunction lookup(const char *name)
{
    if (fake.missing && !strcmp(name, fake.missing))
        return NULL;
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i)
        if (!strcmp(table[i].name, name))
            return table[i].fn;
    return NULL;
}

F(PFN_vkVoidFunction, GetDeviceProcAddr, VkDevice d, const char *name)
{
    check(d, K_DEVICE);
    return lookup(name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL fake_get_instance_proc_addr(VkInstance instance, const char *name)
{
    if (instance)
        check(instance, K_INSTANCE);
    return lookup(name);
}

void fake_reset(void)
{
    if (live_total)
        die("fake_reset with live objects");
    memset(&fake, 0, sizeof(fake));
}

unsigned fake_live_total(void) { return live_total; }
