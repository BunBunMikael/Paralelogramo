# Emulator architecture and integration plan

This document records the intended boundaries for a native Horizon application. It is a project plan, not a claim that any emulator subsystem is already integrated.

## Application layers

```
Switch application
  ├── Minimal SD browser
  ├── Runtime / input / audio / video platform layer
  └── N64 machine
        ├── VR4300 main CPU
        ├── RDRAM and physical bus
        ├── RCP register and interrupt model
        │     ├── RSP execution
        │     ├── RDP command processing and rasterization
        │     ├── VI scanout
        │     ├── AI audio DMA
        │     ├── PI cartridge DMA
        │     ├── SI controller/PIF transfers
        │     └── MI interrupt aggregation
        ├── PIF / boot / CIC behavior
        └── cartridge and save-memory devices
```

The frontend should know only how to browse, select a ROM, enter the emulation state, and return when the core stops. It should not own CPU, RSP, RDP, or save-state logic.

## Graphics: ParaLLEl-RDP

Use the exact ParaLLEl-RDP revision bundled by ares as the starting point. The dependency is pinned as a Git submodule at `third_party/parallel-rdp`, commit `1cecd042b2619bc505c12bfdc713808386f2b54d`, from https://github.com/Themaister/parallel-rdp. This avoids silently drifting away from the version whose integration we are studying.

The ares adapter is the integration reference, not ares's emulator core. Reuse its command collection and submission model: gather DPC command words from RDRAM or RSP DMEM (XBUS), preserve incomplete commands, enqueue complete commands in order, synchronize on SyncFull before DP interrupt delivery, forward VI register writes, and use ParaLLEl-RDP scanout. See [the detailed integration notes](parallel-rdp-integration.md) and ares's [Vulkan adapter](https://github.com/ares-emulator/ares/blob/master/ares/n64/vulkan/vulkan.cpp).

The pinned renderer is Vulkan compute. Horizon/libnx must be proven to expose a compatible Vulkan 1.1 implementation and required shader/storage features before this renderer is linked into the NRO. Do not assume desktop Vulkan support carries over to Switch. If Horizon cannot provide the required API, keep the ParaLLEl-RDP command-processor contract and investigate a Deko3D backend rather than replacing ParaLLEl-RDP with an unrelated renderer.

Upstream: https://github.com/Themaister/parallel-rdp

## RSP: ParaLLEl-RSP

Evaluate the ParaLLEl-RSP implementation separately from the RDP. It is a programmable signal processor, not the VR4300 CPU. The implementation's JIT and host-specific paths must be audited for AArch64/Horizon; a software interpreter or portable execution path is preferable to bringing in an unnecessary JIT dependency on the first pass.

The published Parallel-RSP repository provides an MIT license option as well as an LGPLv3 option. Prefer the MIT-licensed source subset where applicable. GNU Lightning is a separate dependency with its own licensing and host-architecture implications; do not bring it in unless the selected RSP execution path actually requires it.

Reference: https://github.com/libretro/parallel-rsp

## Main CPU: VR4300

A separate VR4300 implementation is required. CEN64 is a candidate for code-level evaluation, not an adopted dependency:

- It is an independent cycle-accurate N64 emulator with a C VR4300 implementation.
- Its repository is BSD-3-Clause licensed.
- Its CPU interface accepts a CEN64 bus-controller object, so it is not a drop-in CPU library. Its surrounding bus and platform assumptions would need to be separated.
- Its current top-level build also expects desktop graphics/audio dependencies and its architecture selection does not establish native AArch64 Horizon support.

Reference: https://github.com/n64dev/cen64

The next CPU-core task is to inspect the VR4300 execution, CP0/CP1, TLB, cache, exception, and bus access code as a unit. Do not copy isolated opcode handlers without preserving their timing and memory semantics. The decision should be based on whether the CPU can be cleanly decoupled from the CEN64 machine bus and compiled by devkitA64.

## Machine bus and scheduler

The CPU, RSP, and RDP must share one physical memory model and a coordinated event timeline. The CPU must not call the renderer as if it were a simple framebuffer API: it writes RCP registers and memory, while the RSP/RDP consume commands and raise interrupts asynchronously.

The machine layer will own:

- 4 MiB base RDRAM, with Expansion Pak support as a later requirement.
- Physical address decoding and memory-mapped register access.
- RCP interrupt aggregation and CPU interrupt delivery.
- Device event scheduling and synchronization between CPU, RSP, RDP, VI, and AI.
- Cartridge ROM mapping, PIF/boot behavior, and save-device selection.

The first milestone should boot a known homebrew/test ROM and validate CPU execution, memory access, and interrupts before attempting commercial-game compatibility.

## Remaining devices

- **VI:** display timing, framebuffer selection, and presentation to the Switch display.
- **AI:** audio DMA queue and sample-rate conversion into libnx audio output.
- **PI:** cartridge ROM DMA and later disk/transfer peripherals if required.
- **SI/PIF:** controller polling, serial transfers, boot protocol, and CIC behavior.
- **Save devices:** EEPROM 4K/16K, SRAM, and FlashRAM, selected per cartridge.

These should be modeled behind the machine bus instead of implemented as ad-hoc callbacks in the frontend.

## Test strategy

1. Keep a reproducible devkitA64 NRO build available, but trigger it manually at substantial milestones rather than on every development commit.
2. Add host-side tests for pure components where possible. Initial tests now cover ROM byte-order normalization, RDRAM/cartridge bus reads and writes, and MI interrupt-mask behavior.
3. Add public N64 CPU/RSP conformance ROMs before commercial-game testing.
4. Test RDP conformance independently of full game boot.
5. Add end-to-end boot tests with a small homebrew ROM before expanding compatibility.

## Current implementation boundary

The current code implements the libnx application shell, SD browser, ROM loading/byte-order normalization, base 4 MiB RDRAM, cartridge ROM reads, and the initial MI mode/version/interrupt/mask registers. MI interrupt sources can be raised/cleared and are aggregated through the mask into a CPU-pending state. It is not yet a complete N64 bus. VR4300 execution, the remaining RCP MMIO/registers and devices, RSP, RDP integration, audio, boot/PIF/CIC behavior, and save devices remain unimplemented.


## RSP dependency pin

The selected RSP implementation reference is [libretro/parallel-rsp](https://github.com/libretro/parallel-rsp), pinned in `third_party/parallel-rsp` at `9ab776a2ce28899769c4f911403234cac62fc799`. It is dual-licensed under MIT or LGPLv3; the MIT license is included upstream.

This is a source pin, not yet a linked component. The current upstream CMake target includes its JIT and GNU Lightning by default, and its public entry point is a plugin-style interface. Before integrating it, isolate the core execution state and host memory callbacks, choose the MIT license path, and remove the unnecessary JIT/Lightning dependency if a portable interpreter path can be used. Do not enable the upstream default build wholesale on Horizon.
