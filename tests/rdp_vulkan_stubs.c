#include "../source/rdp_vulkan.h"

unsigned test_rdp_enqueue_calls;
unsigned test_rdp_enqueued_words;
unsigned test_rdp_last_enqueue_words;
unsigned test_rdp_begin_frame_calls;
unsigned test_rdp_sync_calls;

void test_rdp_reset_counters(void)
{
    test_rdp_enqueue_calls = 0;
    test_rdp_enqueued_words = 0;
    test_rdp_last_enqueue_words = 0;
    test_rdp_begin_frame_calls = 0;
    test_rdp_sync_calls = 0;
}

void *n64_rdp_vulkan_create(void *rdram, size_t size)
{
    (void)rdram;
    (void)size;
    return 0;
}

void n64_rdp_vulkan_destroy(void *backend) { (void)backend; }

void n64_rdp_vulkan_enqueue(void *backend, unsigned words, const uint32_t *data)
{
    (void)backend;
    (void)data;
    test_rdp_enqueue_calls++;
    test_rdp_enqueued_words += words;
    test_rdp_last_enqueue_words = words;
}

void n64_rdp_vulkan_sync_full(void *backend) { (void)backend; test_rdp_sync_calls++; }

void n64_rdp_vulkan_set_vi_register(void *backend, unsigned index, uint32_t value)
{
    (void)backend;
    (void)index;
    (void)value;
}

void n64_rdp_vulkan_begin_frame(void *backend) { (void)backend; test_rdp_begin_frame_calls++; }

const uint8_t *n64_rdp_vulkan_scanout(void *backend, uint32_t current_line,
                                      const uint32_t *hstart_history,
                                      const uint32_t *xscale_history,
                                      unsigned history_count,
                                      uint32_t current_hstart, uint32_t current_xscale,
                                      unsigned *width, unsigned *height)
{
    (void)backend;
    (void)current_line;
    (void)hstart_history;
    (void)xscale_history;
    (void)history_count;
    (void)current_hstart;
    (void)current_xscale;
    if (width) *width = 0;
    if (height) *height = 0;
    return 0;
}

const char *n64_rdp_vulkan_error(void *backend) { (void)backend; return 0; }
