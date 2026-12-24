#include "vulkan_probe.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <vulkan/vulkan.h>

static bool extension_present(const VkExtensionProperties *p, uint32_t n, const char *name)
{
    for (uint32_t i = 0; i < n; i++)
        if (strcmp(p[i].extensionName, name) == 0) return true;
    return false;
}
static VkFormatFeatureFlags buffer_features(VkPhysicalDevice d, VkFormat f)
{
    VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(d, f, &p); return p.bufferFeatures;
}
static VkFormatFeatureFlags image_features(VkPhysicalDevice d, VkFormat f)
{
    VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(d, f, &p); return p.optimalTilingFeatures;
}

bool n64_vulkan_probe(N64VulkanProbe *p)
{
    if (!p) return false;
    memset(p, 0, sizeof(*p));
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "Paralelogramo NVK preflight", .applicationVersion = 1,
        .pEngineName = "Paralelogramo", .engineVersion = 1, .apiVersion = VK_API_VERSION_1_2 };
    VkInstanceCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&ci, NULL, &instance) != VK_SUCCESS) return false;
    p->instance_created = true;

    uint32_t count = 0;
    if (vkEnumeratePhysicalDevices(instance, &count, NULL) != VK_SUCCESS || !count) {
        vkDestroyInstance(instance, NULL); return false;
    }
    VkPhysicalDevice *list = calloc(count, sizeof(*list));
    if (!list) { vkDestroyInstance(instance, NULL); return false; }
    if (vkEnumeratePhysicalDevices(instance, &count, list) != VK_SUCCESS) {
        free(list); vkDestroyInstance(instance, NULL); return false;
    }

    VkPhysicalDevice d = VK_NULL_HANDLE;
    for (uint32_t i = 0; i < count && d == VK_NULL_HANDLE; i++) {
        uint32_t qcount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(list[i], &qcount, NULL);
        VkQueueFamilyProperties *q = calloc(qcount, sizeof(*q));
        if (!q) continue;
        vkGetPhysicalDeviceQueueFamilyProperties(list[i], &qcount, q);
        for (uint32_t j = 0; j < qcount; j++) {
            VkQueueFlags need = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
            if (q[j].queueCount && (q[j].queueFlags & need) == need) { d = list[i]; break; }
        }
        free(q);
    }
    free(list);
    if (d == VK_NULL_HANDLE) { vkDestroyInstance(instance, NULL); return false; }
    p->device_found = true;
    p->has_graphics_compute_queue = true;

    VkPhysicalDeviceSubgroupProperties sg = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES };
    VkPhysicalDeviceProperties2 props = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &sg };
    vkGetPhysicalDeviceProperties2(d, &props);
    p->api_version = props.properties.apiVersion;
    snprintf(p->device_name, sizeof(p->device_name), "%s", props.properties.deviceName);
    p->subgroup_size = sg.subgroupSize;

    VkPhysicalDeviceVulkan12Features f12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
    VkPhysicalDeviceVulkan11Features f11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &f12 };
    VkPhysicalDeviceFeatures2 f = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f11 };
    vkGetPhysicalDeviceFeatures2(d, &f);
    p->storage_buffer_16bit = f11.storageBuffer16BitAccess;
    p->storage_buffer_8bit = f12.storageBuffer8BitAccess;
    p->shader_int16 = f.features.shaderInt16;
    p->shader_int8 = f12.shaderInt8;
    p->timeline_semaphore = f12.timelineSemaphore;

    VkSubgroupFeatureFlags subgroup_need = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT |
        VK_SUBGROUP_FEATURE_VOTE_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT;
    p->subgroup_compute = (sg.subgroupSupportedStages & VK_SHADER_STAGE_COMPUTE_BIT) != 0;
    p->subgroup_required_ops = (sg.subgroupSupportedOperations & subgroup_need) == subgroup_need;
    p->subgroup_size_32_to_64 = sg.subgroupSize >= 32 && sg.subgroupSize <= 64;

    VkFormatFeatureFlags texel = VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT;
    p->r8_uint_uniform_texel = (buffer_features(d, VK_FORMAT_R8_UINT) & texel) != 0;
    p->rgba16_uint_uniform_texel = (buffer_features(d, VK_FORMAT_R16G16B16A16_UINT) & texel) != 0;
    p->rgba32_sint_uniform_texel = (buffer_features(d, VK_FORMAT_R32G32B32A32_SINT) & texel) != 0;

    VkFormatFeatureFlags u = image_features(d, VK_FORMAT_R8G8B8A8_UINT);
    VkFormatFeatureFlags us = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    p->rgba8_uint_storage_sampled = (u & us) == us;
    p->rgba8_uint_color_attachment = (u & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
    VkFormatFeatureFlags n = image_features(d, VK_FORMAT_R8G8B8A8_UNORM);
    VkFormatFeatureFlags nr = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    p->rgba8_unorm_color_sampled_transfer = (n & nr) == nr;

    uint32_t ec = 0;
    if (vkEnumerateDeviceExtensionProperties(d, NULL, &ec, NULL) == VK_SUCCESS && ec) {
        VkExtensionProperties *ext = calloc(ec, sizeof(*ext));
        if (ext) {
            if (vkEnumerateDeviceExtensionProperties(d, NULL, &ec, ext) == VK_SUCCESS)
                p->external_memory_host = extension_present(ext, ec, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
            free(ext);
        }
    }

    p->core_requirements_met =
        (VK_VERSION_MAJOR(p->api_version) > 1 ||
         (VK_VERSION_MAJOR(p->api_version) == 1 && VK_VERSION_MINOR(p->api_version) >= 2)) &&
        p->storage_buffer_16bit && p->storage_buffer_8bit && p->has_graphics_compute_queue &&
        p->r8_uint_uniform_texel && p->rgba16_uint_uniform_texel && p->rgba32_sint_uniform_texel &&
        p->rgba8_uint_storage_sampled && p->rgba8_uint_color_attachment &&
        p->rgba8_unorm_color_sampled_transfer;

    vkDestroyInstance(instance, NULL);
    return true;
}
