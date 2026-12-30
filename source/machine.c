#include "machine.h"
#include "rdp_vulkan.h"
#include "audio.h"
#include "rsp.h"

#include <stdlib.h>
#include <string.h>

#define N64_RDRAM_REG_BASE 0x03f00000u
#define N64_RDRAM_REG_SIZE 0x00100000u
#define N64_SP_MEM_BASE  0x04000000u
#define N64_SP_PC_BASE   0x04080000u
#define N64_MI_BASE      0x04300000u
#define N64_VI_BASE      0x04400000u
#define N64_AI_BASE      0x04500000u
#define N64_PI_BASE      0x04600000u
#define N64_RI_BASE      0x04700000u
#define N64_SI_BASE      0x04800000u
#define N64_PIF_BASE     0x1fc007c0u
#define N64_PIF_READ_CYCLES  3000u
#define N64_PIF_WRITE_CYCLES 3200u
#define N64_MI_VERSION_ID 0x01010101u

static uint32_t physical_address(uint32_t address)
{
    if (address >= 0x80000000u && address < 0xc0000000u)
        return address & 0x1fffffffu;
    return address;
}

static bool in_range(uint32_t address, uint32_t base, uint32_t size)
{
    return address >= base && address < base + size;
}

static void mark_rdram_write(N64Machine *m, uint32_t address, size_t length)
{
    if (!m || !m->rdram_write_versions || !length || address >= m->rdram_size)
        return;
    size_t end = (size_t)address + length - 1u;
    if (end >= m->rdram_size)
        end = m->rdram_size - 1u;
    size_t first = address / N64_RDRAM_RESERVATION_GRANULE;
    size_t last = end / N64_RDRAM_RESERVATION_GRANULE;
    for (size_t i = first; i <= last && i < m->rdram_write_version_count; i++) {
        if (++m->rdram_write_versions[i] == 0)
            m->rdram_write_versions[i] = 1;
    }
}

static uint32_t load_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void store_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static uint8_t sp_mem_read8(const N64Machine *m, uint32_t offset)
{
    const uint8_t *bytes = (const uint8_t *)m->sp_mem;
    return bytes[offset ^ 3u];
}

static void sp_mem_write8(N64Machine *m, uint32_t offset, uint8_t value)
{
    uint8_t *bytes = (uint8_t *)m->sp_mem;
    bytes[offset ^ 3u] = value;
}



#define N64_RDP_QUEUE_CAPACITY 0x8000u
#define N64_RDP_SUBMIT_CAPACITY 0x10000u

static void rdp_submit_flush(N64Machine *m)
{
    if (!m || !m->rdp_submit_size)
        return;
    if (m->rdp_backend)
        n64_rdp_vulkan_enqueue(m->rdp_backend, m->rdp_submit_size,
                               m->rdp_submit_buffer);
    m->rdp_submit_size = 0;
}

static void rdp_submit_command(N64Machine *m, uint32_t words)
{
    if (!m || !m->rdp_backend || !words)
        return;
    uint32_t count = words * 2u;
    if (count > N64_RDP_SUBMIT_CAPACITY)
        return;
    if (m->rdp_submit_size + count > N64_RDP_SUBMIT_CAPACITY)
        rdp_submit_flush(m);

    uint32_t source = m->rdp_queue_offset * 2u;
    for (uint32_t i = 0; i < count; i++)
        m->rdp_submit_buffer[m->rdp_submit_size + i] =
            m->rdp_command_buffer[(source + i) %
                                  (N64_RDP_QUEUE_CAPACITY * 2u)];
    m->rdp_submit_size += count;
    if (m->rdp_submit_size == N64_RDP_SUBMIT_CAPACITY)
        rdp_submit_flush(m);
}

static const uint8_t rdp_command_length[64] = {
    1,1,1,1,1,1,1,1,4,6,12,14,12,14,20,22,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,2,2,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1
};

static bool dpc_fetch_pair(N64Machine *m, uint32_t address,
                            uint32_t *first, uint32_t *second)
{
    if (!m || !first || !second)
        return false;
    if (m->dpc_regs[3] & 1u) {
        /* XBUS display-list reads address the complete 8 KiB SP memory
         * window. Bit 12 selects IMEM; masking to 4 KiB silently redirected
         * every IMEM-resident display list into DMEM. */
        uint32_t local = address & 0x1ff8u;
        *first = m->sp_mem[local >> 2];
        *second = m->sp_mem[((local + 4u) & 0x1ffcu) >> 2];
    } else {
        uint32_t mask = (uint32_t)(m->rdram_size - 1u);
        *first = load_be32(m->rdram + (address & mask));
        *second = load_be32(m->rdram + ((address + 4u) & mask));
    }
    return true;
}

void n64_machine_rdp_flush(N64Machine *m)
{
    if (!m || !m->rdp_command_buffer || (m->dpc_regs[3] & 0x06u))
        return;
    if (m->dpc_fetch_address < (m->dpc_regs[1] & ~7u))
        m->dpc_end_valid = true;
    m->dpc_start_gclk = m->rdp_queue_size || m->dpc_end_valid ||
                        m->dpc_command_active;
    m->dpc_regs[5] = (m->rdp_queue_size || m->dpc_command_active) ? 1u : 0u;
    m->dpc_ready = m->rdp_queue_size < N64_RDP_QUEUE_CAPACITY;
}

static bool rdram_copy_from_cart(N64Machine *m, uint32_t dram, uint32_t cart,
                                 size_t length)
{
    if (!m || dram > m->rdram_size || length > m->rdram_size - dram) return false;
    if (cart >= N64_SRAM_BASE && cart < N64_SRAM_BASE + N64_SRAM_SIZE) {
        size_t offset = (size_t)(cart - N64_SRAM_BASE);
        if (length > N64_SRAM_SIZE - offset) return false;
        memcpy(m->rdram + dram, m->sram + offset, length);
    } else {
        if (!m->rom || cart < N64_CART_ROM_BASE) return false;
        size_t offset = (size_t)(cart - N64_CART_ROM_BASE);
        if (offset > m->rom->size || length > m->rom->size - offset) return false;
        memcpy(m->rdram + dram, m->rom->data + offset, length);
    }
    mark_rdram_write(m, dram, length);
    return true;
}

static bool rdram_copy_to_cart(N64Machine *m, uint32_t dram, uint32_t cart,
                               size_t length)
{
    if (!m || dram > m->rdram_size || length > m->rdram_size - dram || cart < N64_SRAM_BASE || cart >= N64_SRAM_BASE + N64_SRAM_SIZE) return false;
    size_t offset = (size_t)(cart - N64_SRAM_BASE);
    if (length > N64_SRAM_SIZE - offset) return false;
    memcpy(m->sram + offset, m->rdram + dram, length);
    return true;
}

static void sp_dma_update_status(N64Machine *m)
{
    /* The RSP reads DMA_FULL and DMA_BUSY through its COP0 bank, which
     * aliases the SP register file directly rather than going through the
     * CPU MMIO read path. Keep those read-only registers coherent there too. */
    m->sp_regs[5] = m->sp_dma_count == 2u ? 1u : 0u;
    m->sp_regs[6] = m->sp_dma_count != 0u ? 1u : 0u;
    m->sp_regs[4] = (m->sp_regs[4] & ~0x0cu) |
                    (m->sp_dma_count ? 0x04u : 0u) |
                    (m->sp_dma_count == 2u ? 0x08u : 0u);
}

static void sp_dma_transfer_block(N64Machine *m, N64SpDma *dma)
{
    uint32_t blocks_per_row = dma->length / 8u;
    uint32_t row = dma->blocks_transferred / blocks_per_row;
    uint32_t column = dma->blocks_transferred % blocks_per_row;
    uint32_t mem = (dma->sp_address & 0x1000u) |
                   ((dma->sp_address + dma->blocks_transferred * 8u) & 0x0ff8u);
    uint32_t dram = (dma->dram_address + row * (dma->length + dma->skip) +
                     column * 8u) & 0x00fffff8u;
    uint32_t rdram_mask = (uint32_t)(m->rdram_size - 1u);
    uint32_t bank_base = mem & 0x1000u;
    uint32_t row_dram = dram & rdram_mask;

    /* SP DMA transfers one aligned 64-bit beat. Keep the transfer in two
     * native word operations instead of eight byte-swizzled accesses; the
     * word representation of sp_mem is already big-endian logical order. */
    uint32_t local0 = bank_base | (mem & 0x0ffcu);
    uint32_t local1 = bank_base | ((mem + 4u) & 0x0ffcu);
    uint32_t main0 = row_dram;
    uint32_t main1 = (row_dram + 4u) & rdram_mask;
    if (dma->dram_to_sp) {
        m->sp_mem[local0 >> 2] = load_be32(m->rdram + main0);
        m->sp_mem[local1 >> 2] = load_be32(m->rdram + main1);
    } else {
        store_be32(m->rdram + main0, m->sp_mem[local0 >> 2]);
        store_be32(m->rdram + main1, m->sp_mem[local1 >> 2]);
        mark_rdram_write(m, row_dram, 8u);
    }

    dma->blocks_transferred++;
    uint32_t blocks_per_row_total = blocks_per_row * dma->count;
    uint32_t completed_rows = dma->blocks_transferred / blocks_per_row;
    uint32_t completed_columns = dma->blocks_transferred % blocks_per_row;
    m->sp_regs[0] = (dma->sp_address & 0x1000u) |
                    ((dma->sp_address + dma->blocks_transferred * 8u) & 0x0ff8u);
    if (completed_columns == 0u && dma->blocks_transferred < blocks_per_row_total)
        m->sp_regs[1] = (dma->dram_address +
                         completed_rows * (dma->length + dma->skip)) & 0x00fffff8u;
    else
        m->sp_regs[1] = (dma->dram_address +
                         completed_rows * (dma->length + dma->skip) +
                         completed_columns * 8u) & 0x00fffff8u;
}

static bool sp_dma(N64Machine *m, bool dram_to_sp, uint32_t length_reg)
{
    if (m->sp_dma_count >= 2u)
        return false;
    N64SpDma *dma = &m->sp_dma_queue[(m->sp_dma_head + m->sp_dma_count) & 1u];
    memset(dma, 0, sizeof(*dma));
    dma->sp_address = m->sp_regs[0] & 0x1ff8u;
    dma->dram_address = m->sp_regs[1] & 0x00fffff8u;
    dma->length = ((length_reg & 0x0fffu) + 1u + 7u) & ~7u;
    dma->count = ((length_reg >> 12) & 0xffu) + 1u;
    dma->skip = (length_reg >> 20) & 0x0fffu;
    dma->dram_to_sp = dram_to_sp;
    dma->cycles_remaining = ((uint64_t)dma->length * dma->count / 8u) * 2u;
    if (!dma->cycles_remaining) dma->cycles_remaining = 2u;
    m->sp_dma_count++;
    sp_dma_update_status(m);
    return true;
}

static bool sp_dma_submit_cpu(N64Machine *m, bool dram_to_sp, uint32_t length_reg)
{
    /* CPU writes to RD_LEN/WR_LEN are bus-stalling operations when both
     * hardware DMA queue entries are occupied. The RSP has its own
     * instruction-level stall path; this handles CPU-originated DMA writes. */
    while (m->sp_dma_count >= 2u)
        n64_machine_advance_cycles(m, 2u);
    return sp_dma(m, dram_to_sp, length_reg);
}

static void sp_dma_advance(N64Machine *m, uint32_t cycles)
{
    if (!m || !m->sp_dma_count || !cycles)
        return;

    /*
     * The two SP DMA descriptors form a FIFO. A scheduler slice can span
     * the completion of the head descriptor and part of the following one;
     * carrying the unused cycles forward is necessary for back-to-back
     * libdragon RSP uploads and avoids inserting an artificial idle gap.
     */
    while (cycles && m->sp_dma_count) {
        N64SpDma *dma = &m->sp_dma_queue[m->sp_dma_head];
        uint32_t elapsed = cycles;
        if ((uint64_t)elapsed > dma->cycles_remaining)
            elapsed = (uint32_t)dma->cycles_remaining;

        dma->cycles_remaining -= elapsed;
        cycles -= elapsed;

        /*
         * A scheduler slice can cover thousands of RCP clocks. Keep the
         * half-beat phase separate from the wide elapsed count: narrowing
         * elapsed to uint8_t silently discarded most DMA beats on ordinary
         * scanline-sized slices, leaving DMAs permanently short of data.
         */
        uint64_t beat_units = (uint64_t)dma->cycle_phase + elapsed;
        uint64_t available_blocks = beat_units / 2u;
        uint32_t total_blocks = (dma->length / 8u) * dma->count;
        uint32_t remaining_blocks = total_blocks - dma->blocks_transferred;
        uint32_t transfer_blocks = available_blocks < remaining_blocks ?
                                   (uint32_t)available_blocks :
                                   remaining_blocks;
        for (uint32_t block = 0; block < transfer_blocks; block++)
            sp_dma_transfer_block(m, dma);
        dma->cycle_phase = (uint8_t)(beat_units & 1u);

        if (dma->cycles_remaining)
            break;

        m->sp_regs[0] = (dma->sp_address & 0x1000u) |
                        ((dma->sp_address + dma->length * dma->count) & 0x0ff8u);
        m->sp_regs[1] = (dma->dram_address +
                         dma->count * (dma->length + dma->skip)) & 0x00fffff8u;
        m->sp_regs[dma->dram_to_sp ? 2u : 3u] = 0x0ff8u;
        memset(dma, 0, sizeof(*dma));
        m->sp_dma_head = (uint8_t)((m->sp_dma_head + 1u) & 1u);
        m->sp_dma_count--;
        sp_dma_update_status(m);
    }
}

static void pif_parse_joybus(N64Machine *m)
{
    if (!(m->pif_ram[63] & 0x01u))
        return;

    memset(m->joy_address, 0, sizeof(m->joy_address));
    for (unsigned i = 0; i < 5u; i++) {
        m->joy_skip[i] = true;
        m->joy_reset[i] = false;
    }

    unsigned offset = 0;
    unsigned channel = 0;
    while (channel < 5u && offset < 63u) {
        uint8_t send = m->pif_ram[offset++];
        if (send == 0xfeu)
            break;
        if (send == 0xffu)
            continue;
        if (send == 0x00u) {
            channel++;
            continue;
        }
        if (send == 0xfdu) {
            m->joy_skip[channel] = false;
            m->joy_reset[channel] = true;
            channel++;
            continue;
        }

        unsigned packet = offset - 1u;
        if (offset >= 63u)
            break;
        uint8_t recv = m->pif_ram[offset++];
        unsigned send_len = send & 0x3fu;
        unsigned recv_len = recv & 0x3fu;
        if (offset + send_len + recv_len > 63u)
            break;

        m->joy_address[channel] = (uint8_t)packet;
        m->joy_skip[channel] = false;
        offset += send_len + recv_len;
        channel++;
    }
    m->pif_ram[63] &= (uint8_t)~0x01u;
}


static uint8_t joybus_accessory_data_crc(const uint8_t *data)
{
    uint8_t crc = 0;
    for (unsigned i = 0; i < 32u; i++) {
        uint8_t value = data[i];
        for (unsigned bit = 0; bit < 8u; bit++) {
            bool feedback = ((crc ^ value) & 0x80u) != 0;
            crc <<= 1;
            if (feedback)
                crc ^= 0x85u;
            value <<= 1;
        }
    }
    return crc;
}

static uint8_t joybus_accessory_address_crc(uint16_t address)
{
    uint8_t crc = 0;
    for (int bit = 15; bit >= 5; bit--) {
        bool feedback = (((address >> bit) & 1u) ^ ((crc >> 4) & 1u)) != 0;
        crc = (uint8_t)((crc << 1) & 0x1fu);
        if (feedback)
            crc ^= 0x15u;
    }
    return crc;
}
static void pif_run_joybus(N64Machine *m)
{
    for (int channel = 4; channel >= 0; channel--) {
        if (m->joy_reset[channel] || m->joy_skip[channel])
            continue;

        unsigned offset = m->joy_address[channel];
        uint8_t send = m->pif_ram[offset++];
        if (send & 0x80u)
            continue;
        if (send & 0x40u)
            continue;

        unsigned recv_header = offset;
        uint8_t recv = m->pif_ram[offset] & 0x3fu;
        m->pif_ram[offset++] = recv;
        unsigned send_len = send & 0x3fu;
        unsigned recv_len = recv;
        if (offset + send_len + recv_len > 63u) {
            m->pif_ram[recv_header] = (uint8_t)(0x80u | recv);
            continue;
        }

        uint8_t command = send_len ? m->pif_ram[offset] : 0xffu;
        unsigned input = offset;
        unsigned output = input + send_len;
        bool valid = false;
        if (channel < 4 && send_len >= 1u) {
            N64ControllerState *pad = &m->controller[channel];
            if (pad->connected && (command == 0x00u || command == 0xffu) && recv_len >= 3u) {
                m->pif_ram[output + 0u] = 0x05u;
                m->pif_ram[output + 1u] = 0x00u;
                m->pif_ram[output + 2u] = (uint8_t)(0x01u | (pad->pak_address_error ? 0x04u : 0u));
                pad->pak_address_error = false;
                if (command == 0xffu) {
                    pad->center_x = pad->stick_x;
                    pad->center_y = pad->stick_y;
                }
                valid = true;
            } else if (pad->connected && command == 0x01u && recv_len >= 4u) {
                m->pif_ram[output + 0u] = (uint8_t)(pad->buttons >> 8);
                m->pif_ram[output + 1u] = (uint8_t)pad->buttons;
                int stick_x = (int)pad->stick_x - (int)pad->center_x;
                int stick_y = (int)pad->stick_y - (int)pad->center_y;
                if (stick_x < -128) stick_x = -128;
                if (stick_x > 127) stick_x = 127;
                if (stick_y < -128) stick_y = -128;
                if (stick_y > 127) stick_y = 127;
                m->pif_ram[output + 2u] = (uint8_t)(int8_t)stick_x;
                m->pif_ram[output + 3u] = (uint8_t)(int8_t)stick_y;
                valid = true;
            } else if (pad->connected && command == 0x02u &&
                       send_len >= 3u && recv_len >= 33u) {
                uint16_t address = (uint16_t)((m->pif_ram[input + 1u] << 8) |
                                               m->pif_ram[input + 2u]);
                uint16_t block = address & 0xffe0u;
                bool address_valid = (address & 0x1fu) ==
                                     joybus_accessory_address_crc(block);
                uint8_t *data = m->pif_ram + output;
                memset(data, 0, 32u);
                if (address_valid && block == 0x8000u)
                    memset(data, 0x80, 32u);
                if (address_valid)
                    data[32] = joybus_accessory_data_crc(data);
                else {
                    data[32] = 0xffu;
                    pad->pak_address_error = true;
                }
                valid = true;
            } else if (pad->connected && command == 0x03u &&
                       send_len >= 35u && recv_len >= 1u) {
                uint16_t address = (uint16_t)((m->pif_ram[input + 1u] << 8) |
                                               m->pif_ram[input + 2u]);
                uint16_t block = address & 0xffe0u;
                bool address_valid = (address & 0x1fu) ==
                                     joybus_accessory_address_crc(block);
                const uint8_t *data = m->pif_ram + input + 3u;
                if (address_valid && block == 0xc000u)
                    pad->rumble_active = (data[0] & 1u) != 0;
                m->pif_ram[output] = joybus_accessory_data_crc(data);
                if (!address_valid) {
                    m->pif_ram[output] ^= 0xffu;
                    pad->pak_address_error = true;
                }
                valid = true;
            }
        } else if (channel == 4 && send_len >= 1u) {
            /* Cartridge EEPROM is Joybus channel 4, independent of the
             * four controller ports. Model a 16-Kbit device (256 blocks). */
            if ((command == 0x00u || command == 0xffu) && recv_len >= 3u) {
                m->pif_ram[output + 0u] = 0x00u;
                m->pif_ram[output + 1u] = 0xc0u;
                m->pif_ram[output + 2u] = m->eeprom_busy_cycles ? 0x80u : 0x00u;
                valid = true;
            } else if (command == 0x04u && send_len >= 2u && recv_len >= 8u) {
                unsigned address = (unsigned)m->pif_ram[input + 1u] * 8u;
                if (m->eeprom_busy_cycles)
                    memset(m->pif_ram + output, 0xff, 8u);
                else
                    memcpy(m->pif_ram + output, m->eeprom + address, 8u);
                valid = true;
            } else if (command == 0x05u && send_len >= 10u && recv_len >= 1u) {
                m->pif_ram[output] = m->eeprom_busy_cycles ? 0x80u : 0x00u;
                if (!m->eeprom_busy_cycles) {
                    unsigned address = (unsigned)m->pif_ram[input + 1u] * 8u;
                    memcpy(m->eeprom + address, m->pif_ram + input + 2u, 8u);
                    m->eeprom_busy_cycles = N64_EEPROM_WRITE_CYCLES;
                }
                valid = true;
            }
        }

        if (!valid)
            m->pif_ram[recv_header] = (uint8_t)(0x80u | recv);
    }
}
void n64_machine_pif_challenge(N64Machine *m)
{
    if(!m || !(m->pif_ram[63]&0x02u)) return;
    uint8_t n[30];
    for(unsigned i=0;i<15;i++) {
        n[i*2]=(uint8_t)(m->pif_ram[0x30u+i]>>4);
        n[i*2+1]=(uint8_t)(m->pif_ram[0x30u+i]&0x0fu);
    }
    if(m->cic_model==N64_CIC_6105) {
        static const uint8_t lut[32]={
            0x4,0x7,0xa,0x7,0xe,0x5,0xe,0x1,
            0xc,0xf,0x8,0xf,0x6,0x3,0x6,0x9,
            0x4,0x1,0xa,0x7,0xe,0x5,0xe,0x1,
            0xc,0x9,0x8,0x5,0x6,0x3,0xc,0x9
        };
        uint8_t key=0x0b,sel=0;
        for(unsigned i=0;i<28u;i++) {
            uint8_t data=(uint8_t)((key+5u*n[i])&0x0fu);
            n[i]=data;
            key=lut[((unsigned)sel<<4)|data];
            uint8_t mod=(uint8_t)(data>>3),mag=(uint8_t)(data&7u);
            if(mod) mag=(uint8_t)(~mag)&7u;
            if(mag%3u!=1u) mod^=1u;
            if(sel) {
                if(data==1u||data==9u) mod=1;
                if(data==0xbu||data==0xeu) mod=0;
            }
            sel=mod;
        }
    } else {
        for(unsigned i=0;i<30;i++) n[i]=(uint8_t)(~n[i])&0x0fu;
    }
    if(m->cic_model==N64_CIC_6105) {
        for(unsigned i=0;i<14u;i++)
            m->pif_ram[0x30u+i]=(uint8_t)((n[i*2]<<4)|n[i*2+1]);
        m->pif_ram[0x3eu]=0;
        m->pif_ram[0x2eu]=0;
        m->pif_ram[0x2fu]=0;
    } else {
        for(unsigned i=0;i<15u;i++)
            m->pif_ram[0x30u+i]=(uint8_t)((n[i*2]<<4)|n[i*2+1]);
    }
    m->pif_ram[63]&=(uint8_t)~0x02u;
}

static void si_complete_dma(N64Machine *m, bool dram_to_pif)
{
    uint32_t dram = m->si_dma.dram_address;
    if (dram <= m->rdram_size && 64u <= m->rdram_size - dram) {
        if (dram_to_pif) {
            memcpy(m->pif_ram, m->rdram + dram, N64_PIF_RAM_SIZE);
            pif_parse_joybus(m);
        } else {
            if (m->pif_ram[63] & 0x02u)
                n64_machine_pif_challenge(m);
            else
                pif_run_joybus(m);
            memcpy(m->rdram + dram, m->pif_ram, N64_PIF_RAM_SIZE);
            mark_rdram_write(m, dram, N64_PIF_RAM_SIZE);
        }
        n64_machine_raise_interrupt(m, N64_MI_INTR_SI);
    }
    m->si_regs[6] &= ~0x03u; /* Clear DMA_BUSY and RD_BUSY. */
    m->si_regs[6] |= 0x1000u; /* SI interrupt latch. */
    m->si_dma.active = false;
    m->si_dma.cycles_remaining = 0;
}

static void si_begin_dma(N64Machine *m, bool dram_to_pif)
{
    if (m->si_dma.active) {
        m->si_regs[6] |= 0x08u; /* DMA_ERROR while SI is occupied. */
        return;
    }
    m->si_dma.dram_address = m->si_regs[0] & 0x00fffff8u;
    m->si_dma.dram_to_pif = dram_to_pif;
    m->si_dma.cycles_remaining = 0x900u;
    m->si_dma.active = true;
    m->si_regs[6] &= ~(0x1000u | 0x08u);
    m->si_regs[6] |= 0x01u; /* DMA_BUSY. */
    n64_machine_clear_interrupt(m, N64_MI_INTR_SI);
}

static uint32_t ai_clock_hz(const N64Machine *m)
{
    if (m && m->rom) {
        uint8_t country = m->rom->country_code;
        if (country == 'D' || country == 'F' || country == 'I' ||
            country == 'P' || country == 'S' || country == 'H' ||
            country == 'L' || country == 'M' || country == 'N' ||
            country == 'R' || country == 'C')
            return 49656530u;
        if (country == 'B')
            return 48628316u;
    }
    return 48681812u;
}

static void ai_begin_head(N64Machine *m)
{
    if (!m->ai_dma_count)
        return;
    N64AiDma *dma = &m->ai_dma[m->ai_dma_head];
    dma->samples_total = (dma->length + 3u) / 4u;
    dma->cycles_per_sample_numerator =
        93750000ull * ((uint64_t)m->ai_regs[4] + 1u);
    dma->cycles_per_sample_denominator = ai_clock_hz(m);
    uint64_t total = (uint64_t)dma->samples_total *
                     dma->cycles_per_sample_numerator;
    dma->cycles_remaining = (total + dma->cycles_per_sample_denominator - 1u) /
                            dma->cycles_per_sample_denominator;
    if (!dma->cycles_remaining)
        dma->cycles_remaining = 1;
    m->ai_regs[0] = dma->address;
    m->ai_regs[1] = dma->length;

    /* Queue PCM at DMA start so playback runs alongside emulated DMA time. */
    if (m->audio_backend && m->rdram && m->rom && dma->length)
        n64_audio_submit_dma(m->audio_backend, m->rdram, m->rdram_size,
                             dma->address, dma->length, m->ai_regs[4],
                             m->rom->country_code);
}

static bool ai_enqueue(N64Machine *m, uint32_t length)
{
    if (m->ai_dma_count >= 2)
        return false;
    unsigned tail = (m->ai_dma_head + m->ai_dma_count) & 1u;
    m->ai_dma[tail].address = m->ai_regs[0] & 0x00fffff8u;
    m->ai_dma[tail].length = length & 0x0003fff8u;
    m->ai_dma[tail].cycles_remaining = 0;
    bool start_now = m->ai_dma_count == 0;
    m->ai_dma_count++;
    if (start_now)
        ai_begin_head(m);
    return true;
}

static void ai_complete_head(N64Machine *m)
{
    if (!m->ai_dma_count)
        return;
    m->ai_dma_head = (uint8_t)((m->ai_dma_head + 1u) & 1u);
    m->ai_dma_count--;
    n64_machine_raise_interrupt(m, N64_MI_INTR_AI);
    if (m->ai_dma_count)
        ai_begin_head(m);
    else
        m->ai_regs[1] = 0;
}

static uint64_t pi_dma_duration(const N64Machine *m, uint32_t dram,
                                   uint32_t cart, uint32_t length)
{
    unsigned base = cart >= N64_CART_ROM_BASE ? 5u : 9u;
    uint32_t latency = m->pi_regs[base] & 0xffu;
    uint32_t pulse = m->pi_regs[base + 1u] & 0xffu;
    uint32_t page_size = m->pi_regs[base + 2u] & 0x0fu;
    uint32_t release = m->pi_regs[base + 3u] & 0x3fu;
    uint32_t page_bytes = 1u << (page_size + 2u);
    uint64_t first_offset = dram & (page_bytes - 1u);
    uint64_t pages = (first_offset + length + page_bytes - 1u) / page_bytes;
    uint64_t halfwords = ((uint64_t)length + 1u) / 2u;
    uint64_t cycles = halfwords * ((uint64_t)latency + pulse + 2u) +
                      pages * ((uint64_t)release + 1u);
    return cycles ? cycles : 1u;
}

uint32_t n64_machine_pi_cpu_access_cycles(const N64Machine *machine, uint32_t cart_address, uint32_t length)
{
    if (!machine || !length) return 0u;
    bool sram = cart_address >= N64_SRAM_BASE && cart_address < N64_SRAM_BASE + N64_SRAM_SIZE && length <= N64_SRAM_BASE + N64_SRAM_SIZE - cart_address;
    bool rom = cart_address >= N64_CART_ROM_BASE && machine->rom && cart_address - N64_CART_ROM_BASE <= machine->rom->size && length <= machine->rom->size - (cart_address - N64_CART_ROM_BASE);
    if (!sram && !rom) return 0u;
    return (uint32_t)pi_dma_duration(machine, cart_address, cart_address, length);
}

static bool pi_begin_dma(N64Machine *m, bool cart_to_rdram, uint32_t length_reg)
{
    if (m->pi_dma.active) {
        m->pi_regs[4] |= 0x04u; /* DMA error while the PI is occupied. */
        return false;
    }

    N64PiDma *dma = &m->pi_dma;
    dma->dram_address = m->pi_regs[0] & 0x00fffff8u;
    dma->cart_address = m->pi_regs[1] & 0xfffffffeu;
    dma->length = (length_reg & 0x00ffffffu) + 1u;
    dma->cart_to_rdram = cart_to_rdram;
    dma->error = false;
    dma->cycles_remaining = pi_dma_duration(
        m, dma->dram_address, dma->cart_address, dma->length);
    dma->total_cycles = dma->cycles_remaining;
    dma->bytes_transferred = 0;
    dma->active = true;
    m->pi_regs[4] &= ~(0x0cu);
    m->pi_regs[4] |= 0x01u; /* DMA_BUSY */
    return true;
}

static void pi_complete_dma(N64Machine *m)
{
    N64PiDma *dma = &m->pi_dma;
    if (!dma->active)
        return;

    bool ok = !dma->error && dma->bytes_transferred == dma->length;
    if (!ok) {
        m->pi_regs[4] |= 0x04u; /* PI_ERROR */
    } else {
        m->pi_regs[0] = (dma->dram_address + dma->length) & 0x00ffffffu;
        m->pi_regs[1] = dma->cart_address + dma->length;
        m->pi_regs[4] |= 0x08u; /* PI interrupt latch */
        n64_machine_raise_interrupt(m, N64_MI_INTR_PI);
    }
    dma->active = false;
    dma->cycles_remaining = 0;
    m->pi_regs[4] &= ~0x03u; /* DMA_BUSY and IO_BUSY */
}

static uint32_t pi_dma_completed_bytes(const N64Machine *m,
                                       const N64PiDma *dma,
                                       uint64_t elapsed)
{
    if (!m || !dma || !elapsed || !dma->length)
        return 0u;

    unsigned base = dma->cart_address >= N64_CART_ROM_BASE ? 5u : 9u;
    uint32_t latency = m->pi_regs[base] & 0xffu;
    uint32_t pulse = m->pi_regs[base + 1u] & 0xffu;
    uint32_t page_size = m->pi_regs[base + 2u] & 0x0fu;
    uint32_t release = m->pi_regs[base + 3u] & 0x3fu;
    uint32_t page_bytes = 1u << (page_size + 2u);
    uint32_t halfword_cycles = latency + pulse + 2u;
    uint32_t release_cycles = release + 1u;
    uint32_t transferred = 0u;

    /* PI transactions are page-oriented. Each page pays its release/setup
     * interval, then each 16-bit cartridge beat pays latency and pulse time.
     * Only completed beats become visible in RDRAM; this also preserves the
     * partially completed DMA state when another RCP device runs mid-page. */
    while (transferred < dma->length) {
        uint32_t dram = dma->dram_address + transferred;
        uint32_t page_remaining = page_bytes - (dram & (page_bytes - 1u));
        uint32_t page_length = dma->length - transferred;
        if (page_length > page_remaining)
            page_length = page_remaining;

        if (elapsed < release_cycles)
            break;
        elapsed -= release_cycles;

        uint32_t page_done = 0u;
        while (page_done < page_length) {
            if (elapsed < halfword_cycles)
                return transferred + page_done;
            elapsed -= halfword_cycles;
            uint32_t beat = page_length - page_done;
            if (beat > 2u)
                beat = 2u;
            page_done += beat;
        }
        transferred += page_length;
    }
    return transferred;
}

static void pi_dma_advance(N64Machine *m, uint32_t cycles)
{
    N64PiDma *dma = &m->pi_dma;
    if (!dma->active || !cycles || dma->error)
        return;

    uint64_t elapsed = dma->total_cycles - dma->cycles_remaining;
    elapsed += cycles;
    if (elapsed > dma->total_cycles)
        elapsed = dma->total_cycles;

    uint32_t target = pi_dma_completed_bytes(m, dma, elapsed);
    if (target > dma->bytes_transferred) {
        uint32_t amount = target - dma->bytes_transferred;
        uint32_t dram = dma->dram_address + dma->bytes_transferred;
        uint32_t cart = dma->cart_address + dma->bytes_transferred;
        bool copied = dma->cart_to_rdram ? rdram_copy_from_cart(m, dram, cart, amount) : rdram_copy_to_cart(m, dram, cart, amount);
        if (!copied) {
            dma->error = true;
            return;
        }
        dma->bytes_transferred = target;
    }
}
static bool ri_active(const N64Machine *m)
{
    return m->ri_current_loaded && m->ri_regs[3] == 0x14u;
}

static uint16_t rdram_decode_device_id(uint32_t value)
{
    return (uint16_t)((value >> 26 & 0x3fu) |
        ((value >> 23 & 1u) << 6) |
        ((value >> 8 & 0xffu) << 7) |
        ((value >> 7 & 1u) << 15));
}

static int rdram_select_chip(const N64Machine *m, uint32_t select)
{
    int disabled_match=-1;
    for(unsigned i=0;i<4;i++) {
        if(!(m->rdram_present_mask&(1u<<i))) continue;
        bool match=(m->rdram_device_id[i]&~1u)==(select&~1u);
        if(!match) continue;
        if(m->rdram_enable_mask&(1u<<i)) return (int)i;
        if(disabled_match<0) disabled_match=(int)i;
    }
    return disabled_match;
}

static bool rdram_register_read(const N64Machine *m,uint32_t address,uint32_t *value)
{
    uint32_t offset=address-N64_RDRAM_REG_BASE;
    bool broadcast=((address>>19)&1u)!=0;
    uint32_t select=(address>>10)&0x1ffu;
    uint32_t reg_offset=offset&0x3ffu;
    if(broadcast||!ri_active(m)){*value=0;return true;}
    int chip=rdram_select_chip(m,select);
    if(chip<0){*value=0;return true;}
    if(reg_offset>=0x200u){*value=m->rdram_row[chip];return true;}
    unsigned index=(reg_offset>>2)&15u;
    if(!(m->rdram_enable_mask&(1u<<chip))){*value=0;return true;}
    if(index==2) *value=m->rdram_regs[chip][2]|0x03030203u;
    else *value=m->rdram_regs[chip][index];
    return true;
}

static void rdram_write_chip_register(N64Machine *m,unsigned chip,unsigned index,uint32_t value)
{
    if(index==0||index>=10||!(m->rdram_present_mask&(1u<<chip))) return;
    if(index==1) {
        m->rdram_regs[chip][1]=value;
        m->rdram_device_id[chip]=rdram_decode_device_id(value);
    } else if(index==3) {
        m->rdram_regs[chip][3]=value;
        if(value&(1u<<25)) m->rdram_enable_mask|=(uint8_t)(1u<<chip);
        else m->rdram_enable_mask&=(uint8_t)~(1u<<chip);
    } else if(index==2) {
        m->rdram_regs[chip][2]=value&0x38381838u;
    } else {
        m->rdram_regs[chip][index]=value;
    }
}

static bool rdram_register_write(N64Machine *m,uint32_t address,uint32_t value)
{
    uint32_t offset=address-N64_RDRAM_REG_BASE;
    bool broadcast=((address>>19)&1u)!=0;
    uint32_t select=(address>>10)&0x1ffu;
    uint32_t reg_offset=offset&0x3ffu;
    if(!ri_active(m)) return true;
    if(reg_offset>=0x200u) {
        if(broadcast) {
            for(unsigned i=0;i<4;i++) if(m->rdram_present_mask&(1u<<i)) m->rdram_row[i]=value;
        } else {
            int chip=rdram_select_chip(m,select);
            if(chip>=0) m->rdram_row[chip]=value;
        }
        return true;
    }
    unsigned index=(reg_offset>>2)&15u;
    if(broadcast) {
        for(unsigned i=0;i<4;i++) rdram_write_chip_register(m,i,index,value);
    } else {
        int chip=rdram_select_chip(m,select);
        if(chip>=0) rdram_write_chip_register(m,(unsigned)chip,index,value);
    }
    return true;
}

static bool read_register(N64Machine *m, uint32_t address, uint32_t *value)
{
    if (address == N64_SP_PC_BASE) { *value = m->sp_pc & 0x0ffcu; return true; }
    if (in_range(address,N64_RDRAM_REG_BASE,N64_RDRAM_REG_SIZE)) return rdram_register_read(m,address,value);
    if (in_range(address, N64_MI_BASE, 0x10u)) {
        switch (address & 0x0fu) {
        case 0x00: *value = m->mi_mode; return true;
        case 0x04: *value = N64_MI_VERSION_ID; return true;
        case 0x08: *value = m->mi_intr; return true;
        case 0x0c: *value = m->mi_intr_mask; return true;
        }
    }

    if (in_range(address, N64_SP_REG_BASE, 0x20u)) {
        unsigned index = (address - N64_SP_REG_BASE) >> 2;
        if (index == 5) { *value = (m->sp_dma_count == 2u) ? 1u : 0u; return true; }
        if (index == 6) { *value = m->sp_dma_count ? 1u : 0u; return true; }
        if (index == 4u) {
            uint32_t status = m->sp_regs[4] & ~(0x0cu);
            if (m->sp_dma_count) status |= 0x04u;
            if (m->sp_dma_count == 2u) status |= 0x08u;
            *value = status;
            return true;
        }
        *value = m->sp_regs[index];
        if (index == 7u) m->sp_regs[7] = 1u; /* Read-to-set semaphore. */
        return true;
    }
    if (in_range(address, N64_DPC_BASE, 0x20u)) {
        unsigned index = (address - N64_DPC_BASE) >> 2;
        if (index == 3u) {
            *value = (m->dpc_regs[3] & 0x07u) |
                     (m->dpc_start_gclk ? 0x08u : 0u) |
                     (m->dpc_regs[7] ? 0x10u : 0u) |
                     (m->dpc_regs[6] ? 0x20u : 0u) |
                     (m->dpc_regs[5] ? 0x40u : 0u) |
                     (m->dpc_ready ? 0x80u : 0u) |
                     ((m->rdp_queue_size || m->dpc_end_valid ||
                       m->dpc_command_active) ? 0x100u : 0u) |
                     (m->dpc_end_valid ? 0x200u : 0u) |
                     (m->dpc_start_valid ? 0x400u : 0u);
        } else {
            *value = m->dpc_regs[index];
        }
        return true;
    }
    if (in_range(address, N64_VI_BASE, 0x38u)) {
        *value = m->vi_regs[(address - N64_VI_BASE) >> 2];
        return true;
    }
    if (in_range(address, N64_AI_BASE, 0x18u)) {
        unsigned index = (address - N64_AI_BASE) >> 2;
        if (index == 3)
            *value = (m->ai_dma_count ? 1u : 0u) |
                     (m->ai_dma_count >= 2 ? 2u : 0u);
        else
            *value = m->ai_regs[index];
        return true;
    }
    if (in_range(address, N64_PI_BASE, 0x34u)) {
        *value = m->pi_regs[(address - N64_PI_BASE) >> 2];
        return true;
    }
    if (in_range(address, N64_RI_BASE, 0x20u)) {
        unsigned index=(address-N64_RI_BASE)>>2;
        if(index==2) {
            *value=(m->ri_regs[6]&1u)|2u|4u|
                   (m->ri_regs[0]&8u)|((m->ri_regs[3]&0x10u));
        } else *value=m->ri_regs[index];
        return true;
    }
    if (in_range(address, N64_SI_BASE, 0x1cu)) {
        *value = m->si_regs[(address - N64_SI_BASE) >> 2];
        return true;
    }
    return false;
}

static bool write_register(N64Machine *m, uint32_t address, uint32_t value)
{
    if (address == N64_SP_PC_BASE) { m->sp_pc = value & 0x0ffcu; return true; }
    if (in_range(address,N64_RDRAM_REG_BASE,N64_RDRAM_REG_SIZE)) return rdram_register_write(m,address,value);
    if (in_range(address, N64_MI_BASE, 0x10u)) {
        switch (address & 0x0fu) {
        case 0x00: {
            uint32_t mode = value & 0x03ffu;
            if (value & 0x0080u) mode &= ~0x0100u;
            else if (value & 0x0100u) mode |= 0x0100u;
            if (value & 0x0200u) mode &= ~0x0080u;
            else if (value & 0x0400u) mode |= 0x0080u;
            if (value & 0x0800u) m->mi_intr &= ~(uint32_t)N64_MI_INTR_DP;
            if (value & 0x1000u) mode &= ~0x0200u;
            else if (value & 0x2000u) mode |= 0x0200u;
            m->mi_mode = mode;
            return true;
        }
        case 0x0c:
            for (unsigned bit = 0; bit < 6; bit++) {
                uint32_t clear_command = 1u << (bit * 2u);
                uint32_t set_command = 1u << (bit * 2u + 1u);
                if (value & clear_command) m->mi_intr_mask &= ~(1u << bit);
                else if (value & set_command) m->mi_intr_mask |= 1u << bit;
            }
            return true;
        default:
            return false;
        }
    }

    if (in_range(address, N64_SP_REG_BASE, 0x20u)) {
        unsigned index = (address - N64_SP_REG_BASE) >> 2;
        switch (index) {
        case 0: m->sp_regs[0] = value & 0x1fffu; return true;
        case 1: m->sp_regs[1] = value & 0x00ffffffu; return true;
        case 2: return sp_dma_submit_cpu(m, true, value);
        case 3: return sp_dma_submit_cpu(m, false, value);
        case 4: {
            uint32_t status = m->sp_regs[4];
            if (value & (1u << 0)) {
                if (status & 0x01u)
                    m->sp_task_pending = true;
                status &= ~0x01u; /* CLR_HALT */
            }
            if (value & (1u << 1)) status |= 0x01u; /* SET_HALT */
            if (value & (1u << 2)) status &= ~0x02u; /* CLR_BROKE */
            if (value & (1u << 3)) n64_machine_clear_interrupt(m, N64_MI_INTR_SP);
            if (value & (1u << 4)) n64_machine_raise_interrupt(m, N64_MI_INTR_SP);
            if (value & (1u << 5)) status &= ~0x20u; /* CLR_SSTEP */
            if (value & (1u << 6)) status |= 0x20u;  /* SET_SSTEP */
            if (value & (1u << 7)) status &= ~0x40u; /* CLR_INTR_BREAK */
            if (value & (1u << 8)) status |= 0x40u;  /* SET_INTR_BREAK */
            for (unsigned signal = 0; signal < 8u; signal++) {
                unsigned clear_bit = 9u + signal * 2u;
                unsigned set_bit = clear_bit + 1u;
                uint32_t mask = 0x80u << signal;
                if (value & (1u << clear_bit)) status &= ~mask;
                if (value & (1u << set_bit)) status |= mask;
            }
            /* DMA_BUSY and DMA_FULL are queue-derived read-only status. */
            status = (status & ~0x0cu) |
                     (m->sp_dma_count ? 0x04u : 0u) |
                     (m->sp_dma_count == 2u ? 0x08u : 0u);
            m->sp_regs[4] = status;
            return true;
        }
        case 7: m->sp_regs[7] = 0; return true; /* semaphore write clears */
        default: return false;
        }
    }

    if (in_range(address, N64_DPC_BASE, 0x20u)) {
        unsigned index = (address - N64_DPC_BASE) >> 2;
        switch (index) {
        case 0:
            /* START is writable only while no end address is pending. */
            if (!m->dpc_end_valid) {
                m->dpc_regs[0] = value & 0x00fffff8u;
                m->dpc_start_valid = true;
            }
            return true;
        case 1:
            m->dpc_regs[1] = value & 0x00fffff8u;
            if (m->dpc_start_valid) {
                m->dpc_regs[2] = m->dpc_regs[0];
                m->dpc_fetch_address = m->dpc_regs[0];
                m->dpc_start_valid = false;
            }
            m->dpc_end_valid = (m->dpc_regs[2] != m->dpc_regs[1]);
            n64_machine_rdp_flush(m);
            return true;
        case 3:
            if (value & 0x01u) m->dpc_regs[3] &= ~0x01u;
            if (value & 0x02u) m->dpc_regs[3] |= 0x01u;
            if (value & 0x04u) {
                m->dpc_regs[3] &= ~0x02u; /* Clear FREEZE. */
                n64_machine_rdp_flush(m);
            }
            if (value & 0x08u) {
                rdp_submit_flush(m);
                m->dpc_regs[3] |= 0x02u; /* Set FREEZE. */
            }
            if (value & 0x10u) {
                m->dpc_regs[3] &= ~0x04u; /* Clear FLUSH and resume queued commands. */
                n64_machine_rdp_flush(m);
            }
            if (value & 0x20u) {
                rdp_submit_flush(m);
                m->dpc_regs[3] |= 0x04u; /* Set FLUSH. */
            }
            if (value & 0x40u) m->dpc_regs[7] = 0;
            if (value & 0x80u) m->dpc_regs[6] = 0;
            if (value & 0x100u) m->dpc_regs[5] = 0;
            if (value & 0x200u) {
                m->dpc_regs[4] = 0;
                m->dpc_clock_remainder = 0;
            }
            return true;
        default:
            return false;
        }
    }

    if (in_range(address, N64_VI_BASE, 0x38u)) {
        unsigned index = (address - N64_VI_BASE) >> 2;
        if (index == 4u) {
            /* VI_CURRENT is read-only. The scanline/field timing engine owns
             * this register; software writes only acknowledge the VI IRQ. */
            n64_machine_clear_interrupt(m, N64_MI_INTR_VI);
            return true;
        } else if (index == 3u) {
            m->vi_regs[index] = value & 0x3ffu;
        } else {
            m->vi_regs[index] = value;
        }
        if (m->rdp_backend)
            n64_rdp_vulkan_set_vi_register(m->rdp_backend, index, m->vi_regs[index]);
        return true;
    }

    if (in_range(address, N64_AI_BASE, 0x18u)) {
        unsigned index = (address - N64_AI_BASE) >> 2;
        if (index == 0) { m->ai_regs[0] = value & 0x00fffff8u; return true; }
        if (index == 1) return ai_enqueue(m, value);
        if (index == 2) { m->ai_regs[2] = value & 1u; return true; }
        if (index == 4) { m->ai_regs[4] = value & 0x3ffu; return true; }
        if (index == 5) { m->ai_regs[5] = value & 0x0fu; return true; }
        return false;
    }

    if (in_range(address, N64_PI_BASE, 0x34u)) {
        unsigned index = (address - N64_PI_BASE) >> 2;
        if (index == 0) { m->pi_regs[0] = value & 0x00fffff8u; return true; }
        if (index == 1) { m->pi_regs[1] = value; return true; }
        if (index == 2 || index == 3)
            return pi_begin_dma(m, index == 2, value);
        if (index == 4) {
            if (value & 0x01u) {
                m->pi_dma.active = false;
                m->pi_dma.cycles_remaining = 0;
                m->pi_regs[4] &= ~0x07u;
            }
            if (value & 0x02u) {
                m->pi_regs[4] &= ~0x08u;
                n64_machine_clear_interrupt(m, N64_MI_INTR_PI);
            }
            return true;
        }
        if (index >= 5) { m->pi_regs[index] = value; return true; }
        return false;
    }

    if (in_range(address, N64_RI_BASE, 0x20u)) {
        unsigned index=(address-N64_RI_BASE)>>2;
        switch(index) {
        case 0: case 1: case 3: case 4: case 5:
            m->ri_regs[index]=value; return true;
        case 2:
            m->ri_regs[2]=value;
            m->ri_current_loaded=true;
            return true;
        case 6:
            m->ri_regs[6]=0; return true; /* write clears RI_ERROR */
        case 7:
            m->ri_regs[7]=0x00ffu; return true; /* bank status */
        default: return false;
        }
    }
    if (in_range(address, N64_SI_BASE, 0x1cu)) {
        unsigned index = (address - N64_SI_BASE) >> 2;
        if (index == 0) { m->si_regs[0] = value & 0x00fffff8u; return true; }
        if (index == 1) {
            m->si_regs[1] = value;
            if (value == N64_PIF_BASE) si_begin_dma(m, false);
            return true;
        }
        if (index == 4) {
            m->si_regs[4] = value;
            if (value == N64_PIF_BASE) si_begin_dma(m, true);
            return true;
        }
        if (index == 6) {
            if (value == 0u) {
                m->si_regs[6] &= ~0x1000u;
                n64_machine_clear_interrupt(m, N64_MI_INTR_SI);
            }
            return true;
        }
        return false;
    }
    return false;
}

static uint32_t crc32_ipl3(const uint8_t *data, size_t size)
{
    uint32_t crc=0xffffffffu;
    for(size_t i=0;i<size;i++) {
        crc^=data[i];
        for(unsigned bit=0;bit<8;bit++)
            crc=(crc>>1)^((crc&1u)?0xedb88320u:0u);
    }
    return crc^0xffffffffu;
}


static uint32_t rom_read_be32_or_zero(const RomImage *rom, size_t offset)
{
    if (!rom || !rom->data || offset > rom->size || 4u > rom->size - offset)
        return 0u;
    return ((uint32_t)rom->data[offset] << 24) |
           ((uint32_t)rom->data[offset + 1u] << 16) |
           ((uint32_t)rom->data[offset + 2u] << 8) |
           (uint32_t)rom->data[offset + 3u];
}

static void calculate_cic_checksum(N64Machine *m, const RomImage *rom)
{
    uint32_t seed;
    switch (m->cic_model) {
    case N64_CIC_6101:
    case N64_CIC_6102: seed = 0xf8ca4ddcu; break;
    case N64_CIC_6103: seed = 0xa3886759u; break;
    case N64_CIC_6105: seed = 0xdf26f436u; break;
    case N64_CIC_6106: seed = 0x1fea617au; break;
    default: return;
    }

    uint32_t t1 = seed, t2 = seed, t3 = seed;
    uint32_t t4 = seed, t5 = seed, t6 = seed;
    for (uint32_t offset = 0; offset < 0x100000u; offset += 4u) {
        uint32_t data = rom_read_be32_or_zero(rom, 0x1000u + offset);
        uint32_t rotated = data ? (data << (data & 31u)) |
                                  (data >> ((32u - (data & 31u)) & 31u)) : 0u;
        uint32_t previous = t6;
        t6 += data;
        if (t6 < previous)
            t4++;
        t3 ^= data;
        t5 += rotated;
        if (t2 > data)
            t2 ^= rotated;
        else
            t2 ^= t6 ^ data;

        uint32_t addend = t5;
        if (m->cic_model == N64_CIC_6105)
            addend = rom_read_be32_or_zero(rom, 0x750u + (offset & 0xffu));
        t1 += addend ^ data;
    }

    if (m->cic_model == N64_CIC_6103) {
        m->cic_checksum1 = (t6 ^ t4) + t3;
        m->cic_checksum2 = (t5 ^ t2) + t1;
    } else if (m->cic_model == N64_CIC_6106) {
        m->cic_checksum1 = t6 * t4 + t3;
        m->cic_checksum2 = t5 * t2 + t1;
    } else {
        m->cic_checksum1 = t6 ^ t4 ^ t3;
        m->cic_checksum2 = t5 ^ t2 ^ t1;
    }

    uint32_t header1 = rom_read_be32_or_zero(rom, 0x10u);
    uint32_t header2 = rom_read_be32_or_zero(rom, 0x14u);
    m->cic_checksum_checked = true;
    m->cic_checksum_valid = header1 == m->cic_checksum1 &&
                            header2 == m->cic_checksum2;
}

static void detect_cic(N64Machine *m,const RomImage *rom)
{
    m->cic_model=N64_CIC_UNKNOWN;
    m->cic_seed=0x3fu;
    if(!rom||!rom->data||rom->size<0x1000u) return;
    m->cic_bootcode_crc=crc32_ipl3(rom->data+0x40u,0xfc0u);
    switch(m->cic_bootcode_crc) {
    case 0x6170a4a1u: m->cic_model=N64_CIC_6101; m->cic_seed=0x3f; break;
    case 0x90bb6cb5u:
    case 0x009e9ea3u: /* CIC-7102 shares the 6102 seed and behavior. */
        m->cic_model=N64_CIC_6102; m->cic_seed=0x3f; break;
    case 0x0b050ee0u: m->cic_model=N64_CIC_6103; m->cic_seed=0x78; break;
    case 0x98bc2c86u: m->cic_model=N64_CIC_6105; m->cic_seed=0x91; break;
    case 0xacc8580au: m->cic_model=N64_CIC_6106; m->cic_seed=0x85; break;
    default: m->cic_model=N64_CIC_UNKNOWN; m->cic_seed=0x3f; break;
    }
    calculate_cic_checksum(m, rom);
}

bool n64_machine_init(N64Machine *machine, const RomImage *rom)
{
    if (!machine || !rom || !rom->data || !rom->size)
        return false;
    memset(machine, 0, sizeof(*machine));
    /* The base console has 4 MiB of RDRAM. Do not expose Expansion Pak
     * address space until the expansion hardware is actually implemented. */
    machine->rdram = aligned_alloc(65536u, N64_RDRAM_BASE_SIZE);
    if (machine->rdram)
        memset(machine->rdram, 0, N64_RDRAM_BASE_SIZE);
    machine->rdp_command_buffer = calloc(0x10000u, sizeof(uint32_t));
    machine->rdp_submit_buffer = calloc(N64_RDP_SUBMIT_CAPACITY, sizeof(uint32_t));
    machine->rdram_write_version_count = N64_RDRAM_BASE_SIZE / N64_RDRAM_RESERVATION_GRANULE;
    machine->rdram_write_versions = calloc(machine->rdram_write_version_count, sizeof(uint32_t));
    if (!machine->rdram || !machine->rdp_command_buffer ||
        !machine->rdp_submit_buffer || !machine->rdram_write_versions) {
        free(machine->rdram);
        free(machine->rdp_command_buffer);
        free(machine->rdp_submit_buffer);
        free(machine->rdram_write_versions);
        memset(machine, 0, sizeof(*machine));
        return false;
    }
    machine->rdram_size = N64_RDRAM_BASE_SIZE;
    /* Two 2 MiB RDRAM devices provide the base 4 MiB configuration.
     * The other two device slots remain absent until Expansion Pak support. */
    machine->rdram_present_mask = 0x03u;
    for (unsigned i = 0; i < 4u; i++) {
        if (!(machine->rdram_present_mask & (1u << i)))
            continue;
        machine->rdram_regs[i][0] = 0xb4190010u;
        machine->rdram_regs[i][2] = 0x23u;
        machine->rdram_regs[i][9] = 0x00000500u;
    }
    machine->rom = rom;
    memset(machine->sram, 0xff, sizeof(machine->sram));
    memset(machine->eeprom, 0xff, sizeof(machine->eeprom));
    detect_cic(machine,rom);
    uint8_t country = rom->country_code;
    bool pal_timing = country == 'D' || country == 'F' || country == 'I' ||
                      country == 'P' || country == 'S' || country == 'H' ||
                      country == 'L' || country == 'M' || country == 'N' ||
                      country == 'R' || country == 'C';
    machine->vi_cycles_per_line = pal_timing ? 6000u : 5960u;
    machine->pif_boot_state=N64_PIF_BOOT_RESET;
    machine->pif_ram[63]=0;
    machine->mi_mode = 0x0080u;
    machine->dpc_ready = true;
    machine->sp_regs[4] = 0x01u; /* SP starts halted until the CPU submits a task. */
    machine->vi_regs[6] = pal_timing ? 625u : 525u; /* Terminal half-line count. */
    for (unsigned line = 0; line < N64_VI_SCANLINE_COUNT; line++) {
        machine->vi_scanline_hstart[line] = machine->vi_regs[9];
        machine->vi_scanline_xscale[line] = machine->vi_regs[12];
    }
    machine->pi_regs[5] = 0x0fu;
    machine->pi_regs[6] = 0x0fu;
    machine->pi_regs[7] = 0x07u;
    machine->pi_regs[8] = 0x03u;
    return true;
}

void n64_machine_destroy(N64Machine *machine)
{
    if (!machine) return;
    /* Drain completed command packets before the backend's idle/destruction
     * path so no accepted display-list work remains stranded in host staging. */
    rdp_submit_flush(machine);
    n64_rdp_vulkan_destroy(machine->rdp_backend);
    machine->rdp_backend = NULL;
    n64_audio_destroy(machine->audio_backend);
    machine->audio_backend = NULL;
    free(machine->rdram);
    free(machine->rdp_command_buffer);
    free(machine->rdp_submit_buffer);
    free(machine->rdram_write_versions);
    memset(machine, 0, sizeof(*machine));
}

void n64_machine_raise_interrupt(N64Machine *machine, N64MiInterrupt interrupt)
{
    if (machine) machine->mi_intr |= (uint32_t)interrupt;
}

void n64_machine_clear_interrupt(N64Machine *machine, N64MiInterrupt interrupt)
{
    if (machine) machine->mi_intr &= ~(uint32_t)interrupt;
}

bool n64_machine_cpu_interrupt_pending(const N64Machine *machine)
{
    return machine && (machine->mi_intr & machine->mi_intr_mask) != 0;
}

static void dpc_advance(N64Machine *machine, uint32_t cycles)
{
    if (!machine || !cycles || (machine->dpc_regs[3] & 0x06u))
        return;
    if (!machine->rdp_queue_size && !machine->dpc_end_valid &&
        !machine->dpc_command_active)
        return;

    uint64_t clock_units = (uint64_t)cycles * 2u +
                           machine->dpc_clock_remainder;
    uint64_t ticks_left = clock_units / 3u;
    machine->dpc_clock_remainder = (uint8_t)(clock_units % 3u);
    machine->dpc_regs[4] += (uint32_t)ticks_left;

    /*
     * Work in command-sized batches rather than stepping every DP clock.
     * This matters on Tegra X1: the DP clock is 62.5 MHz, so a per-clock
     * scheduler loop would consume a large fraction of the CPU budget.
     */
    while (ticks_left) {
        if (!machine->dpc_command_active) {
            if (!machine->rdp_queue_size) {
                uint32_t end = machine->dpc_regs[1] & ~7u;
                uint32_t address = machine->dpc_fetch_address & ~7u;
                if (!machine->dpc_end_valid || address >= end)
                    break;

                uint32_t first, second;
                if (!dpc_fetch_pair(machine, address, &first, &second))
                    break;
                uint32_t slot = ((machine->rdp_queue_offset +
                                  machine->rdp_queue_size) %
                                 N64_RDP_QUEUE_CAPACITY) * 2u;
                machine->rdp_command_buffer[slot] = first;
                machine->rdp_command_buffer[slot + 1u] = second;
                machine->rdp_queue_size++;
                machine->dpc_fetch_address = address + 8u;
                if (machine->dpc_fetch_address >= end)
                    machine->dpc_end_valid = false;
                machine->dpc_cycles_elapsed += 3u;
                ticks_left--;
                if (!ticks_left)
                    break;
            }

            uint32_t first = machine->rdp_command_buffer[
                machine->rdp_queue_offset * 2u];
            uint32_t opcode = (first >> 24) & 0x3fu;
            uint32_t words = rdp_command_length[opcode];

            /* Fill this command's packet in a bounded burst. */
            while (machine->rdp_queue_size < words && ticks_left &&
                   machine->dpc_end_valid &&
                   machine->rdp_queue_size < N64_RDP_QUEUE_CAPACITY) {
                uint32_t end = machine->dpc_regs[1] & ~7u;
                uint32_t address = machine->dpc_fetch_address & ~7u;
                if (address >= end) {
                    machine->dpc_end_valid = false;
                    break;
                }
                uint32_t fetch_first, fetch_second;
                if (!dpc_fetch_pair(machine, address, &fetch_first,
                                    &fetch_second))
                    break;
                uint32_t slot = ((machine->rdp_queue_offset +
                                  machine->rdp_queue_size) %
                                 N64_RDP_QUEUE_CAPACITY) * 2u;
                machine->rdp_command_buffer[slot] = fetch_first;
                machine->rdp_command_buffer[slot + 1u] = fetch_second;
                machine->rdp_queue_size++;
                machine->dpc_fetch_address = address + 8u;
                if (machine->dpc_fetch_address >= end)
                    machine->dpc_end_valid = false;
                machine->dpc_cycles_elapsed += 3u;
                ticks_left--;
            }
            if (machine->rdp_queue_size < words || !ticks_left)
                break;

            machine->dpc_command_target_cycles =
                machine->dpc_cycles_elapsed + (uint64_t)words * 3u;
            machine->dpc_cycles_total =
                machine->dpc_command_target_cycles;
            machine->dpc_command_words = (uint8_t)words;
            machine->dpc_command_opcode = (uint8_t)opcode;
            if (opcode == 0x32u || opcode == 0x33u || opcode == 0x34u)
                machine->dpc_regs[7] = 1u;
            if ((opcode >= 0x08u && opcode <= 0x0fu) ||
                opcode == 0x24u || opcode == 0x25u || opcode == 0x36u)
                machine->dpc_regs[6] = 1u;
            machine->dpc_command_active = true;
        }

        uint64_t remaining_units =
            machine->dpc_command_target_cycles -
            machine->dpc_cycles_elapsed;
        uint64_t command_ticks = (remaining_units + 2u) / 3u;
        if (!command_ticks)
            command_ticks = 1u;
        uint64_t elapsed_ticks = command_ticks < ticks_left ?
                                 command_ticks : ticks_left;

        /* Fetch subsequent commands concurrently while this packet executes. */
        if (machine->dpc_end_valid &&
            machine->rdp_queue_size < N64_RDP_QUEUE_CAPACITY) {
            uint32_t end = machine->dpc_regs[1] & ~7u;
            uint32_t address = machine->dpc_fetch_address & ~7u;
            uint64_t fetchable = address < end ?
                (uint64_t)(end - address) / 8u : 0u;
            uint64_t free_slots = N64_RDP_QUEUE_CAPACITY -
                                  machine->rdp_queue_size;
            uint64_t fetch_count = elapsed_ticks;
            if (fetch_count > fetchable) fetch_count = fetchable;
            if (fetch_count > free_slots) fetch_count = free_slots;
            for (uint64_t i = 0; i < fetch_count; i++) {
                uint32_t fetch_first, fetch_second;
                if (!dpc_fetch_pair(machine, address, &fetch_first,
                                    &fetch_second))
                    break;
                uint32_t slot = ((machine->rdp_queue_offset +
                                  machine->rdp_queue_size) %
                                 N64_RDP_QUEUE_CAPACITY) * 2u;
                machine->rdp_command_buffer[slot] = fetch_first;
                machine->rdp_command_buffer[slot + 1u] = fetch_second;
                machine->rdp_queue_size++;
                address += 8u;
            }
            machine->dpc_fetch_address = address;
            if (address >= end)
                machine->dpc_end_valid = false;
        }

        machine->dpc_cycles_elapsed += elapsed_ticks * 3u;
        ticks_left -= elapsed_ticks;
        if (machine->dpc_cycles_elapsed <
            machine->dpc_command_target_cycles)
            break;

        uint32_t words = machine->dpc_command_words;
        uint32_t opcode = machine->dpc_command_opcode;
        if (opcode >= 8u) {
            machine->rdp_commands_processed++;
            rdp_submit_command(machine, words);
        }

        if (opcode == 0x26u)
            machine->dpc_regs[7] = 0;
        if (machine->rdp_backend) {
            /* Preserve the command stream's synchronization boundaries while
             * amortizing host enqueue overhead across ordinary RDP packets. */
            if (opcode >= 0x26u && opcode <= 0x29u)
                rdp_submit_flush(machine);
            if (opcode == 0x26u)
                n64_rdp_vulkan_sync_load(machine->rdp_backend);
            else if (opcode == 0x27u)
                n64_rdp_vulkan_sync_pipe(machine->rdp_backend);
            else if (opcode == 0x28u)
                n64_rdp_vulkan_sync_tile(machine->rdp_backend);
            else if (opcode == 0x29u)
                n64_rdp_vulkan_sync_full(machine->rdp_backend);
        }
        if (opcode == 0x27u || opcode == 0x29u)
            machine->dpc_regs[6] = 0;
        if (opcode == 0x29u) {
            machine->dpc_regs[7] = 0;
            n64_machine_raise_interrupt(machine, N64_MI_INTR_DP);
        }

        machine->rdp_queue_offset =
            (machine->rdp_queue_offset + words) % N64_RDP_QUEUE_CAPACITY;
        machine->rdp_queue_size -= words;
        if (!machine->rdp_queue_size)
            machine->rdp_queue_offset = 0;
        machine->dpc_regs[2] =
            (machine->dpc_regs[2] + words * 8u) & 0x00fffff8u;
        machine->dpc_command_active = false;
    }

    bool pending = machine->rdp_queue_size || machine->dpc_end_valid ||
                   machine->dpc_command_active;
    machine->dpc_regs[5] =
        (machine->rdp_queue_size || machine->dpc_command_active) ? 1u : 0u;
    machine->dpc_ready =
        machine->rdp_queue_size < N64_RDP_QUEUE_CAPACITY;
    if (!pending) {
        machine->dpc_start_gclk = false;
        /* A completed display-list burst is a natural submission boundary:
         * all packets are handed to ParaLLEl-RDP before the next scanout. */
        rdp_submit_flush(machine);
    }
}
void n64_machine_advance_cycles(N64Machine *machine, uint32_t cycles)
{
    if (!machine || !cycles)
        return;

    const uint32_t cycles_per_line = machine->vi_cycles_per_line ? machine->vi_cycles_per_line : 5960u;
    while (cycles) {
        uint32_t step = cycles;
        uint32_t vi_remaining = cycles_per_line - machine->vi_cycle_accumulator;
        if (step > vi_remaining)
            step = vi_remaining;
        if (machine->ai_dma_count) {
            uint64_t ai_remaining = machine->ai_dma[machine->ai_dma_head].cycles_remaining;
            if (ai_remaining < step)
                step = (uint32_t)ai_remaining;
        }
        if (machine->pi_dma.active && machine->pi_dma.cycles_remaining < step)
            step = (uint32_t)machine->pi_dma.cycles_remaining;
        if (machine->si_dma.active && machine->si_dma.cycles_remaining < step)
            step = (uint32_t)machine->si_dma.cycles_remaining;
        if (machine->sp_dma_count) {
            const N64SpDma *dma = &machine->sp_dma_queue[machine->sp_dma_head];
            if (dma->cycles_remaining < step)
                step = (uint32_t)dma->cycles_remaining;

            /* SP DMA moves one 64-bit block every two RDRAM cycles. Split the
             * machine timeline at each block boundary so the RSP observes
             * newly arrived IMEM/DMEM data at the correct point instead of
             * running an entire scheduler slice against stale local memory. */
            uint32_t until_sp_block = 2u - (dma->cycle_phase & 1u);
            if (until_sp_block < step)
                step = until_sp_block;
        }

        machine->cycles += step;
        machine->vi_cycle_accumulator += step;
        if (machine->eeprom_busy_cycles) {
            if (machine->eeprom_busy_cycles <= step)
                machine->eeprom_busy_cycles = 0;
            else
                machine->eeprom_busy_cycles -= step;
        }
        /*
         * SP DMA beat completion is visible to every RCP consumer at this
         * boundary. Apply it before DPC XBUS fetch as well as before RSP
         * instruction execution: a display list uploaded into DMEM/IMEM must
         * not be fetched from the previous contents on the completion edge.
         * The scheduler splits at each two-cycle beat boundary, so this
         * ordering remains deterministic without per-byte timing overhead.
         */
        if (machine->sp_dma_count)
            sp_dma_advance(machine, step);

        dpc_advance(machine, step);

        /* The RSP runs at two thirds of the VR4300 clock. Keep its fractional
         * clock phase across scheduler slices and execute tasks on the shared
         * machine timeline, rather than waiting for the frontend to poll it. */
        machine->rsp_cycle_remainder += step * 2u;
        uint32_t rsp_budget = machine->rsp_cycle_remainder / 3u;
        machine->rsp_cycle_remainder %= 3u;
        if (rsp_budget || machine->sp_task_pending)
            n64_rsp_run_pending(machine, rsp_budget);
        cycles -= step;

        if (machine->pi_dma.active) {
            pi_dma_advance(machine, step);
            if (machine->pi_dma.cycles_remaining <= step) {
                machine->pi_dma.cycles_remaining = 0;
                pi_complete_dma(machine);
            } else {
                machine->pi_dma.cycles_remaining -= step;
            }
        }
        if (machine->si_dma.active) {
            if (machine->si_dma.cycles_remaining <= step) {
                bool dram_to_pif = machine->si_dma.dram_to_pif;
                machine->si_dma.cycles_remaining = 0;
                si_complete_dma(machine, dram_to_pif);
            } else machine->si_dma.cycles_remaining -= step;
        }
        if (machine->ai_dma_count) {
            N64AiDma *dma = &machine->ai_dma[machine->ai_dma_head];
            if (dma->cycles_remaining <= step) {
                dma->cycles_remaining = 0;
                ai_complete_head(machine);
            } else {
                dma->cycles_remaining -= step;
                uint64_t remaining_samples =
                    (dma->cycles_remaining * dma->cycles_per_sample_denominator +
                     dma->cycles_per_sample_numerator - 1u) /
                    dma->cycles_per_sample_numerator;
                if (remaining_samples > dma->samples_total)
                    remaining_samples = dma->samples_total;
                machine->ai_regs[1] = (uint32_t)(remaining_samples * 4u);
            }
        }

        if (machine->vi_cycle_accumulator >= cycles_per_line) {
            machine->vi_cycle_accumulator -= cycles_per_line;
            uint32_t current_half_line = machine->vi_regs[4] & 0x3ffu;
            uint32_t field = current_half_line & 1u;
            uint32_t current_line = (current_half_line >> 1) + 1u;
            current_half_line = (current_line << 1) | field;
            if (current_half_line > (machine->vi_regs[6] & 0x3ffu)) {
                if (machine->vi_regs[0] & 0x40u)
                    field ^= 1u; /* VI_STATUS_SERRATE: alternate interlaced fields. */
                else
                    field = 0;
                current_half_line = field;
                machine->vi_frame_count++;
                for (unsigned line = 0; line < N64_VI_SCANLINE_COUNT; line++) {
                    machine->vi_scanline_hstart[line] = machine->vi_regs[1];
                    machine->vi_scanline_xscale[line] = machine->vi_regs[2];
                }
                /* Frame-context rotation belongs to the VI timing domain,
                 * not the frontend's CPU execution batch size. */
                if (machine->rdp_backend) {
                    /* Frame-context rotation drains ParaLLEl-RDP's command
                     * ring, so first transfer any packets still accumulated
                     * in the machine-side staging batch. A display list may
                     * legitimately remain active across a VI field boundary. */
                    rdp_submit_flush(machine);
                    n64_rdp_vulkan_begin_frame(machine->rdp_backend);
                }
            }
            machine->vi_regs[4] = current_half_line;
            if (current_half_line < N64_VI_SCANLINE_COUNT) {
                uint32_t hstart = machine->vi_regs[9];
                uint32_t xscale = machine->vi_regs[12];
                for (unsigned line = current_half_line; line < N64_VI_SCANLINE_COUNT; line++) {
                    machine->vi_scanline_hstart[line] = hstart;
                    machine->vi_scanline_xscale[line] = xscale;
                }
            }
            if (current_half_line == (machine->vi_regs[3] & 0x3ffu))
                n64_machine_raise_interrupt(machine, N64_MI_INTR_VI);
        }
    }
}

bool n64_bus_read32(N64Machine *machine, uint32_t address, uint32_t *value)
{
    if (!machine || !value) return false;
    uint32_t physical = physical_address(address);
    if (read_register(machine, physical, value)) return true;

    if (in_range(physical, N64_SP_MEM_BASE, N64_SP_MEM_SIZE)) {
                uint32_t offset = physical - N64_SP_MEM_BASE;
        if ((offset & 3u) == 0u) *value = machine->sp_mem[offset >> 2];
        else { uint8_t bytes[4]; for (unsigned i = 0; i < 4; i++) bytes[i] = sp_mem_read8(machine, offset + i); *value = load_be32(bytes); }
        return true;
    }
    if (in_range(physical, N64_PIF_BASE, N64_PIF_RAM_SIZE)) {
        n64_machine_advance_cycles(machine, N64_PIF_READ_CYCLES);
        *value = load_be32(machine->pif_ram + (physical - N64_PIF_BASE));
        return true;
    }

    /* RDRAM is the dominant CPU memory path for game code and libdragon
     * workloads. Keep aligned word accesses on a single endian conversion
     * and avoid four per-byte address translations. */
    if (physical <= machine->rdram_size - 4u) {
        *value = load_be32(machine->rdram + physical);
        return true;
    }
    if (physical >= N64_SRAM_BASE && physical <= N64_SRAM_BASE + N64_SRAM_SIZE - 4u) { *value = load_be32(machine->sram + (physical - N64_SRAM_BASE)); return true; }
    if (machine->rom && physical >= N64_CART_ROM_BASE) {
        size_t offset = (size_t)(physical - N64_CART_ROM_BASE);
        if (offset <= machine->rom->size - (machine->rom->size >= 4u ? 4u : machine->rom->size))
            if (machine->rom->size >= 4u) {
                *value = load_be32(machine->rom->data + offset);
                return true;
            }
    }

    uint8_t bytes[4];
    for (unsigned i = 0; i < 4; i++) {
        uint32_t p = physical_address(address + i);
        if (p < machine->rdram_size) bytes[i] = machine->rdram[p];
        else if (p >= N64_CART_ROM_BASE && machine->rom) {
            size_t offset = (size_t)(p - N64_CART_ROM_BASE);
            if (offset >= machine->rom->size) return false;
            bytes[i] = machine->rom->data[offset];
        } else return false;
    }
    *value = load_be32(bytes);
    return true;
}

bool n64_bus_read8(N64Machine *machine, uint32_t address, uint8_t *value)
{
    if (!machine || !value) return false;
    uint32_t p = physical_address(address);
    if (in_range(p, N64_SP_MEM_BASE, N64_SP_MEM_SIZE)) {
        *value = sp_mem_read8(machine, p - N64_SP_MEM_BASE);
        return true;
    }
    if (in_range(p, N64_PIF_BASE, N64_PIF_RAM_SIZE)) {
        n64_machine_advance_cycles(machine, N64_PIF_READ_CYCLES);
        *value = machine->pif_ram[p - N64_PIF_BASE];
        return true;
    }
    if (p < machine->rdram_size) { *value = machine->rdram[p]; return true; }
    if (p >= N64_SRAM_BASE && p < N64_SRAM_BASE + N64_SRAM_SIZE) { *value = machine->sram[p - N64_SRAM_BASE]; return true; }
    if (p >= N64_CART_ROM_BASE && machine->rom) {
        size_t offset = (size_t)(p - N64_CART_ROM_BASE);
        if (offset < machine->rom->size) { *value = machine->rom->data[offset]; return true; }
    }
    if ((p >= N64_RDRAM_REG_BASE && p < N64_RDRAM_REG_BASE + N64_RDRAM_REG_SIZE) ||
        (p >= N64_MI_BASE && p < N64_MI_BASE + 0x10u) ||
        (p >= N64_SP_REG_BASE && p < N64_SP_REG_BASE + 0x20u) ||
        (p >= N64_DPC_BASE && p < N64_DPC_BASE + 0x20u) ||
        (p >= N64_VI_BASE && p < N64_VI_BASE + 0x38u) ||
        (p >= N64_AI_BASE && p < N64_AI_BASE + 0x18u) ||
        (p >= N64_PI_BASE && p < N64_PI_BASE + 0x34u) ||
        (p >= N64_RI_BASE && p < N64_RI_BASE + 0x20u) ||
        (p >= N64_SI_BASE && p < N64_SI_BASE + 0x1cu)) {
        uint32_t word;
        if (!n64_bus_read32(machine, p & ~3u, &word)) return false;
        *value = (uint8_t)(word >> (24u - ((p & 3u) * 8u)));
        return true;
    }
    return false;
}

bool n64_bus_read16(N64Machine *machine, uint32_t address, uint16_t *value)
{
    if (!machine || !value) return false;
    uint32_t physical = physical_address(address);
    if (physical <= machine->rdram_size - 2u) {
        *value = load_be16(machine->rdram + physical);
        return true;
    }
    if (physical >= N64_SRAM_BASE && physical <= N64_SRAM_BASE + N64_SRAM_SIZE - 2u) { *value = load_be16(machine->sram + (physical - N64_SRAM_BASE)); return true; }
    if (machine->rom && physical >= N64_CART_ROM_BASE) {
        size_t offset = (size_t)(physical - N64_CART_ROM_BASE);
        if (machine->rom->size >= 2u && offset <= machine->rom->size - 2u) {
            *value = load_be16(machine->rom->data + offset);
            return true;
        }
    }
    uint8_t a, b;
    if (!value || !n64_bus_read8(machine, address, &a) ||
        !n64_bus_read8(machine, address + 1u, &b)) return false;
    *value = (uint16_t)(((uint16_t)a << 8) | b);
    return true;
}

bool n64_bus_read64(N64Machine *machine, uint32_t address, uint64_t *value)
{
    if (!machine || !value) return false;
    uint32_t physical = physical_address(address);
    if (physical <= machine->rdram_size - 8u) {
        *value = ((uint64_t)load_be32(machine->rdram + physical) << 32) |
                 load_be32(machine->rdram + physical + 4u);
        return true;
    }
    if (physical >= N64_SRAM_BASE && physical <= N64_SRAM_BASE + N64_SRAM_SIZE - 8u) { *value = ((uint64_t)load_be32(machine->sram + (physical - N64_SRAM_BASE)) << 32) | load_be32(machine->sram + (physical - N64_SRAM_BASE) + 4u); return true; }
    if (machine->rom && physical >= N64_CART_ROM_BASE) {
        size_t offset = (size_t)(physical - N64_CART_ROM_BASE);
        if (machine->rom->size >= 8u && offset <= machine->rom->size - 8u) {
            *value = ((uint64_t)load_be32(machine->rom->data + offset) << 32) |
                     load_be32(machine->rom->data + offset + 4u);
            return true;
        }
    }
    uint32_t hi, lo;
    if (!value || !n64_bus_read32(machine, address, &hi) ||
        !n64_bus_read32(machine, address + 4u, &lo)) return false;
    *value = ((uint64_t)hi << 32) | lo;
    return true;
}

bool n64_bus_write32(N64Machine *machine, uint32_t address, uint32_t value)
{
    if (!machine) return false;
    uint32_t p = physical_address(address);
    if (write_register(machine, p, value)) return true;
    if (in_range(p, N64_SP_MEM_BASE, N64_SP_MEM_SIZE)) {
                uint32_t offset = p - N64_SP_MEM_BASE;
        if ((offset & 3u) == 0u) machine->sp_mem[offset >> 2] = value;
        else { uint8_t bytes[4]; store_be32(bytes, value); for (unsigned i = 0; i < 4; i++) sp_mem_write8(machine, offset + i, bytes[i]); }
        return true;
    }
    if (in_range(p, N64_PIF_BASE, N64_PIF_RAM_SIZE)) {
        n64_machine_advance_cycles(machine, N64_PIF_WRITE_CYCLES);
        store_be32(machine->pif_ram + (p - N64_PIF_BASE), value);
        pif_parse_joybus(machine);
        return true;
    }
    if (p >= N64_SRAM_BASE && p <= N64_SRAM_BASE + N64_SRAM_SIZE - 4u) { store_be32(machine->sram + (p - N64_SRAM_BASE), value); return true; }
    if (p <= machine->rdram_size - 4u) {
        store_be32(machine->rdram + p, value);
        mark_rdram_write(machine, p, 4u);
        return true;
    }
    for (unsigned i = 0; i < 4; i++) {
        uint32_t byte_address = physical_address(address + i);
        if (byte_address >= machine->rdram_size) return false;
        machine->rdram[byte_address] = (uint8_t)(value >> (24u - i * 8u));
        mark_rdram_write(machine, byte_address, 1u);
    }
    return true;
}

bool n64_bus_write8(N64Machine *machine, uint32_t address, uint8_t value)
{
    if (!machine) return false;
    uint32_t p = physical_address(address);
    if (in_range(p, N64_SP_MEM_BASE, N64_SP_MEM_SIZE)) {
        sp_mem_write8(machine, p - N64_SP_MEM_BASE, value);
        return true;
    }
    if (in_range(p, N64_PIF_BASE, N64_PIF_RAM_SIZE)) {
        n64_machine_advance_cycles(machine, N64_PIF_WRITE_CYCLES);
        machine->pif_ram[p - N64_PIF_BASE] = value;
        pif_parse_joybus(machine);
        return true;
    }
    if (p >= N64_SRAM_BASE && p < N64_SRAM_BASE + N64_SRAM_SIZE) { machine->sram[p - N64_SRAM_BASE] = value; return true; }
    if (p < machine->rdram_size) { machine->rdram[p] = value; mark_rdram_write(machine, p, 1u); return true; }
    if ((p >= N64_MI_BASE && p < N64_MI_BASE + 0x10u) ||
        (p >= N64_SP_REG_BASE && p < N64_SP_REG_BASE + 0x20u) ||
        (p >= N64_DPC_BASE && p < N64_DPC_BASE + 0x20u) ||
        (p >= N64_VI_BASE && p < N64_VI_BASE + 0x38u) ||
        (p >= N64_AI_BASE && p < N64_AI_BASE + 0x18u) ||
        (p >= N64_PI_BASE && p < N64_PI_BASE + 0x34u) ||
        (p >= N64_SI_BASE && p < N64_SI_BASE + 0x1cu)) {
        uint32_t aligned = p & ~3u, word;
        if (!n64_bus_read32(machine, aligned, &word)) return false;
        unsigned shift = 24u - ((p & 3u) * 8u);
        uint32_t mask = 0xffu << shift;
        word = (word & ~mask) | ((uint32_t)value << shift);
        return n64_bus_write32(machine, aligned, word);
    }
    return false;
}

bool n64_bus_write16(N64Machine *machine, uint32_t address, uint16_t value)
{
    if (!machine) return false;
    uint32_t physical = physical_address(address);
    if (physical >= N64_SRAM_BASE && physical <= N64_SRAM_BASE + N64_SRAM_SIZE - 2u) { store_be16(machine->sram + (physical - N64_SRAM_BASE), value); return true; }
    if (physical <= machine->rdram_size - 2u) {
        store_be16(machine->rdram + physical, value);
        mark_rdram_write(machine, physical, 2u);
        return true;
    }
    return n64_bus_write8(machine, address, (uint8_t)(value >> 8)) &&
           n64_bus_write8(machine, address + 1u, (uint8_t)value);
}

bool n64_bus_write64(N64Machine *machine, uint32_t address, uint64_t value)
{
    if (!machine) return false;
    uint32_t physical = physical_address(address);
    if (physical >= N64_SRAM_BASE && physical <= N64_SRAM_BASE + N64_SRAM_SIZE - 8u) { store_be32(machine->sram + (physical - N64_SRAM_BASE), (uint32_t)(value >> 32)); store_be32(machine->sram + (physical - N64_SRAM_BASE) + 4u, (uint32_t)value); return true; }
    if (physical <= machine->rdram_size - 8u) {
        store_be32(machine->rdram + physical, (uint32_t)(value >> 32));
        store_be32(machine->rdram + physical + 4u, (uint32_t)value);
        mark_rdram_write(machine, physical, 8u);
        return true;
    }
    return n64_bus_write32(machine, address, (uint32_t)(value >> 32)) &&
           n64_bus_write32(machine, address + 4u, (uint32_t)value);
}
