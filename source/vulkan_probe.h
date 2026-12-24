#pragma once
#include <stdbool.h>
#include <stdint.h>
#define N64_VULKAN_DEVICE_NAME_SIZE 256
typedef struct {
 bool instance_created, device_found, has_graphics_compute_queue;
 bool storage_buffer_16bit, storage_buffer_8bit, shader_int16, shader_int8;
 bool timeline_semaphore, subgroup_compute, subgroup_required_ops, subgroup_size_32_to_64;
 bool r8_uint_uniform_texel, rgba16_uint_uniform_texel, rgba32_sint_uniform_texel;
 bool rgba8_uint_storage_sampled, rgba8_uint_color_attachment, rgba8_unorm_color_sampled_transfer;
 bool external_memory_host, core_requirements_met;
 uint32_t api_version, subgroup_size;
 char device_name[N64_VULKAN_DEVICE_NAME_SIZE];
} N64VulkanProbe;
bool n64_vulkan_probe(N64VulkanProbe *probe);
