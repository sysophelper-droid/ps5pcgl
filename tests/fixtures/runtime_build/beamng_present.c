/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Wine 1297, with the two relevant RADV PS5 queue families and a scaled
 * VideoOut target. Only a graphics queue records a blit at 1280x720. */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WINE_PS5_USER_DRIVER
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
enum { VK_SUCCESS = 0, VK_FALSE = 0, VK_QUEUE_GRAPHICS_BIT = 1, COMPUTE = 2, TRANSFER = 4 };
typedef uint32_t VkBool32;
typedef int VkResult;
typedef unsigned VkSurfaceKHR;
struct vulkan_physical_device;
typedef struct vulkan_physical_device *VkPhysicalDevice;
typedef struct { uint32_t queueFlags, queueCount; } VkQueueFamilyProperties;
typedef VkResult (*PFN_vkGetPhysicalDeviceSurfaceSupportKHR)(VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32 *);
typedef void (*PFN_vkGetPhysicalDeviceQueueFamilyProperties)(VkPhysicalDevice, uint32_t *, VkQueueFamilyProperties *);
struct vulkan_instance {
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR p_vkGetPhysicalDeviceSurfaceSupportKHR;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties p_vkGetPhysicalDeviceQueueFamilyProperties;
};
struct vulkan_physical_device {
    struct vulkan_instance *instance;
    struct { VkPhysicalDevice physical_device; } host;
};
#define vulkan_physical_device_from_handle(d) (d)
static VkBool32 win_support(VkPhysicalDevice p, uint32_t family)
{
    (void)p;
    return family != 3;
}
static const struct driver {
    VkBool32 (*p_get_physical_device_presentation_support)(VkPhysicalDevice, uint32_t);
} driver = {win_support}, *driver_funcs = &driver;
static VkResult support(VkPhysicalDevice p, uint32_t family, VkSurfaceKHR surface, VkBool32 *ok)
{
    (void)p;
    (void)family;
    if (!surface) return -1;
    *ok = surface == 1;
    return VK_SUCCESS;
}
static void properties(VkPhysicalDevice p, uint32_t *count, VkQueueFamilyProperties *out)
{
    assert(p && *count >= 4);
    *count = 4;
    out[0] = (VkQueueFamilyProperties){VK_QUEUE_GRAPHICS_BIT | COMPUTE | TRANSFER, 1};
    out[1] = (VkQueueFamilyProperties){COMPUTE | TRANSFER, 4};
    out[2] = (VkQueueFamilyProperties){VK_QUEUE_GRAPHICS_BIT, 0};
    out[3] = out[0]; /* a driver refusal must still win */
}
#include "present.h"

int main(void)
{
    struct vulkan_instance instance = {support, properties};
    struct vulkan_physical_device device = {&instance, {&device}};
    VkBool32 ok = 0;
    unsetenv("PW_BEAMNG_VK");
    ps5_filter_presentation(&instance);
    assert(instance.p_vkGetPhysicalDeviceSurfaceSupportKHR == support);
    assert(win32u_vkGetPhysicalDeviceWin32PresentationSupportKHR(&device, 1));
    setenv("PW_BEAMNG_VK", "1", 1);
    ps5_filter_presentation(&instance);
    for (unsigned i = 0; i < 3; i++) {
        assert(!instance.p_vkGetPhysicalDeviceSurfaceSupportKHR(&device, i, 1, &ok));
        assert(ok == (i == 0));
        assert(win32u_vkGetPhysicalDeviceWin32PresentationSupportKHR(&device, i) == ok);
    }
    assert(!win32u_vkGetPhysicalDeviceWin32PresentationSupportKHR(&device, 3));
    assert(!instance.p_vkGetPhysicalDeviceSurfaceSupportKHR(&device, 0, 2, &ok) && !ok);
    assert(instance.p_vkGetPhysicalDeviceSurfaceSupportKHR(&device, 0, 0, &ok) == -1);
    assert(!instance.p_vkGetPhysicalDeviceSurfaceSupportKHR(&device, UINT32_MAX, 1, &ok) && !ok);
    assert(!instance.p_vkGetPhysicalDeviceSurfaceSupportKHR(&device, 4, 1, &ok) && !ok);
    puts("BeamNG present: ok");
}
