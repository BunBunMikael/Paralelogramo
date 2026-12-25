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
    if (!backend->context.init_instance_and_device(nullptr, 0, nullptr, 0, 0)) {
        delete backend;
        return nullptr;
    }

    backend->device.set_context(backend->context);
    backend->device.init_frame_contexts(3);
    RDP::CommandProcessorFlags flags =
        RDP::COMMAND_PROCESSOR_FLAG_HOST_VISIBLE_HIDDEN_RDRAM_BIT;
    backend->processor = new (std::nothrow) RDP::CommandProcessor(
        backend->device, rdram, 0, rdram_size, rdram_size / 2u, flags);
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

extern "C" void n64_rdp_vulkan_sync_full(void *opaque)
{
    auto *backend = static_cast<N64RdpVulkan *>(opaque);
    if (!backend || !backend->processor)
        return;
    uint64_t timeline = backend->processor->signal_timeline();
    backend->processor->wait_for_timeline(timeline);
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
                                                  unsigned *width, unsigned *height)
{
    auto *backend = static_cast<N64RdpVulkan *>(opaque);
    if (width) *width = 0;
    if (height) *height = 0;
    if (!backend || !backend->processor || !width || !height)
        return nullptr;
    backend->processor->set_vi_register(RDP::VIRegister::VCurrentLine, current_line & 1u);

    /* Match the N64 field-selection path used by the ares integration. Keep
     * the last valid image when VI registers temporarily describe a blank or
     * degenerate frame (common during mode changes and boot-time setup). */
    RDP::ScanoutOptions options;
    options.persist_frame_on_invalid_input = true;
    options.upscale_deinterlacing = true;
    options.blend_previous_frame = false;
    backend->processor->scanout_sync(backend->pixels, *width, *height, options);
    if (backend->pixels.empty() || !*width || !*height)
        return nullptr;
    return reinterpret_cast<const uint8_t *>(backend->pixels.data());
}

extern "C" const char *n64_rdp_vulkan_error(void *opaque)
{
    auto *backend = static_cast<N64RdpVulkan *>(opaque);
    return backend ? backend->error.load(std::memory_order_relaxed) : nullptr;
}
