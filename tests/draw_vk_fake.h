/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_DRAW_VK_FAKE_H
#define PS5PCGL_DRAW_VK_FAKE_H
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>
/* Fake Vulkan driver for tests/draw_vk_harness.c (see draw_vk_fake.c). */
#define FAKE_LOG 4096
#define FAKE_SWAPCHAIN_IMAGES 3u
enum { FAKE_BARRIER = 1, FAKE_UPLOAD, FAKE_READBACK, FAKE_BEGIN_RENDERING, FAKE_END_RENDERING, FAKE_BIND_SET,
       FAKE_SCISSOR, FAKE_DRAW };
typedef struct {
    int type;
    int64_t a[4];
} FakeCmd;
typedef struct {
    /* configuration */
    unsigned fail_at;      /* 1-based index of the fallible call that fails (0 none) */
    VkResult fail_result;  /* default VK_ERROR_OUT_OF_DEVICE_MEMORY */
    const char *missing;   /* entry point reported as absent */
    int no_display, no_device, old_api, no_1080, zero_readback;
    uint64_t memory_limit; /* device memory: allocations above it fail with OUT_OF_DEVICE_MEMORY (0 none) */
    unsigned oom_failures; /* allocations refused by memory_limit */
    uint32_t mode_1080_hz; /* refresh rate (mHz) of the 1920x1080 mode near 60 Hz (0: 59 940) */
    /* observations */
    unsigned calls, submits, acquires, presents, uploads, draws, wait_idle, recorded;
    unsigned recording_buffers, images_created, images_created_while_recording, fence_waits;
    int live[32];
    int videoout_opened, chosen_mode;
    uint32_t instance_extensions, device_extensions, swapchain_min_images;
    uint64_t memory_bytes;
    float clear[3], push[8];
    const unsigned char *last_upload;
    size_t last_upload_bytes;
    FakeCmd log[FAKE_LOG]; /* commands of the last recorded command buffer */
} FakeState;
extern FakeState fake;
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL fake_get_instance_proc_addr(VkInstance instance, const char *name);
void fake_reset(void);
unsigned fake_live_total(void);
#endif
