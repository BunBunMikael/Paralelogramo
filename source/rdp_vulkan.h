#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void *n64_rdp_vulkan_create(void *rdram, size_t rdram_size);
void n64_rdp_vulkan_destroy(void *backend);
void n64_rdp_vulkan_enqueue(void *backend, unsigned num_words, const uint32_t *words);
void n64_rdp_vulkan_sync_load(void *backend);
void n64_rdp_vulkan_sync_pipe(void *backend);
void n64_rdp_vulkan_sync_tile(void *backend);
void n64_rdp_vulkan_sync_full(void *backend);
void n64_rdp_vulkan_set_vi_register(void *backend, unsigned index, uint32_t value);
void n64_rdp_vulkan_begin_frame(void *backend);
/* Returns the latest completed frame; readback is double-buffered. */
const uint8_t *n64_rdp_vulkan_scanout(void *backend, uint32_t current_line,
                                      const uint32_t *hstart_history,
                                      const uint32_t *xscale_history,
                                      unsigned history_count,
                                      uint32_t current_hstart, uint32_t current_xscale,
                                      unsigned *width, unsigned *height);
const char *n64_rdp_vulkan_error(void *backend);

#ifdef __cplusplus
}
#endif
