/* SPDX-License-Identifier: MIT */
/* Minimal headless Vulkan probe for the UML guest: create an instance and
 * enumerate physical devices.  It is linked against the guest's libvulkan
 * loader and, with VK_ICD_FILENAMES set to virtio_icd.json, exercises the
 * Mesa Venus ICD and the virtio-gpu kernel interface. */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const wanted_extensions[] = {
    "VK_EXT_external_memory_dma_buf",
    "VK_EXT_image_drm_format_modifier",
    "VK_EXT_queue_family_foreign",
    "VK_ANDROID_external_memory_android_hardware_buffer",
    "VK_KHR_external_memory_fd",
    "VK_KHR_external_semaphore_fd",
    "VK_KHR_external_fence_fd",
    "VK_KHR_timeline_semaphore",
};

static int has_extension(const VkExtensionProperties *parts, uint32_t count,
                         const char *name) {
    for (uint32_t i = 0; i < count; ++i)
        if (strcmp(parts[i].extensionName, name) == 0) return 1;
    return 0;
}

int main(void) {
    printf("VK_PROBE_BEGIN=1\n");
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "uml-gpu-vk-probe",
        .applicationVersion = 1,
        .apiVersion = VK_API_VERSION_1_2,
    };
    VkInstanceCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    VkInstance instance = VK_NULL_HANDLE;
    VkResult result = vkCreateInstance(&create, NULL, &instance);
    printf("VK_CREATE_INSTANCE=%d\n", result);
    if (result != VK_SUCCESS) {
        printf("VK_PROBE_HAS_DEVICE=0\n");
        printf("VK_PROBE_OK=0\n");
        return 1;
    }

    uint32_t count = 0;
    result = vkEnumeratePhysicalDevices(instance, &count, NULL);
    printf("VK_ENUMERATE_PHYSICAL_DEVICES=%d\n", result);
    printf("VK_PHYSICAL_DEVICE_COUNT=%u\n", count);
    if (result == VK_SUCCESS && count) {
        VkPhysicalDevice *devices = calloc(count, sizeof(*devices));
        if (!devices) {
            vkDestroyInstance(instance, NULL);
            return 1;
        }
        result = vkEnumeratePhysicalDevices(instance, &count, devices);
        for (uint32_t i = 0; i < count; ++i) {
            VkPhysicalDeviceProperties props;
            vkGetPhysicalDeviceProperties(devices[i], &props);
            printf("VK_DEVICE_%u_NAME=%s\n", i, props.deviceName);
            printf("VK_DEVICE_%u_API=%u.%u.%u\n", i,
                   VK_API_VERSION_MAJOR(props.apiVersion),
                   VK_API_VERSION_MINOR(props.apiVersion),
                   VK_API_VERSION_PATCH(props.apiVersion));
            printf("VK_DEVICE_%u_TYPE=%d\n", i, props.deviceType);
            uint32_t ext_count = 0;
            vkEnumerateDeviceExtensionProperties(devices[i], NULL, &ext_count, NULL);
            VkExtensionProperties *exts = calloc(ext_count ? ext_count : 1, sizeof(*exts));
            if (exts) {
                vkEnumerateDeviceExtensionProperties(devices[i], NULL, &ext_count, exts);
                for (size_t e = 0;
                     e < sizeof(wanted_extensions) / sizeof(wanted_extensions[0]); ++e)
                    printf("VK_DEVICE_%u_EXT_%s=%d\n", i, wanted_extensions[e],
                           has_extension(exts, ext_count, wanted_extensions[e]));
                free(exts);
            }
        }
        free(devices);
    }
    printf("VK_PROBE_HAS_DEVICE=%d\n", count > 0);
    printf("VK_PROBE_OK=1\n");
    vkDestroyInstance(instance, NULL);
    return count > 0 ? 0 : 1;
}
