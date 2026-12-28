#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rom.h"

#define N64_RDRAM_BASE_SIZE (4u * 1024u * 1024u)
#define N64_RDRAM_EXPANDED_SIZE (8u * 1024u * 1024u)
#define N64_SRAM_BASE 0x08000000u
#define N64_SRAM_SIZE (32u * 1024u)
#define N64_EEPROM_SIZE 2048u
#define N64_EEPROM_WRITE_CYCLES 562500u
#define N64_CART_ROM_BASE 0x10000000u
#define N64_SP_MEM_SIZE 0x2000u
#define N64_SP_REG_BASE 0x04040000u
#define N64_DPC_BASE 0x04100000u
#define N64_PIF_RAM_SIZE 64u
#define N64_RDRAM_RESERVATION_GRANULE 16u
#define N64_VI_SCANLINE_COUNT 1024u

typedef enum {
    N64_MI_INTR_SP = 1u << 0,
    N64_MI_INTR_SI = 1u << 1,
    N64_MI_INTR_AI = 1u << 2,
    N64_MI_INTR_VI = 1u << 3,
    N64_MI_INTR_PI = 1u << 4,
    N64_MI_INTR_DP = 1u << 5
} N64MiInterrupt;

typedef enum {
    N64_CIC_UNKNOWN = 0,
    N64_CIC_6101 = 6101,
    N64_CIC_6102 = 6102,
    N64_CIC_6103 = 6103,
    N64_CIC_6105 = 6105,
    N64_CIC_6106 = 6106
} N64CicModel;

typedef enum {
    N64_PIF_BOOT_RESET = 0,
    N64_PIF_BOOT_HLE_READY = 1,
    N64_PIF_BOOT_RUNNING = 2
} N64PifBootState;

typedef struct {
    uint16_t buttons;
    int8_t stick_x;
    int8_t stick_y;
    int8_t center_x;
    int8_t center_y;
    bool connected;
    bool rumble_active;
    bool pak_address_error;
} N64ControllerState;

typedef struct {
    uint32_t sp_address;
    uint32_t dram_address;
    uint32_t length;
    uint32_t count;
    uint32_t skip;
    uint64_t cycles_remaining;
    uint32_t blocks_transferred;
    uint8_t cycle_phase;
    bool dram_to_sp;
} N64SpDma;

typedef struct {
    uint32_t dram_address;
    uint32_t cart_address;
    uint32_t length;
    uint64_t cycles_remaining;
    uint64_t total_cycles;
    uint32_t bytes_transferred;
    bool active;
    bool cart_to_rdram;
    bool error;
} N64PiDma;

typedef struct {
    uint32_t dram_address;
    uint64_t cycles_remaining;
    bool active;
    bool dram_to_pif;
} N64SiDma;

typedef struct {
    uint32_t address;
    uint32_t length;
    uint64_t cycles_remaining;
    uint64_t cycles_per_sample_numerator;
    uint32_t cycles_per_sample_denominator;
    uint32_t samples_total;
} N64AiDma;

typedef struct {
    uint8_t *rdram;
    size_t rdram_size;
    uint32_t *rdram_write_versions;
    size_t rdram_write_version_count;
    const RomImage *rom;
    uint8_t sram[N64_SRAM_SIZE];
    uint8_t eeprom[N64_EEPROM_SIZE];
    uint32_t eeprom_busy_cycles;

    uint32_t mi_mode;
    uint32_t mi_intr;
    uint32_t mi_intr_mask;

    /* RSP task entry point and deferred execution request. */
    uint32_t sp_pc;
    bool sp_task_pending;

    /* RSP local memories and memory-mapped register files. */
    uint32_t sp_mem[N64_SP_MEM_SIZE / sizeof(uint32_t)];
    uint32_t sp_regs[8];
    N64SpDma sp_dma_queue[2];
    uint8_t sp_dma_head;
    uint8_t sp_dma_count;
    uint32_t dpc_regs[8];
    uint32_t dpc_fetch_address;
    uint32_t *rdp_command_buffer;
    uint32_t *rdp_submit_buffer;
    uint32_t rdp_submit_size;
    void *rdp_backend;
    void *audio_backend;
    uint32_t rdp_queue_size;
    uint32_t rdp_queue_offset;
    uint64_t rdp_commands_processed;
    /* DP timeline uses half-CPU-cycle units: one 62.5 MHz DP command word
     * consumes 1.5 cycles of the 93.75 MHz VR4300 clock. */
    uint64_t dpc_cycles_total;
    uint64_t dpc_cycles_elapsed;
    uint64_t dpc_command_target_cycles;
    uint8_t dpc_clock_remainder;
    uint8_t dpc_command_words;
    uint8_t dpc_command_opcode;
    bool dpc_command_active;
    uint64_t dpc_sync_target_cycles[256];
    uint16_t dpc_sync_head;
    uint16_t dpc_sync_count;
    bool dpc_start_valid;
    bool dpc_end_valid;
    bool dpc_ready;
    bool dpc_start_gclk;
    uint32_t vi_regs[14];
    /* Per-field VI H_START/X_SCALE history, indexed in hardware half-line units. */
    uint32_t vi_scanline_hstart[N64_VI_SCANLINE_COUNT];
    uint32_t vi_scanline_xscale[N64_VI_SCANLINE_COUNT];
    uint32_t ai_regs[6];
    uint32_t pi_regs[13];
    N64PiDma pi_dma;
    uint32_t si_regs[8];
    N64SiDma si_dma;
    uint32_t ri_regs[8];
    bool ri_current_loaded;
    uint32_t rdram_regs[4][16];
    uint16_t rdram_device_id[4];
    uint32_t rdram_row[4];
    uint8_t rdram_present_mask;
    uint8_t rdram_enable_mask;
    uint8_t pif_ram[N64_PIF_RAM_SIZE];
    N64ControllerState controller[4];
    uint8_t joy_address[5];
    bool joy_skip[5];
    bool joy_reset[5];
    N64CicModel cic_model;
    uint8_t cic_seed;
    uint32_t cic_bootcode_crc;
    uint32_t cic_checksum1;
    uint32_t cic_checksum2;
    bool cic_checksum_checked;
    bool cic_checksum_valid;
    N64PifBootState pif_boot_state;
    bool pif_rom_lockout;
    bool pif_reset_enabled;

    /* Shared device timeline; the CPU core advances this after each block. */
    uint64_t cycles;
    uint32_t vi_cycle_accumulator;
    uint32_t vi_frame_count;
    uint32_t vi_cycles_per_line;
    uint32_t rsp_cycle_remainder;
    N64AiDma ai_dma[2];
    uint8_t ai_dma_head;
    uint8_t ai_dma_count;
} N64Machine;

#ifdef __cplusplus
extern "C" {
#endif

bool n64_machine_init(N64Machine *machine, const RomImage *rom);
void n64_machine_destroy(N64Machine *machine);
bool n64_bus_read8(N64Machine *machine, uint32_t address, uint8_t *value);
bool n64_bus_read16(N64Machine *machine, uint32_t address, uint16_t *value);
bool n64_bus_read32(N64Machine *machine, uint32_t address, uint32_t *value);
bool n64_bus_read64(N64Machine *machine, uint32_t address, uint64_t *value);
bool n64_bus_write8(N64Machine *machine, uint32_t address, uint8_t value);
bool n64_bus_write16(N64Machine *machine, uint32_t address, uint16_t value);
bool n64_bus_write32(N64Machine *machine, uint32_t address, uint32_t value);
bool n64_bus_write64(N64Machine *machine, uint32_t address, uint64_t value);
void n64_machine_raise_interrupt(N64Machine *machine, N64MiInterrupt interrupt);
void n64_machine_clear_interrupt(N64Machine *machine, N64MiInterrupt interrupt);
bool n64_machine_cpu_interrupt_pending(const N64Machine *machine);
void n64_machine_advance_cycles(N64Machine *machine, uint32_t cycles);
uint32_t n64_machine_pi_cpu_access_cycles(const N64Machine *machine,
                                            uint32_t cart_address,
                                            uint32_t length);
void n64_machine_rdp_flush(N64Machine *machine);
void n64_machine_pif_challenge(N64Machine *machine);

#ifdef __cplusplus
}
#endif
