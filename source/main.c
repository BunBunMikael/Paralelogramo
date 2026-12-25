#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <switch.h>
#include <vulkan/vulkan.h>

#include "browser.h"
#include "cpu.h"
#include "machine.h"
#include "rom.h"
#include "rdp_vulkan.h"
#include "audio.h"
#include "rsp.h"
#include "vulkan_probe.h"

static N64VulkanProbe vulkan_probe;

typedef struct {
    HidVibrationDeviceHandle handles[2];
    HidNpadIdType id;
    HidNpadStyleTag style;
    unsigned count;
    bool initialized;
    bool last_active;
    bool state_sent;
} N64RumbleOutput;

static N64RumbleOutput rumble_output[4];

static void rumble_send_off(N64RumbleOutput *output)
{
    if (!output->initialized || !output->state_sent || !output->last_active)
        return;
    if (output->style == HidNpadStyleTag_NpadGc) {
        (void)hidSendVibrationGcErmCommand(output->handles[0], HidVibrationGcErmCommand_Stop);
    } else {
        HidVibrationValue value = {0.0f, 160.0f, 0.0f, 320.0f};
        for (unsigned i = 0; i < output->count; i++)
            (void)hidSendVibrationValue(output->handles[i], &value);
    }
    output->last_active = false;
    output->state_sent = true;
}

static bool rumble_initialize(N64RumbleOutput *output, HidNpadIdType id)
{
    uint32_t styles = hidGetNpadStyleSet(id);
    HidNpadStyleTag style;
    unsigned count = 1u;
    if (styles & HidNpadStyleTag_NpadFullKey) {
        style = HidNpadStyleTag_NpadFullKey;
        count = 2u;
    } else if (styles & HidNpadStyleTag_NpadHandheld) {
        style = HidNpadStyleTag_NpadHandheld;
        count = 2u;
    } else if (styles & HidNpadStyleTag_NpadJoyDual) {
        style = HidNpadStyleTag_NpadJoyDual;
        count = 2u;
    } else if (styles & HidNpadStyleTag_NpadJoyLeft) {
        style = HidNpadStyleTag_NpadJoyLeft;
    } else if (styles & HidNpadStyleTag_NpadJoyRight) {
        style = HidNpadStyleTag_NpadJoyRight;
    } else if (styles & HidNpadStyleTag_NpadGc) {
        style = HidNpadStyleTag_NpadGc;
    } else {
        return false;
    }

    HidVibrationDeviceHandle handles[2] = {0};
    if (R_FAILED(hidInitializeVibrationDevices(handles, (s32)count, id, style)))
        return false;
    output->handles[0] = handles[0];
    output->handles[1] = handles[1];
    output->id = id;
    output->style = style;
    output->count = count;
    output->initialized = true;
    output->last_active = false;
    output->state_sent = false;
    return true;
}

static void update_rumble_output(PadState pads[4], N64Machine *machine)
{
    static const HidNpadIdType ids[4] = {
        HidNpadIdType_No1, HidNpadIdType_No2,
        HidNpadIdType_No3, HidNpadIdType_No4
    };
    for (unsigned player = 0; player < 4u; player++) {
        N64RumbleOutput *output = &rumble_output[player];
        if (!machine->controller[player].connected) {
            rumble_send_off(output);
            output->initialized = false;
            continue;
        }
        HidNpadIdType id = (player == 0u && padIsHandheld(&pads[0]))
            ? HidNpadIdType_Handheld : ids[player];
        if (output->initialized && output->id != id) {
            rumble_send_off(output);
            output->initialized = false;
        }
        if (!output->initialized && !rumble_initialize(output, id))
            continue;

        bool active = machine->controller[player].rumble_active;
        if (!output->state_sent || active != output->last_active) {
            if (output->style == HidNpadStyleTag_NpadGc) {
                (void)hidSendVibrationGcErmCommand(
                    output->handles[0],
                    active ? HidVibrationGcErmCommand_Start : HidVibrationGcErmCommand_Stop);
            } else {
                HidVibrationValue value = active
                    ? (HidVibrationValue){0.5f, 160.0f, 0.5f, 320.0f}
                    : (HidVibrationValue){0.0f, 160.0f, 0.0f, 320.0f};
                for (unsigned i = 0; i < output->count; i++)
                    (void)hidSendVibrationValue(output->handles[i], &value);
            }
            output->last_active = active;
            output->state_sent = true;
        }
    }
}


static void stop_all_rumble(void)
{
    for (unsigned i = 0; i < 4u; i++) {
        rumble_send_off(&rumble_output[i]);
        rumble_output[i].initialized = false;
    }
}

static void draw_vulkan_status(void)
{
    printf("NVK preflight: ");
    if (!vulkan_probe.instance_created) { printf("instance creation failed\n"); return; }
    if (!vulkan_probe.device_found) { printf("no graphics+compute device found\n"); return; }
    printf("%s Vulkan %u.%u\n", vulkan_probe.device_name,
           VK_VERSION_MAJOR(vulkan_probe.api_version), VK_VERSION_MINOR(vulkan_probe.api_version));
    printf("RDP core: %s; storage16=%u storage8=%u\n",
           vulkan_probe.core_requirements_met ? "PASS" : "FAIL",
           vulkan_probe.storage_buffer_16bit, vulkan_probe.storage_buffer_8bit);
    printf("Texel R8/RGBA16/RGBA32: %u/%u/%u\n",
           vulkan_probe.r8_uint_uniform_texel, vulkan_probe.rgba16_uint_uniform_texel,
           vulkan_probe.rgba32_sint_uniform_texel);
    printf("Images UINT=%u/%u UNORM=%u\n",
           vulkan_probe.rgba8_uint_storage_sampled, vulkan_probe.rgba8_uint_color_attachment,
           vulkan_probe.rgba8_unorm_color_sampled_transfer);
    printf("Extras int8/int16=%u/%u subgroup=%u timeline=%u host=%u\n",
           vulkan_probe.shader_int8, vulkan_probe.shader_int16,
           (vulkan_probe.subgroup_compute && vulkan_probe.subgroup_required_ops &&
            vulkan_probe.subgroup_size_32_to_64), vulkan_probe.timeline_semaphore,
           vulkan_probe.external_memory_host);
}

#define LIST_ROWS 12

static void draw_browser(const Browser *browser, const char *message)
{
    consoleClear();
    printf("Paralelogramo - Nintendo 64 for Switch\n");
    printf("SD: %s\n", strncmp(browser->path, "sdmc:", 5) == 0 ? browser->path + 5 : browser->path);
    printf("------------------------------------------------------------\n");

    if (browser->count == 0) {
        printf("\n  (This directory is empty)\n");
    } else {
        for (size_t row = 0; row < LIST_ROWS; row++) {
            size_t index = browser->first_visible + row;
            if (index >= browser->count)
                break;

            const BrowserEntry *entry = &browser->entries[index];
            printf("%c %s%s%s\n",
                   index == browser->selected ? '>' : ' ',
                   entry->name,
                   entry->is_directory ? "/" : "",
                   entry->is_rom ? "  [N64 ROM]" : "");
        }
    }

    printf("\n");
    if (browser->truncated)
        printf("Directory limit reached (%d entries).\n", BROWSER_MAX_ENTRIES);
    draw_vulkan_status();
    if (message && message[0])
        printf("%s\n", message);
    printf("\nD-Pad: move   A: open/load   B: parent   X: refresh   +: exit\n");
}

static void draw_rom_info(const RomImage *rom, const N64Cpu *cpu, const char *message)
{
    consoleClear();
    printf("Paralelogramo - ROM loaded\n");
    printf("------------------------------------------------------------\n");
    printf("Title:       %.20s\n", rom->title);
    printf("ROM size:    %zu bytes (%.2f MiB)\n",
           rom->size, (double)rom->size / (1024.0 * 1024.0));
    printf("Byte order:  %s\n", rom_byte_order_name(rom->source_order));
    printf("Cart ID:     %c%c\n",
           (rom->cartridge_id >> 8) & 0xff,
           rom->cartridge_id & 0xff);
    printf("Country:     0x%02X\n", rom->country_code);
    printf("Path:        %s\n", rom->path);
    printf("\nThe ROM is normalized to canonical big-endian order.\n");
    printf("VR4300 instructions: %" PRIu64 "\n", cpu->instructions);
    printf("PC: 0x%016" PRIX64 "%s\n", cpu->pc, cpu->halted ? " (halted)" : "");
    draw_vulkan_status();
    if (message && message[0])
        printf("\n%s\n", message);
    printf("\nB: unload ROM and return to browser   +: exit\n");
}


static void present_rgba_frame(const uint8_t *rgba, unsigned source_width, unsigned source_height)
{
    if (!rgba || !source_width || !source_height)
        return;

    u32 framebuffer_width = 0, framebuffer_height = 0;
    u32 *framebuffer = gfxGetFramebuffer(&framebuffer_width, &framebuffer_height);
    if (!framebuffer || !framebuffer_width || !framebuffer_height)
        return;

    memset(framebuffer, 0, (size_t)framebuffer_width * framebuffer_height * sizeof(u32));
    unsigned output_width = framebuffer_width;
    unsigned output_height = (unsigned)((uint64_t)output_width * source_height / source_width);
    if (output_height > framebuffer_height) {
        output_height = framebuffer_height;
        output_width = (unsigned)((uint64_t)output_height * source_width / source_height);
    }
    if (!output_width || !output_height)
        return;

    unsigned left = (framebuffer_width - output_width) / 2u;
    unsigned top = (framebuffer_height - output_height) / 2u;
    for (unsigned y = 0; y < output_height; y++) {
        unsigned source_y = (unsigned)((uint64_t)y * source_height / output_height);
        u32 *destination = framebuffer + (size_t)(top + y) * framebuffer_width + left;
        for (unsigned x = 0; x < output_width; x++) {
            unsigned source_x = (unsigned)((uint64_t)x * source_width / output_width);
            memcpy(&destination[x], rgba + ((size_t)source_y * source_width + source_x) * 4u, 4u);
        }
    }
    gfxFlushBuffers();
    gfxSwapBuffers();
    gfxWaitForVsync();
}

static void update_controller(N64Machine *machine, unsigned player, u64 buttons, PadState *pad)
{
    uint16_t mapped = 0;
    if (buttons & HidNpadButton_A) mapped |= 0x8000u;
    if (buttons & HidNpadButton_B) mapped |= 0x4000u;
    if (buttons & HidNpadButton_ZL) mapped |= 0x2000u;
    if (buttons & HidNpadButton_Plus) mapped |= 0x1000u;
    if (buttons & HidNpadButton_Up) mapped |= 0x0800u;
    if (buttons & HidNpadButton_Down) mapped |= 0x0400u;
    if (buttons & HidNpadButton_Left) mapped |= 0x0200u;
    if (buttons & HidNpadButton_Right) mapped |= 0x0100u;
    if (buttons & HidNpadButton_L) mapped |= 0x0020u;
    if (buttons & HidNpadButton_R) mapped |= 0x0010u;
    if (buttons & HidNpadButton_X) mapped |= 0x0001u;
    if (buttons & HidNpadButton_Y) mapped |= 0x0004u;

    if (player >= 4u)
        return;
    machine->controller[player].connected = padIsConnected(pad);
    if (!machine->controller[player].connected) {
        machine->controller[player].buttons = 0;
        machine->controller[player].stick_x = 0;
        machine->controller[player].stick_y = 0;
        machine->controller[player].rumble_active = false;
        return;
    }

    HidAnalogStickState stick = padGetStickPos(pad, 0);
    HidAnalogStickState cstick = padGetStickPos(pad, 1);
    if (cstick.y > 12000) mapped |= 0x0008u;
    if (cstick.y < -12000) mapped |= 0x0004u;
    if (cstick.x < -12000) mapped |= 0x0002u;
    if (cstick.x > 12000) mapped |= 0x0001u;
    machine->controller[player].buttons = mapped;
    machine->controller[player].stick_x = (int8_t)(stick.x / 256);
    machine->controller[player].stick_y = (int8_t)(stick.y / 256);
}

static void move_selection(Browser *browser, int direction)
{
    if (!browser->count)
        return;

    if (direction < 0 && browser->selected > 0)
        browser->selected--;
    else if (direction > 0 && browser->selected + 1 < browser->count)
        browser->selected++;

    if (browser->selected < browser->first_visible)
        browser->first_visible = browser->selected;
    else if (browser->selected >= browser->first_visible + LIST_ROWS)
        browser->first_visible = browser->selected - LIST_ROWS + 1;
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    consoleInit(NULL);
    (void)n64_vulkan_probe(&vulkan_probe);
    padConfigureInput(4, HidNpadStyleSet_NpadStandard);

    PadState pads[4];
    padInitializeDefault(&pads[0]);
    padInitialize(&pads[1], HidNpadIdType_No2, HidNpadStyleSet_NpadStandard);
    padInitialize(&pads[2], HidNpadIdType_No3, HidNpadStyleSet_NpadStandard);
    padInitialize(&pads[3], HidNpadIdType_No4, HidNpadStyleSet_NpadStandard);

    Result mount_result = fsdevMountSdmc();
    Browser browser;
    RomImage rom = {0};
    N64Machine machine = {0};
    N64Cpu cpu = {0};
    bool rom_loaded = false;
    bool cpu_started = false;
    char message[192] = "";

    if (R_FAILED(mount_result)) {
        snprintf(message, sizeof(message),
                 "Could not mount SD card (0x%08X).", (unsigned)mount_result);
        memset(&browser, 0, sizeof(browser));
        snprintf(browser.path, sizeof(browser.path), "sdmc:/");
    } else if (!browser_init(&browser, "sdmc:/")) {
        snprintf(message, sizeof(message), "Could not read the SD card root.");
        memset(&browser, 0, sizeof(browser));
        snprintf(browser.path, sizeof(browser.path), "sdmc:/");
    }

    while (appletMainLoop()) {
        if (!rom_loaded || !machine.rdp_backend) {
            if (rom_loaded)
                draw_rom_info(&rom, &cpu, message);
            else
                draw_browser(&browser, message);
            consoleUpdate(NULL);
        }
        message[0] = '\0';

        for (unsigned player = 0; player < 4u; player++)
            padUpdate(&pads[player]);
        u64 buttons = padGetButtons(&pads[0]);
        u64 down = padGetButtonsDown(&pads[0]);
        if (rom_loaded) {
            for (unsigned player = 0; player < 4u; player++)
                update_controller(&machine, player, padGetButtons(&pads[player]), &pads[player]);
            if (machine.audio_backend)
                n64_audio_poll(machine.audio_backend);
            if (cpu_started) {
                n64_cpu_run(&cpu, &machine, 1562500u);
                update_rumble_output(pads, &machine);
                if (machine.rdp_backend) {
                    unsigned width = 0, height = 0;
                    const uint8_t *rgba = n64_rdp_vulkan_scanout(
                        machine.rdp_backend, machine.vi_regs[4],
                        machine.vi_scanline_hstart, machine.vi_scanline_xscale,
                        N64_VI_SCANLINE_COUNT, machine.vi_regs[9], machine.vi_regs[12],
                        &width, &height);
                    if (rgba)
                        present_rgba_frame(rgba, width, height);
                }
            }
        }

        if (down & HidNpadButton_Plus)
            break;

        if (rom_loaded) {
            if (down & HidNpadButton_B) {
                stop_all_rumble();
                n64_rsp_reset();
                n64_rdp_vulkan_destroy(machine.rdp_backend);
                machine.rdp_backend = NULL;
                n64_machine_destroy(&machine);
                rom_unload(&rom);
                rom_loaded = false;
                cpu_started = false;
            }
            continue;
        }

        if (down & HidNpadButton_Up)
            move_selection(&browser, -1);
        if (down & HidNpadButton_Down)
            move_selection(&browser, 1);

        if (down & HidNpadButton_B) {
            if (!browser_go_parent(&browser))
                snprintf(message, sizeof(message), "Already at SD root.");
        }

        if (down & HidNpadButton_X) {
            if (!browser_refresh(&browser))
                snprintf(message, sizeof(message), "Could not refresh this directory.");
        }

        if (down & HidNpadButton_A) {
            const BrowserEntry *entry = browser_selected(&browser);
            if (!entry) {
                snprintf(message, sizeof(message), "No entry selected.");
            } else if (entry->is_directory) {
                if (!browser_enter_selected(&browser))
                    snprintf(message, sizeof(message), "Could not open directory.");
            } else if (entry->is_rom) {
                char path[BROWSER_PATH_MAX];
                int written = snprintf(path, sizeof(path), "%s%s%s",
                                       browser.path,
                                       strcmp(browser.path, "sdmc:/") == 0 ? "" : "/",
                                       entry->name);
                if (written < 0 || (size_t)written >= sizeof(path)) {
                    snprintf(message, sizeof(message), "ROM path is too long.");
                } else {
                    n64_rsp_reset();
                    if (!rom_load(&rom, path)) {
                        snprintf(message, sizeof(message),
                                 "Could not load this ROM. Check its header and file size.");
                    } else if (!n64_machine_init(&machine, &rom)) {
                        rom_unload(&rom);
                        snprintf(message, sizeof(message), "Could not allocate N64 base RDRAM.");
                    } else if (!n64_cpu_boot_hle(&cpu, &machine)) {
                        bool checksum_mismatch = machine.cic_checksum_checked &&
                                                 !machine.cic_checksum_valid;
                        n64_machine_destroy(&machine);
                        rom_unload(&rom);
                        snprintf(message, sizeof(message), checksum_mismatch
                                 ? "Cartridge CIC checksum mismatch."
                                 : "Could not initialize the VR4300 HLE boot state.");
                    } else {
                        machine.audio_backend = n64_audio_create();
                        machine.rdp_backend = n64_rdp_vulkan_create(machine.rdram, machine.rdram_size);
                        if (machine.rdp_backend) {
                            for (unsigned vi = 0; vi < 14u; vi++)
                                n64_rdp_vulkan_set_vi_register(machine.rdp_backend, vi, machine.vi_regs[vi]);
                            /* Establish the initial frame context; subsequent
                             * rotations are driven by VI terminal-count timing. */
                            n64_rdp_vulkan_begin_frame(machine.rdp_backend);
                        } else {
                            snprintf(message, sizeof(message), "NVK/ParaLLEl-RDP initialization failed; video output unavailable.");
                        }
                        cpu_started = true;
                        rom_loaded = true;
                    }
                }
            } else {
                snprintf(message, sizeof(message), "Not an N64 ROM: %s", entry->name);
            }
        }
    }

    stop_all_rumble();
    n64_rsp_reset();
    n64_rdp_vulkan_destroy(machine.rdp_backend);
    machine.rdp_backend = NULL;
    n64_machine_destroy(&machine);
    rom_unload(&rom);
    fsdevUnmountDevice("sdmc");
    consoleExit(NULL);
    return 0;
}
