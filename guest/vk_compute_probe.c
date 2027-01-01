/* SPDX-License-Identifier: MIT */
/* Minimal headless Vulkan compute probe for the UML guest.
 *
 * Links against the guest's libvulkan loader and, with VK_ICD_FILENAMES set to
 * virtio_icd.json, exercises Mesa Venus through the virtio-gpu kernel
 * interface.  Two host-visible buffers are mapped through the
 * VIRTIO_GPU_F_HOST_VISIBLE shared-memory region; a compute shader reads one
 * and writes the other, and the guest verifies the result after waiting on a
 * fence.  This checks more than enumeration: device creation, blob create and
 * map, host-visible mmap, shm command buffers, descriptor sets, pipeline
 * creation and a real queue submission all have to work. */
#include <vulkan/vulkan.h>
#include <drm/virtgpu_drm.h>
#include <fcntl.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "vk_compute_probe.spv.inc"

#define ELEMENTS 4096u
#define LOCAL_SIZE 64u
#define GROUPS (ELEMENTS / LOCAL_SIZE)

#define TRY(call, label)                                                       \
    do {                                                                       \
        VkResult result_ = (call);                                             \
        if (result_ != VK_SUCCESS) {                                           \
            printf("VK_COMPUTE_" label "=%d\n", (int)result_);                \
            goto fail;                                                         \
        }                                                                      \
    } while (0)

static int choose_memory_type(VkPhysicalDevice physical_device,
                              uint32_t type_bits, VkMemoryPropertyFlags want,
                              uint32_t *type_out,
                              VkMemoryPropertyFlags *flags_out) {
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(physical_device, &memory);
    uint32_t best = UINT32_MAX;
    VkMemoryPropertyFlags best_flags = 0;
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        if (!(type_bits & (1u << i)))
            continue;
        VkMemoryPropertyFlags flags = memory.memoryTypes[i].propertyFlags;
        if ((flags & want) != want)
            continue;
        if (best == UINT32_MAX ||
            ((flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
             !(best_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))) {
            best = i;
            best_flags = flags;
            if (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                break;
        }
    }
    if (best == UINT32_MAX)
        return -1;
    *type_out = best;
    *flags_out = best_flags;
    return 0;
}

static VkResult make_buffer(VkDevice device, VkPhysicalDevice physical_device,
                            VkDeviceSize size, VkBufferUsageFlags usage,
                            VkMemoryPropertyFlags want, VkBuffer *buffer,
                            VkDeviceMemory *memory, uint32_t *type_out,
                            VkMemoryPropertyFlags *flags_out) {
    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkResult result = vkCreateBuffer(device, &buffer_info, NULL, buffer);
    if (result != VK_SUCCESS)
        return result;

    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device, *buffer, &requirements);
    uint32_t type;
    VkMemoryPropertyFlags flags;
    if (choose_memory_type(physical_device, requirements.memoryTypeBits, want,
                           &type, &flags) != 0)
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;

    VkMemoryAllocateInfo allocate_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = requirements.size,
        .memoryTypeIndex = type,
    };
    result = vkAllocateMemory(device, &allocate_info, NULL, memory);
    if (result != VK_SUCCESS)
        return result;
    *type_out = type;
    *flags_out = flags;
    return vkBindBufferMemory(device, *buffer, *memory, 0);
}

static void print_virtgpu_params(void) {
    int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    printf("VK_COMPUTE_DRM_FD=%d\n", fd);
    if (fd < 0) {
        printf("VK_COMPUTE_DRM_OPEN_ERRNO=%d\n", errno);
        return;
    }
    static const struct { uint64_t param; const char *name; } params[] = {
        {VIRTGPU_PARAM_3D_FEATURES, "3D_FEATURES"},
        {VIRTGPU_PARAM_CAPSET_QUERY_FIX, "CAPSET_QUERY_FIX"},
        {VIRTGPU_PARAM_RESOURCE_BLOB, "RESOURCE_BLOB"},
        {VIRTGPU_PARAM_HOST_VISIBLE, "HOST_VISIBLE"},
        {VIRTGPU_PARAM_CONTEXT_INIT, "CONTEXT_INIT"},
        /* Newer than the rootfs UAPI header; the value is 9. */
        {9, "BLOB_ALIGNMENT"},
    };
    for (size_t i = 0; i < sizeof(params) / sizeof(params[0]); ++i) {
        uint64_t value = 0;
        struct drm_virtgpu_getparam args = {
            .param = params[i].param,
            .value = (uintptr_t)&value,
        };
        errno = 0;
        int ret = ioctl(fd, DRM_IOCTL_VIRTGPU_GETPARAM, &args);
        printf("VK_COMPUTE_PARAM_%s_RET=%d\n", params[i].name, ret);
        printf("VK_COMPUTE_PARAM_%s=%llu\n", params[i].name,
               (unsigned long long)value);
        if (ret < 0)
            printf("VK_COMPUTE_PARAM_%s_ERRNO=%d\n", params[i].name, errno);
    }
    close(fd);
}

int main(void) {
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkBuffer input_buffer = VK_NULL_HANDLE, output_buffer = VK_NULL_HANDLE;
    VkDeviceMemory input_memory = VK_NULL_HANDLE, output_memory = VK_NULL_HANDLE;
    VkShaderModule shader = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptor_layout = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    void *input_map = NULL, *output_map = NULL;
    VkPhysicalDevice *devices = NULL;
    int ok = 0;

    printf("VK_COMPUTE_BEGIN=1\n");
    print_virtgpu_params();

    VkApplicationInfo application = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "uml-gpu-vk-compute-probe",
        .applicationVersion = 1,
        .apiVersion = VK_API_VERSION_1_2,
    };
    VkInstanceCreateInfo instance_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &application,
    };
    TRY(vkCreateInstance(&instance_info, NULL, &instance),
        "CREATE_INSTANCE");

    uint32_t device_count = 0;
    TRY(vkEnumeratePhysicalDevices(instance, &device_count, NULL),
        "ENUMERATE_PHYSICAL_DEVICES");
    printf("VK_COMPUTE_PHYSICAL_DEVICE_COUNT=%u\n", device_count);
    if (!device_count)
        goto fail;
    devices = calloc(device_count, sizeof(*devices));
    if (!devices)
        goto fail;
    TRY(vkEnumeratePhysicalDevices(instance, &device_count, devices),
        "ENUMERATE_PHYSICAL_DEVICES");

    VkPhysicalDevice physical_device = devices[0];
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(physical_device, &properties);
    printf("VK_COMPUTE_DEVICE_NAME=%s\n", properties.deviceName);
    printf("VK_COMPUTE_DEVICE_API=%u.%u.%u\n",
           VK_API_VERSION_MAJOR(properties.apiVersion),
           VK_API_VERSION_MINOR(properties.apiVersion),
           VK_API_VERSION_PATCH(properties.apiVersion));
    printf("VK_COMPUTE_DRIVER_VERSION=%u\n", properties.driverVersion);

    VkPhysicalDeviceMemoryProperties memory_properties;
    vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);
    uint32_t host_type = UINT32_MAX;
    VkMemoryPropertyFlags host_flags = 0;
    if (choose_memory_type(physical_device, ~0u,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &host_type,
                           &host_flags) != 0)
        goto fail;
    printf("VK_COMPUTE_HOST_MEMORY_TYPE=%u\n", host_type);
    printf("VK_COMPUTE_HOST_MEMORY_FLAGS=0x%x\n", (unsigned)host_flags);
    printf("VK_COMPUTE_HOST_MEMORY_HEAP=%u\n",
           memory_properties.memoryTypes[host_type].heapIndex);

    uint32_t family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &family_count,
                                             NULL);
    VkQueueFamilyProperties *families =
        calloc(family_count, sizeof(*families));
    if (!families)
        goto fail;
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &family_count,
                                             families);
    uint32_t family = UINT32_MAX;
    for (uint32_t i = 0; i < family_count; ++i)
        if (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
            family = i;
            break;
        }
    free(families);
    if (family == UINT32_MAX)
        goto fail;
    printf("VK_COMPUTE_QUEUE_FAMILY=%u\n", family);

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };
    VkDeviceCreateInfo device_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
    };
    TRY(vkCreateDevice(physical_device, &device_info, NULL, &device),
        "CREATE_DEVICE");
    printf("VK_COMPUTE_CREATE_DEVICE=0\n");

    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, family, 0, &queue);

    VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                               VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    uint32_t input_type = 0, output_type = 0;
    VkMemoryPropertyFlags input_flags = 0, output_flags = 0;
    VkDeviceSize buffer_size = (VkDeviceSize)ELEMENTS * sizeof(uint32_t);
    TRY(make_buffer(device, physical_device, buffer_size, usage,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &input_buffer,
                    &input_memory, &input_type, &input_flags),
        "ALLOC_INPUT");
    TRY(make_buffer(device, physical_device, buffer_size, usage,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &output_buffer,
                    &output_memory, &output_type, &output_flags),
        "ALLOC_OUTPUT");
    printf("VK_COMPUTE_INPUT_MEMORY_TYPE=%u\n", input_type);
    printf("VK_COMPUTE_OUTPUT_MEMORY_TYPE=%u\n", output_type);
    printf("VK_COMPUTE_MEMORY_COHERENT=%d\n",
           !!(input_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));

    TRY(vkMapMemory(device, input_memory, 0, VK_WHOLE_SIZE, 0, &input_map),
        "MAP_INPUT");
    TRY(vkMapMemory(device, output_memory, 0, VK_WHOLE_SIZE, 0, &output_map),
        "MAP_OUTPUT");
    printf("VK_COMPUTE_MAP_INPUT_OFFSET=0\n");
    printf("VK_COMPUTE_MAP_OUTPUT_OFFSET=0\n");

    uint32_t *input = input_map;
    for (uint32_t i = 0; i < ELEMENTS; ++i)
        input[i] = i * 17u + 3u;
    if (!(input_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
        VkMappedMemoryRange range = {
            .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
            .memory = input_memory,
            .offset = 0,
            .size = VK_WHOLE_SIZE,
        };
        TRY(vkFlushMappedMemoryRanges(device, 1, &range), "FLUSH_INPUT");
    }

    VkShaderModuleCreateInfo shader_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = VK_COMPUTE_PROBE_SPV_WORDS * sizeof(uint32_t),
        .pCode = vk_compute_probe_spv,
    };
    TRY(vkCreateShaderModule(device, &shader_info, NULL, &shader),
        "CREATE_SHADER");

    VkDescriptorSetLayoutBinding bindings[2] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        },
    };
    VkDescriptorSetLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2,
        .pBindings = bindings,
    };
    TRY(vkCreateDescriptorSetLayout(device, &layout_info, NULL,
                                    &descriptor_layout),
        "CREATE_DESCRIPTOR_LAYOUT");

    VkPipelineLayoutCreateInfo pipeline_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &descriptor_layout,
    };
    TRY(vkCreatePipelineLayout(device, &pipeline_layout_info, NULL,
                               &pipeline_layout),
        "CREATE_PIPELINE_LAYOUT");

    VkPipelineShaderStageCreateInfo stage = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
        .module = shader,
        .pName = "main",
    };
    VkComputePipelineCreateInfo pipeline_info = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = stage,
        .layout = pipeline_layout,
    };
    TRY(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline_info,
                                 NULL, &pipeline),
        "CREATE_PIPELINE");
    printf("VK_COMPUTE_CREATE_PIPELINE=0\n");

    VkDescriptorPoolSize pool_sizes[1] = {
        {.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 2},
    };
    VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1,
        .poolSizeCount = 1,
        .pPoolSizes = pool_sizes,
    };
    TRY(vkCreateDescriptorPool(device, &pool_info, NULL, &descriptor_pool),
        "CREATE_DESCRIPTOR_POOL");

    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo set_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &descriptor_layout,
    };
    TRY(vkAllocateDescriptorSets(device, &set_info, &descriptor_set),
        "ALLOCATE_DESCRIPTOR_SET");

    VkDescriptorBufferInfo input_descriptor = {
        .buffer = input_buffer,
        .offset = 0,
        .range = VK_WHOLE_SIZE,
    };
    VkDescriptorBufferInfo output_descriptor = {
        .buffer = output_buffer,
        .offset = 0,
        .range = VK_WHOLE_SIZE,
    };
    VkWriteDescriptorSet writes[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptor_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &input_descriptor,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptor_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &output_descriptor,
        },
    };
    vkUpdateDescriptorSets(device, 2, writes, 0, NULL);

    VkCommandPoolCreateInfo command_pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = family,
    };
    TRY(vkCreateCommandPool(device, &command_pool_info, NULL, &command_pool),
        "CREATE_COMMAND_POOL");
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo command_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    TRY(vkAllocateCommandBuffers(device, &command_info, &command_buffer),
        "ALLOCATE_COMMAND_BUFFER");
    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    TRY(vkBeginCommandBuffer(command_buffer, &begin_info),
        "BEGIN_COMMAND_BUFFER");
    vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                            pipeline_layout, 0, 1, &descriptor_set, 0, NULL);
    vkCmdDispatch(command_buffer, GROUPS, 1, 1);
    TRY(vkEndCommandBuffer(command_buffer), "END_COMMAND_BUFFER");

    VkFenceCreateInfo fence_info = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
    };
    TRY(vkCreateFence(device, &fence_info, NULL, &fence), "CREATE_FENCE");
    VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &command_buffer,
    };
    TRY(vkQueueSubmit(queue, 1, &submit_info, fence), "QUEUE_SUBMIT");
    printf("VK_COMPUTE_QUEUE_SUBMIT=0\n");
    TRY(vkWaitForFences(device, 1, &fence, VK_TRUE, 10000000000ull),
        "WAIT_FENCE");
    printf("VK_COMPUTE_WAIT_FENCE=0\n");
    TRY(vkQueueWaitIdle(queue), "QUEUE_WAIT_IDLE");
    printf("VK_COMPUTE_FENCE=0\n");

    if (!(output_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
        VkMappedMemoryRange range = {
            .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
            .memory = output_memory,
            .offset = 0,
            .size = VK_WHOLE_SIZE,
        };
        TRY(vkInvalidateMappedMemoryRanges(device, 1, &range),
            "INVALIDATE_OUTPUT");
    }
    const uint32_t *output = output_map;
    uint32_t mismatches = 0;
    for (uint32_t i = 0; i < ELEMENTS; ++i) {
        uint32_t expected = (i * 17u + 3u) * 3u + 7u;
        if (output[i] != expected)
            mismatches++;
    }
    printf("VK_COMPUTE_SAMPLE_INPUT=%u\n", input[0]);
    printf("VK_COMPUTE_SAMPLE_OUTPUT=%u\n", output[0]);
    printf("VK_COMPUTE_SAMPLE_EXPECTED=%u\n", (0u * 17u + 3u) * 3u + 7u);
    printf("VK_COMPUTE_MISMATCHES=%u\n", mismatches);
    if (mismatches)
        goto fail;

    printf("VK_COMPUTE_OK=1\n");
    ok = 1;

fail:
    if (device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device);
        if (input_map)
            vkUnmapMemory(device, input_memory);
        if (output_map)
            vkUnmapMemory(device, output_memory);
        if (fence)
            vkDestroyFence(device, fence, NULL);
        if (command_pool)
            vkDestroyCommandPool(device, command_pool, NULL);
        if (descriptor_pool)
            vkDestroyDescriptorPool(device, descriptor_pool, NULL);
        if (pipeline)
            vkDestroyPipeline(device, pipeline, NULL);
        if (pipeline_layout)
            vkDestroyPipelineLayout(device, pipeline_layout, NULL);
        if (descriptor_layout)
            vkDestroyDescriptorSetLayout(device, descriptor_layout, NULL);
        if (shader)
            vkDestroyShaderModule(device, shader, NULL);
        if (input_buffer)
            vkDestroyBuffer(device, input_buffer, NULL);
        if (output_buffer)
            vkDestroyBuffer(device, output_buffer, NULL);
        if (input_memory)
            vkFreeMemory(device, input_memory, NULL);
        if (output_memory)
            vkFreeMemory(device, output_memory, NULL);
        vkDestroyDevice(device, NULL);
    }
    free(devices);
    if (instance != VK_NULL_HANDLE)
        vkDestroyInstance(instance, NULL);
    if (!ok)
        printf("VK_COMPUTE_OK=0\n");
    return ok ? 0 : 1;
}
