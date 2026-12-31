#include "rdp_vulkan.h"

#include <atomic>
#include <new>
#include <vector>

#include "rdp_device.hpp"
#include "context.hpp"

extern "C" PFN_vkVoidFunction VKAPI_CALL
n64_vk_get_instance_proc_addr(VkInstance instance, const char *name);

struct N64RdpVulkan
{
    struct Validation final : RDP::ValidationInterface
    {
        explicit Validation(std::atomic<const char *> *error_) : error(error_) {}
        void report_rdp_crash(RDP::ValidationError, const char *message) override
        {
            error->store(message, std::memory_order_relaxed);
        }
        std::atomic<const char *> *error;
    };

    N64RdpVulkan() : validation(&error) {}

    Vulkan::Context context;
    Vulkan::Device device;
    RDP::CommandProcessor *processor = nullptr;
    std::vector<RDP::RGBA> pixels;
    RDP::VIScanoutBuffer scanout_buffers[2];
    bool scanout_pending[2] = {false, false};
    unsigned scanout_write_index = 0;
    unsigned output_width = 0;
    unsigned output_height = 0;
    std::atomic<const char *> error{nullptr};
    Validation validation;

    ~N64RdpVulkan()
    {
        delete processor;
        processor = nullptr;
    }
};

extern "C" void *n64_rdp_vulkan_create(void *rdram, size_t rdram_size)
{
    if (!rdram || !rdram_size)
        return nullptr;
    if (!Vulkan::Context::init_loader(n64_vk_get_instance_proc_addr))
        return nullptr;

    N64RdpVulkan *backend = new (std::nothrow) N64RdpVulkan();
    if (!backend)
        return nullptr;

    /*
     * The pinned ParaLLEl-RDP revision requires the Vulkan 1.2 storage-buffer
     * feature set (notably 8-bit and 16-bit storage). Granite's compatibility
     * default is Vulkan 1.1, which can make it select the extension fallback
     * path even on NVK devices that expose the Vulkan 1.2 core interface.
     * Match the capability level already required by n64_vulkan_probe().
     * Context copies this structure during set_application_info().
     */
    const VkApplicationInfo app_info = {
        VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr,
        "Paralelogramo", 1, "ParaLLEl-RDP", 1, VK_API_VERSION_1_2
    };
    backend->context.set_application_info(&app_info);
    if (!backend->context.init_instance_and_device(nullptr, 0, nullptr, 0, 0)) {
        delete backend;
        return nullptr;
    }

    backend->device.set_context(backend->context);
    backend->device.init_frame_contexts(3);
    /*
     * Hidden RDRAM is renderer-private scratch storage. Keep it in the
     * device's normal allocation domain; making it host-visible is only
     * needed by ParaLLEl-RDP's dump/debug path and needlessly constrains
     * allocation on the Switch's NVK memory heaps.
     */
    backend->processor = new (std::nothrow) RDP::CommandProcessor(
        backend->device, rdram, 0, rdram_size, rdram_size / 2u, 0);
    if (!backend->processor || !backend->processor->device_is_supported()) {
        delete backend;
        return nullptr;
    }
    backend->processor->set_validation_interface(&backend->validation);
    return backend;
}

extern "C" void n64_rdp_vulkan_destroy(void *opaque)
{
    delete static_cast<N64RdpVulkan *>(opaque);
}

extern "C" void n64_rdp_vulkan_enqueue(void *opaque, unsigned num_words, const uint32_t *words)
{
    auto *backend = static_cast<N64RdpVulkan *>(opaque);
    if (backend && backend->processor && words && num_words)
        backend->processor->enqueue_command(num_words, words);
}

static void n64_rdp_vulkan_wait_idle(N64RdpVulkan *backend)
{
    if (!backend || !backend->processor)
        return;
    uint64_t timeline = backend->processor->signal_timeline();
    backend->processor->wait_for_timeline(timeline);
}

/*
 * ParaLLEl-RDP consumes the display list in submission order and implements
 * the RDP synchronization opcodes in its own command stream. LOAD/PIPE/TILE
 * therefore need no host-side idle wait: blocking the Switch CPU here would
 * serialize otherwise asynchronous GPU work without adding ordering.
 *
 * SYNC_FULL remains a host-visible completion point because the machine
 * raises MI_INTR_DP only after this wait returns.
 */
extern "C" void n64_rdp_vulkan_sync_load(void *opaque)
{
    (void)opaque;
}

extern "C" void n64_rdp_vulkan_sync_pipe(void *opaque)
{
    (void)opaque;
}

extern "C" void n64_rdp_vulkan_sync_tile(void *opaque)
{
    (void)opaque;
}

extern "C" void n64_rdp_vulkan_sync_full(void *opaque)
{
    n64_rdp_vulkan_wait_idle(static_cast<N64RdpVulkan *>(opaque));
}

extern "C" void n64_rdp_vulkan_set_vi_register(void *opaque, unsigned index, uint32_t value)
{
    auto *backend = static_cast<N64RdpVulkan *>(opaque);
    if (backend && backend->processor && index < unsigned(RDP::VIRegister::Count))
        backend->processor->set_vi_register(RDP::VIRegister(index), value);
}

extern "C" void n64_rdp_vulkan_begin_frame(void *opaque)
{
    auto *backend = static_cast<N64RdpVulkan *>(opaque);
    if (backend && backend->processor)
        backend->processor->begin_frame_context();
}

extern "C" const uint8_t *n64_rdp_vulkan_scanout(void *opaque, uint32_t current_line,
                                                  const uint32_t *hstart_history,
                                                  const uint32_t *xscale_history,
                                                  unsigned history_count,
                                                  uint32_t current_hstart, uint32_t current_xscale,
                                                  unsigned *width, unsigned *height)
{
    auto *backend = static_cast<N64RdpVulkan *>(opaque);
    if (width) *width = 0;
    if (height) *height = 0;
    if (!backend || !backend->processor || !width || !height)
        return nullptr;
    backend->processor->set_vi_register(RDP::VIRegister::VCurrentLine, current_line & 1u);

    /* Replay the captured H_START/X_SCALE history so raster changes affect
     * only scanlines after the hardware latch boundary. */
    if (hstart_history && xscale_history && history_count > 1u) {
        const auto hreg = RDP::VIRegister::HStart;
        const auto xreg = RDP::VIRegister::XScale;
        uint32_t previous_h = hstart_history[0];
        uint32_t previous_x = xscale_history[0];
        backend->processor->set_vi_register(hreg, previous_h);
        backend->processor->set_vi_register(xreg, previous_x);
        backend->processor->begin_vi_register_per_scanline(
            RDP::VideoInterface::PER_SCANLINE_HSTART_BIT |
            RDP::VideoInterface::PER_SCANLINE_XSCALE_BIT);
        unsigned first = current_line & 1u;
        if (first == 0u) first = 2u;
        for (unsigned line = first; line < history_count; line += 2u) {
            uint32_t next_h = hstart_history[line];
            uint32_t next_x = xscale_history[line];
            if (next_h != previous_h)
                backend->processor->set_vi_register_for_scanline(
                    RDP::VideoInterface::PER_SCANLINE_HSTART_BIT, next_h);
            if (next_x != previous_x)
                backend->processor->set_vi_register_for_scanline(
                    RDP::VideoInterface::PER_SCANLINE_XSCALE_BIT, next_x);
            if (next_h != previous_h || next_x != previous_x)
                backend->processor->latch_vi_register_for_scanline(line);
            previous_h = next_h;
            previous_x = next_x;
        }
        backend->processor->end_vi_register_per_scanline();
    }

    /* Harvest the previous frame's asynchronous GPU readback before queuing
     * this frame. Two independent host-visible buffers let the RDP render and
     * transfer the next scanout while the CPU presents the completed one. */
    RDP::ScanoutOptions options;
    options.persist_frame_on_invalid_input = true;
    options.upscale_deinterlacing = true;
    options.blend_previous_frame = false;

    unsigned read_index = backend->scanout_write_index ^ 1u;
    if (backend->scanout_pending[read_index]) {
        auto &completed = backend->scanout_buffers[read_index];
        if (completed.width && completed.height && completed.buffer && completed.fence) {
            completed.fence->wait();
            size_t bytes = size_t(completed.width) * completed.height * sizeof(uint32_t);
            backend->pixels.resize(size_t(completed.width) * completed.height);
            void *mapped = backend->device.map_host_buffer(*completed.buffer, Vulkan::MEMORY_ACCESS_READ_BIT);
            if (mapped) {
                memcpy(backend->pixels.data(), mapped, bytes);
                backend->device.unmap_host_buffer(*completed.buffer, Vulkan::MEMORY_ACCESS_READ_BIT);
                backend->output_width = completed.width;
                backend->output_height = completed.height;
            }
        }
        backend->scanout_pending[read_index] = false;
    }

    unsigned write_index = backend->scanout_write_index;
    auto &next = backend->scanout_buffers[write_index];
    backend->processor->scanout_async_buffer(next, options);
    backend->scanout_pending[write_index] = next.width != 0 && next.height != 0 &&
                                              bool(next.buffer) && bool(next.fence);
    backend->scanout_write_index ^= 1u;

    backend->processor->set_vi_register(RDP::VIRegister::HStart, current_hstart);
    backend->processor->set_vi_register(RDP::VIRegister::XScale, current_xscale);
    *width = backend->output_width;
    *height = backend->output_height;
    if (backend->pixels.empty() || !*width || !*height)
        return nullptr;
    return reinterpret_cast<const uint8_t *>(backend->pixels.data());
}

extern "C" const char *n64_rdp_vulkan_error(void *opaque)
{
    auto *backend = static_cast<N64RdpVulkan *>(opaque);
    return backend ? backend->error.load(std::memory_order_relaxed) : nullptr;
}
