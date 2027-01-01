/* SPDX-License-Identifier: MIT */
/* Lists the Android host Vulkan devices and the extensions Venus cares about. */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const wanted_device_ext[] = {
    "VK_EXT_external_memory_dma_buf",
    "VK_EXT_image_drm_format_modifier",
    "VK_EXT_queue_family_foreign",
    "VK_KHR_external_memory",
    "VK_KHR_external_memory_fd",
    "VK_KHR_external_semaphore",
    "VK_KHR_external_semaphore_fd",
    "VK_KHR_external_fence",
    "VK_KHR_external_fence_fd",
    "VK_KHR_dedicated_allocation",
    "VK_KHR_get_memory_requirements2",
    "VK_KHR_bind_memory2",
    "VK_KHR_timeline_semaphore",
    "VK_KHR_sampler_ycbcr_conversion",
    "VK_KHR_image_format_list",
    "VK_ANDROID_external_memory_android_hardware_buffer",
    "VK_EXT_external_memory_host",
    "VK_KHR_8bit_storage",
    "VK_KHR_shader_subgroup_extended_types",
    "VK_KHR_spirv_1_4",
    "VK_KHR_vulkan_memory_model",
};
static const char *const wanted_instance_ext[] = {
    "VK_KHR_get_physical_device_properties2",
    "VK_KHR_external_memory_capabilities",
    "VK_KHR_external_semaphore_capabilities",
    "VK_KHR_external_fence_capabilities",
    "VK_KHR_get_surface_capabilities2",
    "VK_EXT_debug_utils",
};

static int has(const VkExtensionProperties *props, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i)
        if (strcmp(props[i].extensionName, name) == 0) return 1;
    return 0;
}

int main(void) {
    uint32_t version = VK_API_VERSION_1_0;
    PFN_vkEnumerateInstanceVersion enumerate_version =
        (PFN_vkEnumerateInstanceVersion)vkGetInstanceProcAddr(NULL, "vkEnumerateInstanceVersion");
    if (enumerate_version) enumerate_version(&version);
    printf("INSTANCE_API=%u.%u.%u\n", VK_API_VERSION_MAJOR(version),
           VK_API_VERSION_MINOR(version), VK_API_VERSION_PATCH(version));

    uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(NULL, &n, NULL);
    VkExtensionProperties *exts = calloc(n ? n : 1, sizeof(*exts));
    vkEnumerateInstanceExtensionProperties(NULL, &n, exts);
    printf("INSTANCE_EXTENSIONS=%u\n", n);
    for (uint32_t i = 0; i < n; ++i) printf("  %s (rev %u)\n", exts[i].extensionName, exts[i].specVersion);
    for (size_t i = 0; i < sizeof(wanted_instance_ext) / sizeof(wanted_instance_ext[0]); ++i)
        printf("WANT_INSTANCE %s=%d\n", wanted_instance_ext[i],
               has(exts, n, wanted_instance_ext[i]));
    free(exts);

    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "uml-gpu-host-vk-probe", .applicationVersion = 1,
        .apiVersion = version};
    VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app};
    VkInstance instance;
    VkResult result = vkCreateInstance(&ici, NULL, &instance);
    printf("VK_CREATE_INSTANCE=%d\n", result);
    if (result != VK_SUCCESS) return 1;

    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, NULL);
    printf("PHYSICAL_DEVICES=%u\n", count);
    VkPhysicalDevice *devices = calloc(count ? count : 1, sizeof(*devices));
    vkEnumeratePhysicalDevices(instance, &count, devices);
    for (uint32_t d = 0; d < count; ++d) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devices[d], &p);
        printf("== device %u\n", d);
        printf("NAME=%s\n", p.deviceName);
        printf("API=%u.%u.%u\n", VK_API_VERSION_MAJOR(p.apiVersion),
               VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion));
        printf("VENDOR=0x%04x DEVICE=0x%04x DRIVER=0x%08x TYPE=%d\n", p.vendorID,
               p.deviceID, p.driverVersion, p.deviceType);
        uint32_t dn = 0;
        vkEnumerateDeviceExtensionProperties(devices[d], NULL, &dn, NULL);
        VkExtensionProperties *de = calloc(dn ? dn : 1, sizeof(*de));
        vkEnumerateDeviceExtensionProperties(devices[d], NULL, &dn, de);
        printf("DEVICE_EXTENSIONS=%u\n", dn);
        for (uint32_t i = 0; i < dn; ++i)
            printf("  %s (rev %u)\n", de[i].extensionName, de[i].specVersion);
        for (size_t i = 0; i < sizeof(wanted_device_ext) / sizeof(wanted_device_ext[0]); ++i)
            printf("WANT_DEVICE %s=%d\n", wanted_device_ext[i], has(de, dn, wanted_device_ext[i]));
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(devices[d], &mp);
        printf("MEMORY_TYPES=%u MEMORY_HEAPS=%u\n", mp.memoryTypeCount, mp.memoryHeapCount);
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
            printf("  MEMTYPE %u flags=0x%x heap=%u\n", i, mp.memoryTypes[i].propertyFlags,
                   mp.memoryTypes[i].heapIndex);
        for (uint32_t i = 0; i < mp.memoryHeapCount; ++i)
            printf("  HEAP %u size=%llu flags=0x%x\n", i,
                   (unsigned long long)mp.memoryHeaps[i].size, mp.memoryHeaps[i].flags);
        if (VK_API_VERSION_MAJOR(version) > 1 || (VK_API_VERSION_MAJOR(version) == 1 && VK_API_VERSION_MINOR(version) >= 1)) {
            PFN_vkGetPhysicalDeviceExternalBufferProperties fn =
                (PFN_vkGetPhysicalDeviceExternalBufferProperties)vkGetInstanceProcAddr(
                    instance, "vkGetPhysicalDeviceExternalBufferProperties");
            if (fn) {
                const VkExternalMemoryHandleTypeFlagBits types[] = {
                    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
                    VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
                    VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
                };
                const char *names[] = {"OPAQUE_FD", "DMA_BUF", "AHARDWAREBUFFER"};
                for (size_t t = 0; t < sizeof(types) / sizeof(types[0]); ++t) {
                    VkPhysicalDeviceExternalBufferInfo bi = {
                        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
                        .handleType = types[t],
                        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                    };
                    VkExternalBufferProperties ep = {
                        .sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
                    fn(devices[d], &bi, &ep);
                    printf("EXTERNAL_BUFFER %s features=0x%x exportFrom=0x%x compatible=0x%x\n",
                           names[t], ep.externalMemoryProperties.externalMemoryFeatures,
                           ep.externalMemoryProperties.exportFromImportedHandleTypes,
                           ep.externalMemoryProperties.compatibleHandleTypes);
                }
            }
        }
        free(de);
    }
    free(devices);
    vkDestroyInstance(instance, NULL);
    return 0;
}
